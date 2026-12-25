#include "es/ui/art_motion.hpp"

#include "es/cli/app/media_sync.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <mutex>
#include <utility>

namespace es::ui {

namespace {

namespace app = cli::app;
namespace fs = std::filesystem;

constexpr int kSide = 720;       // okładka i logo
constexpr int kHeroSide = 1280;  // tło: 600 klatek w większym rozmiarze to minuty przygotowania
constexpr qint64 kForget = 10'000;
constexpr std::chrono::milliseconds kFailed = std::chrono::hours(1);
constexpr auto kSearchAgain = std::chrono::hours(24 * 30);

QString key_of(const QString& kind, const QString& game) {
    return kind + QLatin1Char('|') + game;
}

// Ponad limit: najpierw najdawniej oglądane, wybrane przez gracza na końcu. Otwarty plik zostaje.
void trim(const fs::path& dir, const std::set<fs::path>& own, const fs::path& fresh, std::uintmax_t limit) {
    struct File {
        bool own;
        fs::file_time_type used;
        fs::path path;
        std::uintmax_t size;
    };
    std::vector<File> files;
    std::uintmax_t total = 0;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& e = *it;
        std::error_code bad;
        if (e.path().extension() != ".webp" || e.path() == fresh) {
            continue;
        }
        const auto size = e.file_size(bad);
        std::error_code no_time;
        const auto used = e.last_write_time(no_time);
        if (!bad && !no_time) {
            files.push_back({own.contains(e.path()), used, e.path(), size});
            total += size;
        }
    }
    if (const auto size = fs::file_size(fresh, ec); !ec) {
        total += size;
    }
    std::ranges::sort(files, {}, [](const File& f) { return std::pair(f.own, f.used); });
    for (const File& f : files) {
        if (total <= limit) {
            break;
        }
        if (fs::remove(f.path, ec)) {
            total -= f.size;
        }
    }
}

}  // namespace

ArtMotion::ArtMotion(QObject* parent) : QObject(parent) {
    pool_.setMaxThreadCount(2);
    clock_.start();
}

ArtMotion::~ArtMotion() {
    ++*generation_;
    pool_.clear();
}

void ArtMotion::bump() {
    ++revision_;
    emit changed();
}

void ArtMotion::setBackend(std::function<ArtBrowser::Backend()> make) {
    make_ = std::move(make);
    backend_ = nullptr;
    pauses_ = std::make_shared<Pauses>();  // nowy klucz: bez starych przerw
    ++*generation_;
    failed_.clear();
    bump();
}

void ArtMotion::setChoices(std::vector<app::ArtSync::Own> own) {
    if (own == own_) {
        return;  // lista gier publikuje się często, wybory rzadko
    }
    own_ = std::move(own);
    chosen_.clear();
    still_.clear();
    for (const auto& o : own_) {
        const QString key = key_of(QString::fromStdString(std::string(api::to_string(o.kind))),
                                   QString::fromStdString(o.target));
        if (o.animated) {
            chosen_.insert(key, {o.provider, o.ref});
        } else {
            still_.insert(key);
        }
    }
    ++*generation_;
    ready_.clear();
    failed_.clear();
    queue_.clear();
    bump();
}

void ArtMotion::setOn(bool on) {
    if (on != on_) {
        on_ = on;
        ++*generation_;
        queue_.clear();
        bump();
    }
}

void ArtMotion::setActive(bool active, bool deck) {
    if (active != active_ || deck != deck_) {
        active_ = active;
        deck_ = deck;
        ++*generation_;
        queue_.clear();  // po powrocie widok zgłosi widoczne od nowa
        bump();
    }
}

void ArtMotion::retry() {
    failed_.clear();
}

bool ArtMotion::may(const QString& gameId, const QString& kind) const {
    if (!on_ || !make_ || gameId.isEmpty()) {
        return false;
    }
    const QString key = key_of(kind, gameId);
    return chosen_.contains(key) || (kind == QStringLiteral("hero") && !still_.contains(key));
}

QUrl ArtMotion::file(const QString& gameId, const QString& kind) const {
    return may(gameId, kind) ? ready_.value(key_of(kind, gameId)) : QUrl();
}

