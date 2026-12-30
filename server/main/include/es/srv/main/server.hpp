#pragma once

// Złożenie `es-server` (ARCHITECTURE §5, §7): dane w `<server_data>`, usługi, nasłuchy TLS i wątek zadań w
// tle. Jedno połączenie SQLite; każdy dostęp (HTTP, hub, zadania) bierze `db_mutex` hubu.

#include "es/srv/admin_ipc/pipe.hpp"
#include "es/srv/main/config.hpp"

#include <boost/asio/ip/tcp.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace es::srv::main {

// Uszkodzona baza i najnowsza sprawna kopia, którą można ją zastąpić (7-23).
struct RestoreOffer {
    std::string damage;
    std::string backup;     // nazwa pliku kopii
    std::int64_t made = 0;  // ms UTC
};

struct ServerOptions {
    bool test_hashing = false;                           // Argon2 MINIMUM zamiast MODERATE (tylko testy)
    std::chrono::milliseconds job_tick{1'000};           // okres pętli zadań, gdy nic nie czeka
    std::chrono::milliseconds checkpoint_every{30'000};  // przenoszenie dziennika WAL do pliku bazy w tle
    std::function<std::int64_t()> now;                   // ms UTC; puste = zegar systemowy
    int media_per_minute = 600;  // limit grafik na urządzenie; testy: mniejszy zamiast setek zapytań
    std::size_t public_requests_per_second =
        10;  // limit na adres spoza domu; testy: mniejszy, bo CI bywa wolne
    // Harmonogram GC i `gog_verify`. Wyłączany w testach, które piszą do magazynu poza zadaniami (GC nie
    // widzi takiego zapisu i usuwa świeże chunki bez manifestu).
    bool schedule_maintenance = true;
    bool internet = true;  // testy: `false` = pobieranie emulatorów, wydań i opisów kończy się błędem od razu
    // Panel lokalny (ADR 0019): nazwa named pipe; nullopt = bez panelu (testy, które go nie potrzebują).
    std::optional<std::wstring> admin_pipe = std::wstring(admin_ipc::kDefaultPipeName);
    // Sesja konsoli dla kontroli wywołującego; puste = WTSGetActiveConsoleSessionId (produkcja).
    std::function<std::uint32_t()> admin_console_session;
    // Ścieżka pliku `es-server.json` dla `POST /admin/server/reload` (pusta = przeładowanie niedostępne).
    std::filesystem::path config_path;
    // Pytanie do użytkownika przy uszkodzonej bazie; puste albo `false` = serwer nie rusza i nic nie zmienia.
    std::function<bool(const RestoreOffer&)> confirm_restore;
    // Wywoływane przy `POST /admin/server/restart` — `main.cpp` zamyka serwer i uruchamia ponownie.
    std::function<void()> on_restart_requested;
    // Rozpakowana i sprawdzona nowa wersja czeka w `update_files` — `main.cpp` zamyka serwer i ją instaluje.
    std::function<void(const std::string& version)> on_update_requested;
    std::filesystem::path update_files;        // puste = bez instalowania z panelu
    std::optional<std::string> failed_update;  // ta wersja przed chwilą nie wystartowała i wróciła poprzednia
    std::int64_t update_started = 0;           // ms; tylko kopia bazy od tej chwili wraca bez pytania
};

class Server {
public:
    // Błąd startu jako tekst do pokazania (bez sekretów).
    [[nodiscard]] static std::expected<std::unique_ptr<Server>, std::string> start(
        const ServerConfig& config, const ServerOptions& options = {});
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    ~Server();

    // Zatrzymuje nasłuchy i wątek zadań; idempotentne.
    void stop() noexcept;

    [[nodiscard]] std::vector<boost::asio::ip::tcp::endpoint> bound() const;
    [[nodiscard]] const std::string& server_id() const noexcept;
    // Bieżący krok zadania w tle po polsku (okno serwera, 5d-4), np. „Pobieranie gry GOG 1207664663 — dane
    // 37%”; nullopt = nic się nie wykonuje. Wolno wołać z innego wątku, także w trakcie `stop()`.
    [[nodiscard]] std::optional<std::string> activity_text() const;
    [[nodiscard]] const std::string& spki_sha256() const noexcept;
    // Liczba paczek zadań wykonanych przez wątek w tle (testy i diagnostyka).
    [[nodiscard]] std::uint64_t job_steps() const noexcept;

    struct Impl;

private:
    explicit Server(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace es::srv::main
