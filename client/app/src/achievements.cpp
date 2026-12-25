#include "es/cli/app/achievements.hpp"

#include "es/common/path.hpp"
#include "es/common/url.hpp"
#include "es/crypto/base64.hpp"
#include "es/crypto/hash.hpp"

#include <boost/json.hpp>
#include <openssl/evp.h>

#include <algorithm>
#include <memory>
#include <span>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kKey = "retroachievements";  // „nazwa:token”
constexpr std::size_t kBlock = 16;

bool alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// Obie wartości trafiają do plików ini, więc bez cudzysłowów, dwukropków i końców wiersza.
bool valid(std::string_view user, std::string_view token) {
    return !user.empty() && user.size() <= 64 && !token.empty() && token.size() <= 128 &&
           std::ranges::all_of(user, [](char c) { return alnum(c) || c == '_' || c == '-' || c == '.'; }) &&
           std::ranges::all_of(token, alnum);
}

std::string aes(std::string_view data, std::string_view user, bool encrypt) {
    auto key = crypto::sha256(user);
    for (int i = 0; i < 100; ++i) {
        key = crypto::sha256(std::span<const std::uint8_t>(key));
    }
    const std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                              &EVP_CIPHER_CTX_free);
    const std::span<const std::uint8_t> bytes(key);
    const std::vector<std::uint8_t> in(data.begin(), data.end());
    std::vector<std::uint8_t> out(in.size() + kBlock);
    int size = 0;
    if (!ctx ||
        EVP_CipherInit_ex(ctx.get(), EVP_aes_128_cbc(), nullptr, bytes.data(), bytes.subspan(kBlock).data(),
                          encrypt ? 1 : 0) != 1 ||
        EVP_CIPHER_CTX_set_padding(ctx.get(), 0) != 1 ||
        EVP_CipherUpdate(ctx.get(), out.data(), &size, in.data(), static_cast<int>(in.size())) != 1) {
        return {};
    }
    return {out.begin(), out.begin() + size};
}

std::string unquoted(std::string v) {
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
        return v.substr(1, v.size() - 2);
    }
    return v;
}

std::optional<RaAccount> read_account(const std::string& family, const fs::path& dir) {
    const auto get = [](const std::map<std::string, std::string>& m, const char* key) {
        const auto it = m.find(key);
        return it == m.end() ? std::string() : unquoted(it->second);
    };
    std::string user;
    std::string token;
    if (family == "duckstation") {
        const auto s = read_ini_section(dir / "settings.ini", "Cheevos");
        user = get(s, "Username");
        token = duckstation_plain_token(get(s, "Token"), user);
    } else if (family == "pcsx2") {
        const auto s = read_ini_section(dir / "inis" / "PCSX2.ini", "Achievements");
        user = get(s, "Username");
        token = get(read_ini_section(dir / "inis" / "secrets.ini", "Achievements"), "Token");
        if (token.empty()) {
            token = get(s, "Token");  // starsze wydania
        }
    } else if (family == "dolphin") {
        const auto s = read_ini_section(dir / "User" / "Config" / "RetroAchievements.ini", "Achievements");
        user = get(s, "Username");
        token = get(s, "ApiToken");
    } else if (family == "retroarch") {
        const auto s = read_flat_config(dir / "retroarch.cfg");
        user = get(s, "cheevos_username");
        token = get(s, "cheevos_token");
    }
    if (!valid(user, token)) {
        return std::nullopt;
    }
    return RaAccount{.user = user, .token = storage::SecretValue(token)};
}

}  // namespace

std::expected<RaAccount, KeyCheck> ra_check(std::string_view user, std::string_view password,
                                            const ArtSend& send) {
    if (!valid(user, "x") || password.empty() || password.size() > 512) {
        return std::unexpected(KeyCheck::malformed);
    }
    net::PublicRequest q;
    q.method = boost::beast::http::verb::post;
    q.url = "https://" + std::string(kRaHost) + "/dorequest.php";
    q.content_type = "application/x-www-form-urlencoded";
    q.body = "r=login2&u=" + common::url_encode(user) + "&p=" + common::url_encode(password);
    const auto res = send(q);
    if (!res) {
        return std::unexpected(KeyCheck::unavailable);
    }
    boost::system::error_code ec;
    const auto doc = boost::json::parse(res->body(), ec);
    const auto* o = ec ? nullptr : doc.if_object();
    const auto* success = o == nullptr ? nullptr : o->if_contains("Success");
    if (success == nullptr || !success->is_bool()) {
        return std::unexpected(KeyCheck::unavailable);  // strona błędu, nie odpowiedź na logowanie
    }
    if (!success->get_bool()) {
        return std::unexpected(res->result_int() == 429 || res->result_int() >= 500 ? KeyCheck::unavailable
                                                                                    : KeyCheck::rejected);
    }
    const auto text = [&](const char* name) {
        const auto* v = o->if_contains(name);
        return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string();
    };
    std::string name = text("User");
    if (name.empty()) {
        name = user;
    }
    const std::string token = text("Token");
    if (!valid(name, token)) {
        return std::unexpected(KeyCheck::unavailable);
    }
    return RaAccount{.user = name, .token = storage::SecretValue(token)};
}