void ArtMotion::setMatch(const QString& gameId, api::ArtProvider provider, const app::ArtSync::Match& match) {
    if (match.id.empty()) {
        matches_.erase({gameId.toStdString(), provider});
    } else {
        matches_[{gameId.toStdString(), provider}] = match;
    }
    const QString key = key_of(QStringLiteral("hero"), gameId);
    if (!chosen_.contains(key)) {
        ready_.remove(key);
        failed_.remove(key);
        bump();
    }
}

void ArtMotion::want(const QString& gameId, const QString& title, int year, const QString& kind) {
    const QString key = key_of(kind, gameId);
    const qint64 now = clock_.elapsed();
    if ((!active_ && !deck_) || !may(gameId, kind) || ready_.contains(key) || busy_.contains(key) ||
        failed_.value(key) > now) {
        return;
    }
    std::erase_if(queue_, [&](const Item& i) { return i.key == key; });
    Item item;
    item.key = key;
    item.game = app::art_game(gameId.toStdString(), title.toStdString(),
                              year > 0 ? std::optional(year) : std::nullopt);
    if (const auto it = chosen_.constFind(key); it != chosen_.cend()) {
        item.choice = *it;
    }
    for (auto it = matches_.lower_bound({gameId.toStdString(), {}});
         it != matches_.end() && it->first.first == gameId.toStdString(); ++it) {
        item.known.emplace(it->first.second, it->second.id);
    }
    item.side = kind == QStringLiteral("hero") ? kHeroSide : kSide;
    item.seen = now;
    queue_.push_back(std::move(item));
    pump();
    emit changed();
}

void ArtMotion::pump() {
    const qint64 now = clock_.elapsed();
    std::erase_if(queue_, [&](const Item& i) { return now - i.seen > kForget; });
    while (running_ < pool_.maxThreadCount() && !queue_.empty()) {
        if (!backend_) {
            backend_ = std::make_shared<const ArtBrowser::Backend>(make_());
        }
        Item item = std::move(queue_.back());
        queue_.pop_back();
        std::set<fs::path> own;
        for (const auto& o : own_) {
            if (o.animated) {
                own.insert(art_file(*backend_, o.provider, o.ref, true,
                                    o.kind == api::MediaKind::hero ? kHeroSide : kSide));
            }
        }
        ++running_;
        busy_.insert(item.key);
        pool_.start([this, b = backend_, item = std::move(item), own = std::move(own), limit = limit_,
                     current = generation_, mine = generation_->load(), pauses = pauses_] {
            Result r = prepare(*b, item, own, limit, *pauses, [&] { return *current != mine; });
            QMetaObject::invokeMethod(
                this,
                [this, r = std::move(r), key = item.key, mine] {
                    --running_;
                    busy_.erase(key);
                    if (mine == *generation_) {
                        if (!r.file.empty()) {
                            ready_.insert(key,
                                          QUrl::fromLocalFile(QString::fromStdWString(r.file.wstring())));
                        } else {
                            failed_.insert(key, clock_.elapsed() + r.again.count());
                        }
                        // Sprzątanie limitu mogło usunąć plik, którego nikt już nie ogląda.
                        ready_.removeIf([](const auto& e) {
                            std::error_code ec;
                            return !fs::exists(e.value().toLocalFile().toStdWString(), ec);
                        });
                    }
                    pump();
                    bump();
                },
                Qt::QueuedConnection);
        });
    }
}

