#pragma once

// Rejestracja urządzenia i sesja klienta (ADR 0006): login i hasło zawsze, kod administratora opcjonalnie
// (bez kodu: zgłoszenie i odpytywanie `poll`). Pin SPKI pochodzi z kodu albo QR (`enroll_uri`), nigdy z
// `/info`. `Session` trzyma `device_token` tylko w pamięci i wydaje `access_token` (1 h), odnawiany przed
// wygaśnięciem i po 401. Bez Qt.

#include "es/api/dto.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/crypto/aead.hpp"
#include "es/net/https_client.hpp"

#include <atomic>
#include <chrono>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

enum class ClientErrc {
    network,        // serwer niedostępny
    pin_mismatch,   // klucz serwera inny niż przypięty (T-11)
    rejected,       // 401: zły login, hasło, kod albo unieważnione urządzenie
    token_expired,  // kanał zdarzeń 4001: token dostępu wygasł albo wylogowany — odnowić i połączyć ponownie
    forbidden,      // 403: np. rejestracja wyłączona w strefie publicznej
    rate_limited,   // 429
    denied,         // zgłoszenie odrzucone przez administratora
    expired,        // zgłoszenie wygasło bez decyzji
    cancelled,
    token_lost,    // zatwierdzone, ale token urządzenia (wydawany raz, R3-06) nie dotarł do klienta
    protocol,      // odpowiedź spoza kontraktu
    storage,       // błąd lokalnej bazy klienta
    disk,          // błąd plików na dysku klienta
    no_space,      // za mało wolnego miejsca (T-44)
    paused,        // przerwane na żądanie; stan zostaje do wznowienia
    version_gone,  // 410: wersja pakietu wycofana w trakcie (nowy indeks i plan)
};

struct ClientError {
    ClientErrc code = ClientErrc::protocol;
    std::string message;
};

template <class T>
using ClientResult = std::expected<T, ClientError>;

struct EnrollTarget {
    std::vector<infra::ServerEndpoint> endpoints;
    std::string spki_sha256;  // pin z kodu albo QR
    std::string host;         // nagłówek Host
    std::optional<std::string> code;
    std::optional<crypto::SecretKey> vault_key;  // jednorazowy klucz parowania z QR (`&vk=…`)
};

// `esn-enroll:?host=…&port=…[&alt=adres:port…][&web=nazwa]&code=…&fp=…` (ADR 0006): adres główny, dalsze
// adresy serwera i nazwa za tunelem (port 443, zwykły certyfikat); nullopt dla każdej innej postaci.
[[nodiscard]] std::optional<EnrollTarget> parse_enroll_uri(std::string_view uri);

struct Credentials {
    std::string login;
    std::string password;
    std::string device_name;
};

struct EnrollOptions {
    net::HttpsOptions http;
    std::function<void(std::chrono::seconds)>
        sleep;                        // między odpytaniami; puste = std::this_thread::sleep_for
    std::function<bool()> cancelled;  // przerwanie oczekiwania na decyzję administratora
    std::function<void()> waiting;    // serwer przyjął zgłoszenie i czeka na administratora
};

struct EnrolledDevice {
    infra::DeviceIdentity identity;
    std::optional<api::VaultBox> vault_transfer;
};

// Zwraca tożsamość gotową do `infra::save_device` oraz ewentualną paczkę klucza sejfu.
[[nodiscard]] ClientResult<EnrolledDevice> enroll_with_vault(const EnrollTarget& target,
                                                             const Credentials& who,
                                                             const EnrollOptions& options = {});
[[nodiscard]] ClientResult<infra::DeviceIdentity> enroll(const EnrollTarget& target, const Credentials& who,
                                                         const EnrollOptions& options = {});

class Session {
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    explicit Session(infra::DeviceIdentity identity, const net::HttpsOptions& http = {}, Clock clock = {});

    // Ważny `access_token` (odnawiany na minutę przed końcem godziny).
    [[nodiscard]] ClientResult<std::string> access_token();
    // Żądanie z `Authorization`; po 401 jedno odnowienie tokenu i ponowienie. Bezpieczne z wielu wątków
    // (pula pobierania): token pod muteksem, żądania równolegle. Po 429 czeka chwilę i ponawia; praca w tle
    // z `Busy::yield` dostaje 429 od razu i sama ustępuje.
    enum class Busy { wait, yield };
    [[nodiscard]] ClientResult<net::Response> send(net::Request request, Busy busy = Busy::wait);

    [[nodiscard]] const infra::DeviceIdentity& identity() const noexcept { return identity_; }
    // Konto z ostatniego tokenu; puste przed pierwszym połączeniem.
    [[nodiscard]] std::string login();
    [[nodiscard]] std::int64_t user_id();  // 0 = jak wyżej
    // Dopóki nie wiadomo, czyje to konto (po rejestracji od nowa), sesja działa jak bez serwera: nic nie
    // wysyła, a zapisy i czas gry zostają na komputerze. Wyjątek: `access_token`, który pyta o konto.
    void hold(bool on) { held_ = on; }
    // Ostatnie żądanie nie dotarło do serwera, a od tego czasu nie minęło 5 minut. Pytanie wyłączonego
    // serwera trwa dziesiątki sekund, więc z tym stanem gra startuje z zapamiętanych danych bez czekania.
    [[nodiscard]] bool offline() const;
    // Serwer znów odpowiada albo program był uśpiony: następne żądanie idzie do sieci.
    void recheck() { unreachable_at_ = std::chrono::steady_clock::time_point{}; }
    // Adresy serwera, na początku ten, który odpowiedział ostatnio.
    [[nodiscard]] std::vector<net::Endpoint> endpoints() const;

    // Odnowienie tokenu; `seen` = token, który serwer odrzucił (inny wątek mógł go już odnowić). Bez `seen`:
    // zawsze nowy (kanał zdarzeń zamknięty kodem 4001). 401 → `rejected` (urządzenie nieważne).
    [[nodiscard]] ClientResult<std::string> refresh(const std::optional<std::string>& seen = std::nullopt);

private:
    [[nodiscard]] ClientResult<std::string> refresh_locked();
    net::NetResult<net::Response> ask(const net::Request& request, int busy_retries);

    infra::DeviceIdentity identity_;
    net::HttpsClient http_;
    std::function<void(std::chrono::milliseconds)> sleep_;
    Clock clock_;
    std::atomic<std::chrono::steady_clock::time_point> unreachable_at_{};  // zero = serwer odpowiada
    std::atomic<bool> held_{false};
    std::atomic<bool> contacted_{false};  // serwer odpowiedział w tym uruchomieniu
    std::mutex token_mu_;
    std::optional<std::string> token_;
    std::string login_;
    std::int64_t user_id_ = 0;
    std::chrono::steady_clock::time_point renew_at_{};
};

}  // namespace es::cli::app
