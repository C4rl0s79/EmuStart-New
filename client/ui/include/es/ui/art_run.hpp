#pragma once
// Jedna runda szukania grafik (7-5) i jedna rozpoznawania serii (7-7c), krok po kroku w wątku sieci (8-36).
// `ClientCore` tworzy rundę i dostaje wyniki kroków; z innego wątku wolno wołać tylko `stop`.

#include "es/cli/app/art_sync.hpp"
#include "es/cli/app/series_sync.hpp"
#include "es/net/public_https.hpp"
#include "es/storage/secret_store.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace es::ui {

class ArtRun {
public:
    // `keys` czytane tylko tutaj: runda trzyma kopie kluczy.
    ArtRun(cli::app::Session& session, db::Database& db, const storage::SecretStore* keys,
           const std::filesystem::path& data, const std::filesystem::path& decoder,
           cli::app::ArtSync::Pauses pauses);
    ArtRun(const ArtRun&) = delete;
    ArtRun& operator=(const ArtRun&) = delete;
    ArtRun(ArtRun&&) = delete;
    ArtRun& operator=(ArtRun&&) = delete;
    ~ArtRun() { stop(); }

    struct Step {
        std::string error;
        std::optional<api::ArtProvider> rejected;
        cli::app::ArtSync::Pauses pauses;
        std::chrono::seconds wait{0};
        bool changed = false;
        bool nothing = false;  // nie było czego szukać
        bool over = false;
        bool settled = false;
        bool extras = false;
        std::size_t before = 0;  // pobrane przed krokiem i po nim
        std::size_t downloaded = 0;
        std::size_t position = 0;
        std::size_t total = 0;
    };
    [[nodiscard]] Step step();
    // Zapytania w toku wracają od razu z błędem, zamiast trzymać wątek do limitu czasu.
    void stop();

private:
    std::atomic<bool> stopped_{false};
    std::unique_ptr<net::PublicHttpsClient> api_;
    std::unique_ptr<net::PublicHttpsClient> files_;
    bool begun_ = false;
    std::optional<cli::app::ArtSync> art_;  // na końcu: niszczone pierwsze
};

class SeriesRun {
public:
    // `forget`: przed pierwszym krokiem kasuje dawne odpowiedzi. Robi to krok, a nie wątek okna: poprzedni
    // przebieg kończy się w tej samej kolejce, więc niczego już nie dopisze.
    SeriesRun(cli::app::Session& session, db::Database& db, bool forget);
    SeriesRun(const SeriesRun&) = delete;
    SeriesRun& operator=(const SeriesRun&) = delete;
    SeriesRun(SeriesRun&&) = delete;
    SeriesRun& operator=(SeriesRun&&) = delete;
    ~SeriesRun();

    struct Step {
        std::vector<std::string> errors;
        bool groups = false;   // zmienił się zapis serii
        bool waiting = false;  // serwer jeszcze rozpoznaje gry ze Steama
        bool nothing = false;
        bool over = false;
        std::size_t position = 0;
        std::size_t total = 0;
    };
    [[nodiscard]] Step step();
    void stop();

private:
    void advance(Step& s);

    std::atomic<bool> stopped_{false};
    std::unique_ptr<net::PublicHttpsClient> http_;
    std::function<cli::app::SeriesResult(std::vector<cli::app::SeriesGame>)> ask_;
    bool begun_ = false;
    db::Database* db_;
    bool forget_;
    std::optional<cli::app::SeriesSync> series_;
    std::future<cli::app::SeriesResult> result_;
};

}  // namespace es::ui
