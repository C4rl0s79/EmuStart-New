// Polecenia sesji podniesienia (5c-23): kodowanie i sprawdzanie bez Windows API.
#include "es/cli/app/gog_elevated.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace es::cli::app {

namespace {

namespace json = boost::json;
namespace fs = std::filesystem;

constexpr std::array kTypes{"sz", "expand_sz", "dword", "binary"};
constexpr std::size_t kMaxValues = 4096;

json::object value_json(const RegValue& v) {
    std::string data = v.data;
    if (v.type == RegType::binary) {
        const auto* b = reinterpret_cast<const std::uint8_t*>(v.data.data());  // NOLINT(*-reinterpret-cast)
        data = crypto::to_hex(std::span(b, v.data.size()));
    }
    return {{"subkey", v.subkey},
            {"name", v.name},
            {"type", kTypes.at(static_cast<std::size_t>(v.type))},
            {"data", data},
            {"wow64", v.wow64}};
}

const json::string* text_of(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr ? v->if_string() : nullptr;
}

// Wartość HKLM z polecenia; nullopt = zły format albo poza allowlistą.
std::optional<RegValue> value_from(const json::value& j, bool key_only) {
    const json::object* o = j.if_object();
    if (o == nullptr) {
        return std::nullopt;
    }
    const json::string* subkey = text_of(*o, "subkey");
    const json::string* name = text_of(*o, "name");
    const json::string* type = text_of(*o, "type");
    const json::string* data = text_of(*o, "data");
    const json::value* wow = o->if_contains("wow64");
    if (subkey == nullptr || name == nullptr || type == nullptr || data == nullptr || wow == nullptr ||
        !wow->is_bool()) {
        return std::nullopt;
    }
    RegValue v;
    v.hive = RegHive::hklm;
    v.subkey = std::string(*subkey);
    v.name = std::string(*name);
    v.wow64 = wow->as_bool();
    const auto t = std::ranges::find(kTypes, std::string_view(*type));
    if (t == kTypes.end()) {
        return std::nullopt;
    }
    v.type = static_cast<RegType>(t - kTypes.begin());
    v.data = std::string(*data);
    if (v.type == RegType::binary) {
        auto raw = crypto::from_hex(v.data);
        if (!raw) {
            return std::nullopt;
        }
        v.data.assign(raw->begin(), raw->end());
    }
    if (key_only ? !allowed_subkey(v.subkey) : !check_reg_value(v)) {
        return std::nullopt;
    }
    return v;
}

std::optional<std::vector<RegValue>> values_from(const json::value* j, bool key_only) {
    const json::array* a = j != nullptr ? j->if_array() : nullptr;
    if (a == nullptr || a->size() > kMaxValues) {
        return std::nullopt;
    }
    std::vector<RegValue> out;
    for (const json::value& x : *a) {
        auto v = value_from(x, key_only);
        if (!v) {
            return std::nullopt;
        }
        out.push_back(std::move(*v));
    }
    return out;
}

std::string refuse(std::string_view why) {
    return json::serialize(json::object{{"ok", false}, {"error", why}});
}

constexpr std::array kKinds{"done", "declined", "rejected", "failed"};

}  // namespace

std::string encode_redist_request(std::string_view id) {
    return json::serialize(json::object{{"op", "redist"}, {"id", id}});
}

std::string encode_reg_request(const std::vector<RegValue>& values, bool remove,
                               const std::vector<RegValue>& drop_keys) {
    json::array vs;
    for (const RegValue& v : values) {
        vs.push_back(value_json(v));
    }
    json::array ks;
    for (const RegValue& k : drop_keys) {
        ks.push_back(value_json(k));
    }
    return json::serialize(json::object{
        {"op", "reg"}, {"values", std::move(vs)}, {"remove", remove}, {"drop_keys", std::move(ks)}});
}

std::string encode_admin_request(const AdminOp& op) {
    return json::serialize(json::object{{"op", "admin"}, {"step", admin_op_json(op)}});
}

std::string encode_sdb_request(const fs::path& file, std::string_view guid, bool remove) {
    return json::serialize(
        json::object{{"op", "sdb"}, {"file", common::utf8_of(file)}, {"guid", guid}, {"remove", remove}});
}

