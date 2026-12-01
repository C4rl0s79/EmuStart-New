#pragma once

// es-admin jako program konsoli (Etap 3, decyzja użytkownika 2026-12-01; panel QML w etapie 4). Bez logiki
// biznesowej (ARCHITECTURE §8): każde polecenie to jedno żądanie do `/api/v1/admin/...` przez named pipe (ADR
// 0019), wynik z DTO `es_api`. Transport jest wstrzykiwany, więc polecenia testuje się bez serwera.

#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace es::admin {

using Request = boost::beast::http::request<boost::beast::http::string_body>;
using Response = boost::beast::http::response<boost::beast::http::string_body>;

// Kody wyjścia.
inline constexpr int kOk = 0;
inline constexpr int kServerError = 1;  // odpowiedź problem+json
inline constexpr int kUsage = 2;        // złe argumenty
inline constexpr int kNoServer = 3;     // brak połączenia z serwerem

struct Options {
    std::wstring pipe;  // puste = domyślna nazwa `admin_ipc`
    std::filesystem::path
        server;         // oczekiwany obraz procesu serwera; puste = es-server.exe obok es-admin.exe
    bool json = false;  // surowa odpowiedź zamiast tabeli
};

using Send = std::function<std::expected<Response, std::string>(Request)>;
using Connect = std::function<std::expected<Send, std::string>(const Options&)>;

struct Io {
    std::ostream& out;
    std::ostream& err;
    // Hasło albo sekret bez echa; `twice` = potwierdzenie. nullopt = przerwano albo wpisy różne.
    std::function<std::optional<std::string>(std::string_view prompt, bool twice)> read_secret;
};

// `args` bez nazwy programu, w UTF-8. Zwraca kod wyjścia.
[[nodiscard]] int run(const std::vector<std::string>& args, const Connect& connect, Io& io);

}  // namespace es::admin
