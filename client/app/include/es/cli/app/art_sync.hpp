#pragma once

// Grafiki od dostawców (7-5, ADR 0020): wybory z serwera (`/me/art-choices`), pobranie wybranych plików przez
// `es-imgdec` do `data/images` i wyszukanie brakujących u dostawców, do których gracz podał klucz. Zapytania
// i pliki idą równolegle, baza zostaje w wątku wywołującego `next`; przerwana praca wznawia się z bazy.
// Grafika sklepu zostaje, dopóki gracz nie wybierze innej; wyjątek: `replaces_store`.

#include "es/cli/app/art_provider.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/db/sqlite.hpp"
#include "es/imgdec/image_decoder.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Logo gier GOG: znalezione u dostawcy zastępuje logo sklepu (decyzja użytkownika 2026-12-23). Okładka ROM-u
// z serwera (IGDB, 8-60) jest zapasowa: ustępuje każdej znalezionej.
[[nodiscard]] bool replaces_store(std::string_view target, api::MediaKind kind);

class ArtSync {
public:
    using Decode = std::function<imgdec::MediaResult<imgdec::ReencodedImage>(std::span<const std::uint8_t>,
                                                                             const imgdec::DecodeRequest&)>;
    using Pauses = std::map<api::ArtProvider, std::chrono::steady_clock::time_point>;
    struct Options {
        std::vector<ArtProviderClient> providers;  // kolejność = pierwszeństwo; z `interval` na końcu
        ArtSend download;                          // pliki; bez kluczy
        Decode decode;
        std::function<std::int64_t()> now;  // ms UTC
        // Naraz; przy więcej niż 1 `providers`, `download` i `decode` są wołane z wielu wątków.
        std::size_t searches = 1;
        std::size_t downloads = 1;
        Pauses pauses;  // o które serwisy prosiły w poprzedniej rundzie
    };
    ArtSync(Session& session, db::Database& db, std::filesystem::path dir, Options options)
        : session_(&session), db_(&db), dir_(std::move(dir)), options_(std::move(options)) {}

    // Zmiany z serwera i kolejka pracy. false = nic do zrobienia.
    [[nodiscard]] ClientResult<bool> begin();

    struct Progress {
        bool done = false;
        std::optional<api::ArtProvider> rejected;  // dostawca odrzucił klucz; praca idzie dalej bez niego
        std::chrono::seconds wait{0};  // wszyscy potrzebni dostawcy czekają: następny krok po tym czasie
    };
    // Zbiera gotowe odpowiedzi i wysyła następne zapytania; czeka najwyżej ułamek sekundy.
    [[nodiscard]] ClientResult<Progress> next();

    // Pliki do pobrania na starcie i wszystkie gry: gotowe i niedawno sprawdzone liczą się jako zrobione.
    // Po nich osobny licznik gier pytanych jeszcze w serwisie dodatkowym.
    [[nodiscard]] bool extras() const noexcept { return finished_ == queue_.size() && extra_ > extra_done_; }
    [[nodiscard]] std::size_t position() const noexcept {
        return extras() ? extra_done_ : files_ + ready_ + finished_;
    }
    [[nodiscard]] std::size_t total() const noexcept {
        return extras() ? extra_ : files_total_ + ready_ + queue_.size();
    }
    [[nodiscard]] bool take_changes() noexcept {
        const bool changed = changed_;
        changed_ = false;
        return changed;
    }
    [[nodiscard]] std::size_t downloaded() const noexcept { return downloaded_; }

    // Wybrane pliki są na dysku albo ich serwisy nie odpowiadają: teraz nic więcej nie przybędzie.
    [[nodiscard]] bool files_settled() const noexcept { return files_done_; }
    [[nodiscard]] const Pauses& pauses() const noexcept { return options_.pauses; }
    // Dla każdego serwisu zostaje dłuższa przerwa.
    static void keep_later(Pauses& known, const Pauses& more);

    // Wybór gracza od razu na serwer i do bazy; bez dostawcy = wybór usunięty.
    [[nodiscard]] static ClientResult<void> choose(Session& session, db::Database& db,
                                                   const api::ArtChoice& choice);

