#include "es/srv/main/config.hpp"

#include "es/common/error_text.hpp"
#include "es/common/path.hpp"

#include <boost/asio/ip/address.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <sstream>

namespace es::srv::main {

namespace {

namespace json = boost::json;

struct Bad {
    std::string message;
};

[[noreturn]] void bad(const std::string& field, const std::string& why) {
    throw Bad{field + ": " + why};
}

void only_keys(const json::object& o, const std::string& where,
               std::initializer_list<std::string_view> keys) {
    for (const auto& kv : o) {
        if (std::ranges::find(keys, std::string_view(kv.key())) == keys.end()) {
            bad(where + std::string(kv.key()), "nieznane pole");
        }
    }
}

const json::object& object_of(const json::value& v, const std::string& field) {
    if (!v.is_object()) {
        bad(field, "oczekiwano obiektu");
    }
    return v.get_object();
}

std::string host_of(std::string h, const std::string& field) {
    const bool ok = std::ranges::all_of(h, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
               c == '-' || c == ':';
    });
    if (!ok) {
        bad(field, "dozwolone litery, cyfry, '.', '-' i ':'");
    }
    std::ranges::transform(h, h.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; });
    return h;
}

std::string text_of(const json::value& v, const std::string& field, std::size_t max) {
    if (!v.is_string() || v.get_string().empty() || v.get_string().size() > max) {
        bad(field, "oczekiwano niepustego tekstu (najwyżej " + std::to_string(max) + " bajtów)");
    }
    const std::string s(v.get_string());
    if (std::ranges::any_of(s, [](char c) { return static_cast<unsigned char>(c) < 0x20; })) {
        bad(field, "znak sterujący");
    }
    return s;
}

bool bool_of(const json::value& v, const std::string& field) {
    if (!v.is_bool()) {
        bad(field, "oczekiwano true albo false");
    }
    return v.get_bool();
}

ListenAddress listen_of(const json::value& v, const std::string& field, bool any_allowed) {
    const json::object& o = object_of(v, field);
    only_keys(o, field + ".", {"address", "port"});
    const json::value* a = o.if_contains("address");
    const json::value* p = o.if_contains("port");
    if (a == nullptr || p == nullptr) {
        bad(field, "wymagane address i port");
    }
    ListenAddress out;
    out.address = text_of(*a, field + ".address", 64);
    boost::system::error_code ec;
    const auto ip = boost::asio::ip::make_address(out.address, ec);
    if (ec) {
        bad(field + ".address", "niepoprawny adres IP");
    }
    if (ip.is_unspecified() && !any_allowed) {
        bad(field + ".address",
            "nasłuch prywatny wymaga konkretnego adresu, nie " + out.address + " (ADR 0007)");
    }
    // `::ffff:0.0.0.0` ominęłoby zakaz wyżej: gniazdo IPv6 na Windows przyjmuje też IPv4.
    if (!any_allowed && ip.is_v6() && ip.to_v6().is_v4_mapped()) {
        bad(field + ".address", "adres IPv4 podaj bez ::ffff:");
    }
    if (!p->is_int64() || p->get_int64() < 1 || p->get_int64() > 65535) {
        bad(field + ".port", "port 1–65535");
    }
    out.port = static_cast<std::uint16_t>(p->get_int64());
    return out;
}

}  // namespace