KeyCheck ra_login(storage::SecretStore& keys, std::string_view user, std::string_view password,
                  const ArtSend& send) {
    const auto account = ra_check(user, password, send);
    return !account ? account.error() : ra_save(keys, *account) ? KeyCheck::saved : KeyCheck::not_saved;
}

bool ra_save(storage::SecretStore& keys, const RaAccount& account) {
    return valid(account.user, account.token.reveal()) &&
           keys.set(kKey, storage::SecretValue(account.user + ":" + std::string(account.token.reveal())))
               .has_value();
}

std::optional<RaAccount> ra_account(const storage::SecretStore& keys) {
    const auto stored = keys.get(kKey);
    if (!stored) {
        return std::nullopt;
    }
    const std::string_view v = stored->reveal();
    const auto colon = v.find(':');
    if (colon == std::string_view::npos || !valid(v.substr(0, colon), v.substr(colon + 1))) {
        return std::nullopt;
    }
    return RaAccount{.user = std::string(v.substr(0, colon)),
                     .token = storage::SecretValue(std::string(v.substr(colon + 1)))};
}

bool ra_logout(storage::SecretStore& keys) {
    return keys.erase(kKey).has_value();
}

std::vector<RaFound> ra_found(const fs::path& emulators) {
    std::vector<RaFound> out;
    for (const char* family : {"retroarch", "duckstation", "pcsx2", "dolphin"}) {
        std::error_code ec;
        for (fs::directory_iterator it(emulators / family, ec), end; !ec && it != end; it.increment(ec)) {
            if (auto account = read_account(family, it->path())) {
                out.push_back({.family = family, .account = std::move(*account)});
                break;
            }
        }
    }
    return out;
}

std::map<fs::path, IniValues> ra_session(std::string_view family, const fs::path& emu_dir,
                                         const RaAccount& account, std::int64_t unix_seconds) {
    const std::string token(account.token.reveal());
    const std::string now = std::to_string(unix_seconds);
    const char* hardcore = account.hardcore ? "true" : "false";
    if (family == "duckstation") {
        return {{emu_dir / "settings.ini",
                 {{"Cheevos|Enabled", "true"},
                  {"Cheevos|Username", account.user},
                  {"Cheevos|Token", duckstation_token(token, account.user)},
                  {"Cheevos|LoginTimestamp", now},
                  {"Cheevos|ChallengeMode", hardcore}}}};
    }
    if (family == "pcsx2") {
        return {{emu_dir / "inis" / "PCSX2.ini",
                 {{"Achievements|Enabled", "true"},
                  {"Achievements|Username", account.user},
                  {"Achievements|LoginTimestamp", now},
                  {"Achievements|ChallengeMode", hardcore}}},
                {emu_dir / "inis" / "secrets.ini", {{"Achievements|Token", token}}}};
    }
    if (family == "dolphin") {
        return {{emu_dir / "User" / "Config" / "RetroAchievements.ini",
                 {{"Achievements|Enabled", "True"},
                  {"Achievements|Username", account.user},
                  {"Achievements|ApiToken", token},
                  {"Achievements|HardcoreEnabled", account.hardcore ? "True" : "False"}}}};
    }
    return {};
}

std::map<std::string, std::string> ra_retroarch(const RaAccount& account) {
    return {{"cheevos_enable", "true"},
            {"cheevos_username", account.user},
            {"cheevos_password", ""},
            {"cheevos_token", std::string(account.token.reveal())},
            {"cheevos_hardcore_mode_enable", account.hardcore ? "true" : "false"}};
}

std::string duckstation_token(std::string_view token, std::string_view user) {
    std::string data(token);
    data.resize((data.size() + kBlock - 1) / kBlock * kBlock, '\0');
    const std::string sealed = aes(data, user, true);
    std::string out = crypto::base64url_encode(std::vector<std::uint8_t>(sealed.begin(), sealed.end()));
    std::ranges::replace(out, '-', '+');
    std::ranges::replace(out, '_', '/');
    out.resize((out.size() + 3) / 4 * 4, '=');
    return out;
}

std::string duckstation_plain_token(std::string_view stored, std::string_view user) {
    std::string text(stored.substr(0, stored.find('=')));
    std::ranges::replace(text, '+', '-');
    std::ranges::replace(text, '/', '_');
    const auto sealed = crypto::base64url_decode(text);
    if (!sealed || sealed->empty() || sealed->size() % kBlock != 0) {
        return {};
    }
    std::string plain = aes({sealed->begin(), sealed->end()}, user, false);
    plain.resize(std::min(plain.size(), plain.find('\0')));
    return std::ranges::all_of(plain, alnum) ? plain : std::string();  // inny komputer albo nazwa
}

}  // namespace es::cli::app