    // Gra wskazana przez gracza w serwisie; ważniejsza niż szukanie po tytule (7-38).
    struct Match {
        std::string id;
        std::string title;
        bool operator==(const Match&) const = default;
    };
    using Matches = std::map<std::pair<std::string, api::ArtProvider>, Match>;  // klucz gry i serwis
    [[nodiscard]] static ClientResult<Matches> matches(db::Database& db);
    // Serwis pytany jest o tę grę od nowa; pusty numer = wskazanie usunięte.
    [[nodiscard]] static ClientResult<void> remember(db::Database& db, const std::string& target,
                                                     api::ArtProvider provider, const Match& match);

    struct Picture {
        std::string sha256;
        bool manual = false;
    };
    // Pobrane statyczne grafiki rodzaju: klucz gry albo platformy → plik w `data/images`.
    [[nodiscard]] static ClientResult<std::map<std::string, Picture>> pictures(db::Database& db,
                                                                               api::MediaKind kind);

    // Ręczne wybory dla animacji: wszystkie animowane i tła statyczne (te wyłączają szukanie animowanego).
    struct Own {
        std::string target;
        api::MediaKind kind;
        api::ArtProvider provider;
        std::string ref;
        bool animated = false;
        bool operator==(const Own&) const = default;
    };
    [[nodiscard]] static ClientResult<std::vector<Own>> own(db::Database& db);

private:
    struct Job {
        std::string target;
        ArtGame game;
        std::vector<api::MediaKind> missing;
        std::size_t provider = 0;
        std::optional<std::string> id;  // gra u dostawcy; brak = jeszcze nierozpoznana
        std::size_t kind = 0;
        // Zapytanie w toku: najwyżej jedno z dwóch.
        std::future<std::expected<std::optional<std::string>, ArtFail>> identified;
        std::future<std::expected<ArtPage, ArtFail>> page;
        bool extra = false;  // policzona: czeka już tylko na serwis dodatkowy
    };
    [[nodiscard]] static bool busy(const Job& job);
    [[nodiscard]] bool full(std::size_t provider) const;
    void count();
    struct File {
        bool unavailable = false;  // awaria serwisu, nie pliku
        bool refused = false;      // serwis wymaga klucza, którego gracz nie ma
        std::vector<std::uint8_t> bytes;
    };
    struct Download {
        std::string provider;
        std::string ref;
        std::future<File> file;
    };
    [[nodiscard]] static ClientResult<void> settle_copied(Session& session, db::Database& db);
    [[nodiscard]] ClientResult<void> pull();
    [[nodiscard]] ClientResult<void> push();
    [[nodiscard]] ClientResult<void> start_downloads();
    [[nodiscard]] File fetch(const std::string& kind, const std::string& provider,
                             const std::string& ref) const;
    [[nodiscard]] ClientResult<void> save_file(const Download& d, const File& file);
    [[nodiscard]] ClientResult<bool> ask(
        Job& job);  // false = gra skończona; bez zapytania = czeka na dostawcę
    [[nodiscard]] ClientResult<Progress> take(Job& job);
    [[nodiscard]] bool answered() const;
    [[nodiscard]] ClientResult<void> mark_searched(const Job& job, std::int64_t again);
    [[nodiscard]] ClientResult<void> check_files();

    Session* session_;
    db::Database* db_;
    std::filesystem::path dir_;
    Options options_;
    std::vector<Job> queue_;
    std::size_t at_ = 0;
    std::size_t ready_ = 0;
    std::size_t downloaded_ = 0;
    bool changed_ = false;
    std::size_t files_ = 0;
    std::size_t files_total_ = 0;
    bool files_done_ = false;
    bool look_for_files_ = true;  // od ostatniego sprawdzenia coś się zmieniło
    std::size_t finished_ = 0;
    std::size_t extra_ = 0;  // gry, które doszły do serwisu dodatkowego
    std::size_t extra_done_ = 0;
    Matches matches_;
    std::set<std::string> closed_;  // serwisy, które w tej rundzie nie dają plików
    std::vector<bool> off_;         // dostawcy wyłączeni do końca rundy
    std::vector<std::chrono::steady_clock::time_point> free_at_;  // dostawca przyjmie następne zapytanie
    // Na końcu: niszczone pierwsze, a zapytania w toku korzystają z `options_`.
    std::list<Job> asking_;
    std::vector<std::list<Job>> waiting_;  // dla każdego dostawcy: gry czekające, aż przyjmie zapytanie
    std::list<Download> downloads_;
};

}  // namespace es::cli::app
