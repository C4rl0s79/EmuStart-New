#pragma once

// Kolejka zadań gier (8-66): pobiera pierwsza niewstrzymana gra. Sama decyzja, co ma pracować; wątki i sieć
// ma `ClientCore`.

#include <QString>
#include <QVariant>

#include <algorithm>
#include <functional>
#include <vector>

namespace es::ui {

// Powiadomienie systemu telefonu: trwające albo czekające zadanie gry; pusty tytuł = nic nie pracuje.
struct DownloadNotice {
    QString title;
    int percent = -1;
    friend bool operator==(const DownloadNotice&, const DownloadNotice&) = default;
};
[[nodiscard]] inline DownloadNotice download_notice(const QVariantList& queue, double done, double total) {
    DownloadNotice out;
    for (const QVariant& v : queue) {
        const QVariantMap job = v.toMap();
        const QString state = job.value(QStringLiteral("state")).toString();
        if (state == QStringLiteral("paused")) {
            continue;
        }
        const bool waiting = state == QStringLiteral("waiting");
        if (!waiting || out.title.isEmpty()) {
            const QString name = job.value(QStringLiteral("gameTitle")).toString();
            out.title = name.isEmpty() ? job.value(QStringLiteral("title")).toString() : name;
            out.percent = !waiting && total > 0 ? static_cast<int>(done * 100.0 / total) : -1;
        }
        if (!waiting) {
            break;
        }
    }
    return out;
}

struct GameJob {
    QString game;
    QString game_title;
    QString title;  // „Instalacja”, „Naprawa”…
    std::function<void()> start;
    bool playing = false;    // uruchomiona gra: nie do wstrzymania z kolejki
    bool paused = false;     // przez gracza
    bool cancelled = false;  // zaczęte wcześniej: rusza jeszcze raz tylko po to, żeby usunąć pobrane pliki
    bool started = false;
    bool running = false;
    int percent = -1;  // ostatni znany postęp wstrzymanego
};

class GameQueue {
public:
    [[nodiscard]] const std::vector<GameJob>& jobs() const { return jobs_; }

    [[nodiscard]] GameJob* find(const QString& game) {
        const auto it = std::ranges::find(jobs_, game, &GameJob::game);
        return it == jobs_.end() ? nullptr : &*it;
    }

    void add(GameJob job) { jobs_.push_back(std::move(job)); }
    void remove(const QString& game) {
        std::erase_if(jobs_, [&](const GameJob& j) { return j.game == game; });
    }

    // Koniec sesji: czekające zadania należały do poprzedniego połączenia.
    void drop_waiting() {
        std::erase_if(jobs_, [](const GameJob& j) { return !j.running; });
    }

    [[nodiscard]] bool playing() const { return std::ranges::contains(jobs_, true, &GameJob::playing); }

    // Co ma teraz pracować; `nullptr` = nic. Uruchamiana gra wyprzedza pobieranie, które po niej wraca
    // (8-68).
    [[nodiscard]] GameJob* next() {
        for (const auto flag : {&GameJob::cancelled, &GameJob::playing}) {
            if (const auto it = std::ranges::find(jobs_, true, flag); it != jobs_.end()) {
                return &*it;
            }
        }
        const auto it = std::ranges::find(jobs_, false, &GameJob::paused);
        return it == jobs_.end() ? nullptr : &*it;
    }

    // Czy trwające zadanie ma ustąpić innemu albo zostało wstrzymane.
    [[nodiscard]] bool must_yield() {
        const auto it = std::ranges::find(jobs_, true, &GameJob::running);
        return it != jobs_.end() && !it->playing && next() != &*it;
    }

    // Akcje gracza: "pause", "resume", "first", "up", "down", "cancel". Trwające anuluje `ClientCore`.
    void change(const QString& game, const QString& action) {
        const auto it = std::ranges::find(jobs_, game, &GameJob::game);
        if (it == jobs_.end() || it->playing || it->cancelled) {
            return;
        }
        if (action == QStringLiteral("pause")) {
            it->paused = true;
        } else if (action == QStringLiteral("resume")) {
            it->paused = false;
        } else if (action == QStringLiteral("first")) {
            it->paused = false;
            std::rotate(jobs_.begin(), it, it + 1);
        } else if (action == QStringLiteral("up") && it != jobs_.begin()) {
            std::iter_swap(it, it - 1);
        } else if (action == QStringLiteral("down") && it + 1 != jobs_.end()) {
            std::iter_swap(it, it + 1);
        } else if (action == QStringLiteral("cancel")) {
            if (it->started) {
                it->cancelled = true;
            } else {
                jobs_.erase(it);
            }
        }
    }

private:
    std::vector<GameJob> jobs_;
};

}  // namespace es::ui