// Na wątku puli.
ArtMotion::Result ArtMotion::prepare(const ArtBrowser::Backend& b, const Item& item,
                                     const std::set<fs::path>& own, std::uintmax_t limit, Pauses& pauses,
                                     const std::function<bool()>& stale) {
    using Clock = std::chrono::steady_clock;
    std::chrono::milliseconds again = kFailed;
    std::optional<Choice> choice = item.choice;
    std::error_code ec;
    if (!choice) {
        constexpr std::array kOrder{api::ArtProvider::steamgriddb, api::ArtProvider::iidb};
        std::string asked = "tło|" + item.key.toStdString() + "|" + item.game.title;
        std::vector<const app::ArtProviderClient*> providers;
        for (const auto kind : kOrder) {
            const auto it = std::ranges::find(b.providers, kind, &app::ArtProviderClient::provider);
            if (it != b.providers.end()) {
                providers.push_back(&*it);
                asked += "|" + std::string(api::to_string(kind));
                if (const auto known = item.known.find(kind); known != item.known.end()) {
                    asked += "=" + known->second;
                }
            }
        }
        // Wynik szukania obok animacji: „serwis ref” albo pusty = nic nie mają.
        const fs::path note = b.dir / (crypto::to_hex(crypto::sha256(asked)) + ".txt");
        std::string saved;
        bool known = false;
        if (std::ifstream in(note, std::ios::binary); in) {
            known = true;
            saved.assign(std::istreambuf_iterator<char>(in), {});
        }
        if (const auto space = saved.find(' '); space != std::string::npos) {
            if (const auto p = api::parse<api::ArtProvider>(saved.substr(0, space))) {
                choice = Choice{*p, saved.substr(space + 1)};
            }
        }
        const auto written = fs::last_write_time(note, ec);
        if (!known || ec || fs::file_time_type::clock::now() - written > kSearchAgain) {
            bool answered = !providers.empty();
            std::optional<Choice> found;
            // Serwis wstrzymany dla wszystkich gier, nie tylko tej, przy której odmówił.
            const auto refused = [&](const app::ArtProviderClient& p, const app::ArtFail& f) {
                answered = false;
                if (f.why == app::ArtFail::Why::unavailable) {
                    return;
                }
                const std::chrono::milliseconds pause =
                    f.why == app::ArtFail::Why::limited ? f.retry_after : kFailed;
                again = std::min(again, pause);
                {
                    const std::scoped_lock lock(pauses.mutex);
                    pauses.until[p.provider] = Clock::now() + pause;
                }
                if (b.log) {
                    b.log("animowane tła: " + std::string(api::to_string(p.provider)) +
                          (f.why == app::ArtFail::Why::limited ? " prosi o przerwę" : " odrzucił klucz"));
                }
            };
            for (const auto* p : providers) {
                if (stale()) {
                    return {{}, again};
                }
                {
                    const std::scoped_lock lock(pauses.mutex);
                    const auto it = pauses.until.find(p->provider);
                    if (it != pauses.until.end() && it->second > Clock::now()) {
                        answered = false;
                        again = std::min(
                            again, std::chrono::ceil<std::chrono::milliseconds>(it->second - Clock::now()));
                        continue;
                    }
                }
                const auto match = item.known.find(p->provider);
                const std::expected<std::optional<std::string>, app::ArtFail> id =
                    match != item.known.end() ? std::optional(match->second)
                                              : app::identify_game(*p, item.game);
                if (!id) {
                    refused(*p, id.error());
                    continue;
                }
                if (!*id) {
                    continue;
                }
                const auto page = p->art(**id, {.kind = api::MediaKind::hero, .animated = true});
                if (!page) {
                    refused(*p, page.error());
                    continue;
                }
                const auto it = std::ranges::find_if(page->items, [&](const app::ArtItem& i) {
                    return app::art_url(p->provider, i.ref).has_value();
                });
                if (it != page->items.end()) {
                    found = Choice{p->provider, it->ref};
                    break;
                }
            }
            if (found || answered) {
                fs::create_directories(b.dir, ec);
                [[maybe_unused]] const bool ok = app::write_atomic(
                    note, found ? std::string(api::to_string(found->provider)) + " " + found->ref : "");
                choice = found;
            }  // awaria serwisu: zostaje poprzednie znalezisko
        }
        if (!choice) {
            return {{}, again};
        }
    }
    const fs::path file = fetch_art(b, choice->provider, choice->ref, true, item.side, stale);
    if (!file.empty()) {
        fs::last_write_time(file, fs::file_time_type::clock::now(), ec);  // ostatnio oglądane
        trim(b.dir, own, file, limit);
    }
    return {file, again};
}

}  // namespace es::ui