std::expected<ServerConfig, std::string> parse_config(std::string_view text) {
    // Notatnik i `Set-Content -Encoding utf8` (PowerShell 5.1) dopisują BOM UTF-8.
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    try {
        boost::system::error_code ec;
        const json::value root = json::parse(text, ec);
        if (ec) {
            return std::unexpected("niepoprawny JSON: " + es::common::error_text(ec));
        }
        const json::object& o = object_of(root, "(plik)");
        only_keys(o, "", {"data_dir", "db_dir", "name", "hosts", "private", "public"});
        ServerConfig cfg;

        const json::value* dir = o.if_contains("data_dir");
        if (dir == nullptr) {
            bad("data_dir", "pole wymagane");
        }
        // Tekst JSON to UTF-8; wąski `std::string` MSVC czytałby w stronie kodowej ANSI (WIN-001).
        const std::string d = text_of(*dir, "data_dir", 1024);
        cfg.data_dir = common::path_of(d);
        if (!cfg.data_dir.is_absolute()) {
            bad("data_dir", "wymagana ścieżka bezwzględna");
        }
        if (const json::value* db = o.if_contains("db_dir")) {  // 5d-23: baza na osobnych dyskach
            cfg.db_dir = common::path_of(text_of(*db, "db_dir", 1024));
            if (!cfg.db_dir->is_absolute()) {
                bad("db_dir", "wymagana ścieżka bezwzględna");
            }
        }
        if (const json::value* n = o.if_contains("name")) {
            cfg.name = text_of(*n, "name", 64);
        }

        const json::value* hosts = o.if_contains("hosts");
        if (hosts == nullptr || !hosts->is_array() || hosts->get_array().empty() ||
            hosts->get_array().size() > 16) {
            bad("hosts", "wymagana lista 1–16 nazw lub adresów serwera");
        }
        for (std::size_t i = 0; i < hosts->get_array().size(); ++i) {
            const std::string field = "hosts[" + std::to_string(i) + "]";
            cfg.hosts.push_back(host_of(text_of(hosts->get_array()[i], field, 253), field));
        }

        const json::value* priv = o.if_contains("private");
        if (priv == nullptr || !priv->is_array() || priv->get_array().empty() ||
            priv->get_array().size() > 8) {
            bad("private", "wymagana lista 1–8 nasłuchów {address, port}");
        }
        for (std::size_t i = 0; i < priv->get_array().size(); ++i) {
            cfg.private_listeners.push_back(
                listen_of(priv->get_array()[i], "private[" + std::to_string(i) + "]", false));
        }

        if (const json::value* pub = o.if_contains("public")) {
            const json::object& p = object_of(*pub, "public");
            only_keys(p, "public.", {"enabled", "address", "port", "allow_enroll", "tunnel_host"});
            const json::value* enabled = p.if_contains("enabled");
            if (enabled != nullptr && bool_of(*enabled, "public.enabled")) {
                json::object addr;
                if (const json::value* a = p.if_contains("address")) {
                    addr["address"] = *a;
                } else {
                    addr["address"] = "0.0.0.0";
                }
                if (const json::value* port = p.if_contains("port")) {
                    addr["port"] = *port;
                }
                cfg.public_listener = listen_of(addr, "public", true);
            }
            if (const json::value* e = p.if_contains("allow_enroll")) {
                cfg.allow_public_enroll = bool_of(*e, "public.allow_enroll");
            }
            if (const json::value* t = p.if_contains("tunnel_host")) {
                cfg.tunnel_host = host_of(text_of(*t, "public.tunnel_host", 253), "public.tunnel_host");
                if (cfg.tunnel_host.contains(':') || !cfg.tunnel_host.contains('.')) {
                    bad("public.tunnel_host", "wymagana nazwa domeny bez portu");
                }
            }
        }
        return cfg;
    } catch (const Bad& b) {
        return std::unexpected(b.message);
    }
}

std::expected<std::string, std::string> read_config_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("nie można otworzyć pliku konfiguracji " + common::utf8_of(file));
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    if (buf.str().size() > std::size_t{64} * 1024U) {
        return std::unexpected("plik konfiguracji większy niż 64 KiB");
    }
    return buf.str();
}

std::expected<ServerConfig, std::string> load_config(const std::filesystem::path& file) {
    const auto text = read_config_text(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    return parse_config(*text);
}

std::expected<std::string, std::string> with_private_address(std::string_view text,
                                                             const ListenAddress& next) {
    const auto old = parse_config(text);
    if (!old) {
        return std::unexpected(old.error());
    }
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    json::value doc = json::parse(text);  // poprawność sprawdził już `parse_config`
    json::object& o = doc.as_object();
    o["private"].as_array().front() = json::object{{"address", next.address}, {"port", next.port}};
    const std::string& was = old->private_listeners.front().address;
    const auto loopback = [](const std::string& h) {
        return h == "localhost" || h == "::1" || h.starts_with("127.");
    };
    const bool still_used =
        std::ranges::any_of(old->private_listeners.begin() + 1, old->private_listeners.end(),
                            [&](const ListenAddress& l) { return l.address == was; });
    const bool first = old->hosts.front() == was || loopback(old->hosts.front());
    json::array hosts;
    if (first) {
        hosts.emplace_back(next.address);
    }
    for (const std::string& h : old->hosts) {
        if (h != next.address && (h != was || loopback(h) || still_used)) {
            hosts.emplace_back(h);
        }
    }
    if (!first) {
        hosts.emplace_back(next.address);
    }
    o["hosts"] = std::move(hosts);
    std::string out = json::serialize(doc) + "\n";
    if (const auto check = parse_config(out); !check) {
        return std::unexpected(check.error());
    }
    return out;
}

std::expected<ServerConfig, std::string> load_or_init_config(const std::filesystem::path& file) {
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        return load_config(file);
    }
    std::filesystem::path base = file.parent_path();
    if (base.empty()) {
        base = std::filesystem::current_path(ec);
    } else if (!base.is_absolute()) {
        base = std::filesystem::absolute(base, ec);
    }
    ServerConfig cfg;
    cfg.data_dir = base / "srv_data";
    cfg.name = "EmuStart";
    cfg.hosts = {"127.0.0.1", "localhost"};
    cfg.private_listeners = {{"127.0.0.1", 8443}};

    // Zapis domyślnego es-server.json (niepowodzenie zapisu nie blokuje startu serwera).
    std::filesystem::create_directories(base, ec);
    json::object doc;
    doc["data_dir"] = common::utf8_of(cfg.data_dir);
    doc["name"] = cfg.name;
    doc["hosts"] = json::array{"127.0.0.1", "localhost"};
    doc["private"] = json::array{json::object{{"address", "127.0.0.1"}, {"port", 8443}}};
    if (std::ofstream out(file, std::ios::binary | std::ios::trunc); out) {
        out << json::serialize(doc) << '\n';
    }
    return cfg;
}

}  // namespace es::srv::main