std::string handle_elevated_request(std::string_view request, const ElevatedHandlers& handlers) {
    boost::system::error_code ec;
    const json::value parsed = json::parse(request, ec);
    const json::object* o = ec ? nullptr : parsed.if_object();
    const json::string* op = o != nullptr ? text_of(*o, "op") : nullptr;
    if (op == nullptr) {
        return refuse("polecenie nieczytelne");
    }
    if (*op == "redist") {
        const json::string* id = text_of(*o, "id");
        // `redist_arguments` dopasowuje początek nazwy: `id` jest też nazwą katalogu, więc tylko proste
        // znaki.
        const bool plain = id != nullptr && !id->empty() && id->size() <= 64 &&
                           id->find("..") == json::string::npos && std::ranges::all_of(*id, [](char c) {
                               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                      (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
                           });
        const auto args = plain ? redist_arguments(*id) : std::nullopt;
        if (!args) {
            return refuse("redist spoza tablicy");
        }
        const auto exe = redist_installer(handlers.redist_root / std::string(*id));
        if (!exe) {
            return refuse("brak instalatora redist");
        }
        const RedistOutcome out = handlers.redist(*exe, *args, *id);
        return json::serialize(json::object{{"ok", true},
                                            {"kind", kKinds.at(static_cast<std::size_t>(out.kind))},
                                            {"exit", out.exit_code},
                                            {"note", out.note}});
    }
    if (*op == "reg") {
        auto values = values_from(o->if_contains("values"), false);
        auto keys = values_from(o->if_contains("drop_keys"), true);
        const json::value* remove = o->if_contains("remove");
        if (!values || !keys || remove == nullptr || !remove->is_bool()) {
            return refuse("wpis rejestru spoza allowlisty");
        }
        if (!remove->as_bool() && !keys->empty()) {
            return refuse("drop_keys tylko przy usuwaniu");
        }
        auto run = handlers.reg(*values, remove->as_bool(), *keys);
        if (!run) {
            return refuse(run.error().message);
        }
        return json::serialize(json::object{
            {"ok", true}, {"launched", run->launched}, {"exit", run->exit_code}, {"error", run->error}});
    }
    if (*op == "admin") {
        const json::string* step = text_of(*o, "step");
        auto a = step != nullptr ? admin_op_from(*step) : std::nullopt;
        if (!a) {
            return refuse("krok administratora: złe polecenie");
        }
        a->admin = true;
        if (const std::string why = check_admin_op(*a); !why.empty()) {
            return refuse(why);
        }
        auto run = handlers.admin(*a);
        if (!run) {
            return refuse(run.error().message);
        }
        return json::serialize(json::object{
            {"ok", true}, {"launched", run->launched}, {"exit", run->exit_code}, {"error", run->error}});
    }
    if (*op == "sdb") {
        const json::string* file = text_of(*o, "file");
        const json::string* guid = text_of(*o, "guid");
        const json::value* remove = o->if_contains("remove");
        const auto id = guid != nullptr ? sdb_guid(*guid) : std::nullopt;
        if (file == nullptr || !id || remove == nullptr || !remove->is_bool()) {
            return refuse("baza zgodności: złe polecenie");
        }
        const fs::path path = common::path_of(std::string(*file));
        // Instalacja: `run_sdbinst` sprawdza jeszcze, że to zwykły plik do 1 MiB, trzymany do końca
        // `sdbinst`.
        std::string ext = common::utf8_of(path.extension());
        std::ranges::transform(ext, ext.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!remove->as_bool() && (!path.is_absolute() || ext != ".sdb")) {  // `GOGGAME.SDB` jak w planerze
            return refuse("baza zgodności: plik nie jest bezwzględną ścieżką .sdb");
        }
        auto run = handlers.sdb(path, *id, remove->as_bool());
        if (!run) {
            return refuse(run.error().message);
        }
        return json::serialize(json::object{
            {"ok", true}, {"launched", run->launched}, {"exit", run->exit_code}, {"error", run->error}});
    }
    return refuse("nieznana operacja");
}

std::optional<std::uint32_t> u32_of(const json::value* v) {
    if (v == nullptr) {
        return std::nullopt;
    }
    if (const auto* u = v->if_uint64(); u != nullptr && *u <= std::numeric_limits<std::uint32_t>::max()) {
        return static_cast<std::uint32_t>(*u);
    }
    if (const auto* i = v->if_int64();
        i != nullptr && *i >= 0 && *i <= std::numeric_limits<std::uint32_t>::max()) {
        return static_cast<std::uint32_t>(*i);
    }
    return std::nullopt;
}

RedistOutcome decode_redist_reply(std::string_view reply) {
    boost::system::error_code ec;
    const json::value parsed = json::parse(reply, ec);
    const json::object* o = ec ? nullptr : parsed.if_object();
    const json::value* ok = o != nullptr ? o->if_contains("ok") : nullptr;
    if (ok == nullptr || !ok->is_bool()) {
        return {RedistOutcome::Kind::failed, 0, "odpowiedź es-elevate nieczytelna"};
    }
    if (!ok->as_bool()) {
        const json::string* why = text_of(*o, "error");
        return {RedistOutcome::Kind::rejected, 0, "es-elevate: " + std::string(why ? *why : "odmowa")};
    }
    const json::string* kind = text_of(*o, "kind");
    const auto exit = u32_of(o->if_contains("exit"));
    const json::string* note = text_of(*o, "note");
    const auto k = kind != nullptr ? std::ranges::find(kKinds, std::string_view(*kind)) : kKinds.end();
    if (k == kKinds.end() || !exit || note == nullptr) {
        return {RedistOutcome::Kind::failed, 0, "odpowiedź es-elevate nieczytelna"};
    }
    return {static_cast<RedistOutcome::Kind>(k - kKinds.begin()), *exit, std::string(*note)};
}

ClientResult<ElevatedRun> decode_reg_reply(std::string_view reply) {
    const auto bad = [](std::string m) {
        return std::unexpected(ClientError{ClientErrc::protocol, std::move(m)});
    };
    boost::system::error_code ec;
    const json::value parsed = json::parse(reply, ec);
    const json::object* o = ec ? nullptr : parsed.if_object();
    const json::value* ok = o != nullptr ? o->if_contains("ok") : nullptr;
    if (ok == nullptr || !ok->is_bool()) {
        return bad("odpowiedź es-elevate nieczytelna");
    }
    if (!ok->as_bool()) {
        const json::string* why = text_of(*o, "error");
        return bad("es-elevate: " + std::string(why ? *why : "odmowa"));
    }
    const json::value* launched = o->if_contains("launched");
    const auto exit = u32_of(o->if_contains("exit"));
    const auto error = u32_of(o->if_contains("error"));
    if (launched == nullptr || !launched->is_bool() || !exit || !error) {
        return bad("odpowiedź es-elevate nieczytelna");
    }
    return ElevatedRun{launched->as_bool(), *exit, *error};
}

}  // namespace es::cli::app
