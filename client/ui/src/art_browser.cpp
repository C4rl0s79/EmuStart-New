#include "es/ui/art_browser.hpp"

#include "es/cli/app/libretro_art.hpp"
#include "es/cli/app/media_sync.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QThread>

#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <set>
#include <span>
#include <string_view>
#include <utility>

namespace es::ui {

namespace {

namespace app = cli::app;
namespace fs = std::filesystem;

constexpr int kThumbSide = 600;
constexpr int kFullSide = 3840;
constexpr int kAnimatedSide = 1280;
constexpr int kAnimatedTile = 720;  // 600 klatek: 12 s zamiast 20 s i lżejsze odtwarzanie wielu naraz

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

// Pliki właśnie pobierane: kafelek i podgląd tej samej animacji nie robią tego dwa razy.
class Busy {
public:
    explicit Busy(fs::path file) : file_(std::move(file)) {
        std::unique_lock lock(mutex());
        changed().wait(lock, [&] { return !files().contains(file_); });
        files().insert(file_);
    }
    ~Busy() {
        {
            const std::scoped_lock lock(mutex());
            files().erase(file_);
        }
        changed().notify_all();
    }
    Busy(const Busy&) = delete;
    Busy& operator=(const Busy&) = delete;
    Busy(Busy&&) = delete;
    Busy& operator=(Busy&&) = delete;

private:
    static std::mutex& mutex() {
        static std::mutex m;
        return m;
    }
    static std::condition_variable& changed() {
        static std::condition_variable c;
        return c;
    }
    static std::set<fs::path>& files() {
        static std::set<fs::path> f;
        return f;
    }
    fs::path file_;
};

// Podgląd z jednej sesji nie może zająć dysku: ponad limit zaczyna się od pustego katalogu.
void trim(const fs::path& dir) {
    constexpr std::uintmax_t kMax = std::uintmax_t{512} << 20U;
    std::error_code ec;
    std::uintmax_t total = 0;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        std::error_code size_error;
        const auto size = e.file_size(size_error);
        total += size_error ? 0 : size;
    }
    if (total > kMax) {
        fs::remove_all(dir, ec);
    }
}

}  // namespace

fs::path art_file(const ArtBrowser::Backend& b, api::ArtProvider provider, const std::string& ref,
                  bool animated, int side) {
    const auto url = app::art_url(provider, ref);
    return url ? b.dir / (crypto::to_hex(
                              crypto::sha256(*url + (animated ? "|a|" : "|s|") + std::to_string(side))) +
                          ".webp")
               : fs::path{};
}

fs::path fetch_art(const ArtBrowser::Backend& b, api::ArtProvider provider, const std::string& ref,
                   bool animated, int side, const std::function<bool()>& stale) {
    const auto failed = [&](const std::string& why) {
        if (b.log) {
            b.log("podgląd " + ref + ": " + why);
        }
        return fs::path{};
    };
    const auto url = app::art_url(provider, ref);
    if (!url) {
        return {};
    }
    fs::path file = art_file(b, provider, ref, animated, side);
    const Busy busy(file);
    std::error_code ec;
    if (fs::exists(file, ec)) {
        return file;
    }
    if (stale()) {
        return {};
    }
    net::PublicRequest request;
    request.url = *url;
    const auto res = b.download(request);
    if (!res) {
        return failed(res.error().message);
    }
    if (res->result_int() != 200) {
        return failed("odpowiedź " + std::to_string(res->result_int()));
    }
    if (stale()) {
        return {};  // dekodowanie animacji trwa sekundy
    }
    imgdec::DecodeRequest d;
    d.orig_max = side;
    d.animated = animated;
    if (animated) {
        d.timeout = imgdec::kAnimatedTimeout;
        d.memory_limit = std::size_t{1} << 30U;
    }
    const std::string& body = res->body();
    const auto img =
        b.decode(std::span(reinterpret_cast<const std::uint8_t*>(body.data()), body.size()), d);  // NOLINT
    if (!img || img->variants.empty()) {
        return failed(img ? "brak wyniku es-imgdec" : "es-imgdec: " + img.error().message);
    }
    const auto& bytes = img->variants.front().bytes;
    fs::create_directories(b.dir, ec);
    const std::string_view out(reinterpret_cast<const char*>(bytes.data()), bytes.size());  // NOLINT
    return app::write_atomic(file, out) ? file : failed("zapis pliku nie powiódł się");
}

namespace {

QString title_id(api::ArtProvider provider, const std::string& id) {
    return qs(std::string(api::to_string(provider)) + ":" + id);
}

std::string label(const std::string& title, std::optional<int> year) {
    return title + (year ? " (" + std::to_string(*year) + ")" : "");
}

QUrl url_of(const fs::path& file) {
    return file.empty() ? QUrl() : QUrl::fromLocalFile(QString::fromStdWString(file.wstring()));
}

}  // namespace

ArtBrowser::ArtBrowser(QObject* parent) : QAbstractListModel(parent) {
    asks_.setMaxThreadCount(6);
    pool_.setMaxThreadCount(3);
    heavy_.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 4, 1, 3));
    full_.setMaxThreadCount(1);
}

ArtBrowser::~ArtBrowser() {
    ++*list_;
    ++*names_;
    ++*shown_;
}

ArtBrowser::Backend ArtBrowser::program(const fs::path& root, const fs::path& account) {
    const auto client = [](std::vector<std::string> hosts, std::chrono::seconds total, std::size_t max) {
        net::PublicHttpsOptions o;
        o.allowed_hosts = std::move(hosts);
        o.timeout = std::chrono::seconds(20);
        o.total_timeout = total;
        o.max_response_bytes = max;
        o.max_redirects = 0;  // klucz nie idzie za przekierowaniem
        o.keep_alive = true;
        o.max_connections = 6;  // podgląd nie czeka za miniaturami
        return std::make_shared<net::PublicHttpsClient>(std::move(o));
    };
    Backend b;
    b.dir = root / "data" / "images" / "podglad";
    b.log = [file = root / "data" / "logs" / "grafiki.log"](const std::string& line) {
        static std::mutex mutex;
        const std::scoped_lock lock(mutex);
        std::ofstream(file, std::ios::app)
            << QDateTime::currentDateTime().toString(Qt::ISODate).toStdString() << ' ' << line << '\n';
    };
    const auto keys = storage::SecretStore::open(account / "keys.bin");
    const app::ArtSend api = [http = client(app::art_key_hosts(), std::chrono::seconds(30),
                                            std::size_t{16} << 20U)](const net::PublicRequest& q) {
        return http->send(q);
    };
    b.providers = app::art_providers(keys ? &*keys : nullptr, api, root / "data" / "libretro");
    b.download = app::art_files(
        keys ? &*keys : nullptr, api,
        [http = client(app::art_file_hosts(), std::chrono::seconds(180), std::size_t{96} << 20U)](
            const net::PublicRequest& q) { return http->send(q); });
    const fs::path exe = fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-imgdec.exe";
    b.decode = [exe](std::span<const std::uint8_t> bytes, const imgdec::DecodeRequest& request) {
        return imgdec::ImageDecoder(exe).decode(bytes, request);
    };
    return b;
}

// `work` na wątku puli, `done` na wątku okna; oba pominięte, gdy w międzyczasie zaczęto coś nowego.
template <class Work, class Done>
void ArtBrowser::run(QThreadPool& pool, const std::shared_ptr<std::atomic<int>>& current, Work work,
                     Done done) {
    const int mine = *current;
    pool.start([this, current, mine, work = std::move(work), done = std::move(done)] {
        if (*current != mine) {
            return;
        }
        auto result = work();
        QMetaObject::invokeMethod(
            this,
            [current, mine, done, result = std::move(result)] {
                if (*current == mine) {
                    done(result);
                }
            },
            Qt::QueuedConnection);
    });
}

int ArtBrowser::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : count();
}

QVariant ArtBrowser::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= count()) {
        return {};
    }
    const Item& i = items_[static_cast<std::size_t>(index.row())];
    switch (role) {
        case FileRole:
            return i.thumb;
        case FailedRole:
            return i.failed;
        case InfoRole:
            return infoAt(index.row());
        default:
            return {};
    }
}

QHash<int, QByteArray> ArtBrowser::roleNames() const {
    return {{FileRole, "file"}, {FailedRole, "failed"}, {InfoRole, "info"}};
}

QString ArtBrowser::kind() const {
    return qs(std::string(api::to_string(kind_)));
}

QString ArtBrowser::refAt(int row) const {
    return row >= 0 && row < count() ? qs(items_[static_cast<std::size_t>(row)].art.ref) : QString();
}

QString ArtBrowser::infoAt(int row) const {
    if (row < 0 || row >= count()) {
        return {};
    }
    const auto& [provider, a, thumb, asked, was_failed] = items_[static_cast<std::size_t>(row)];
    QString out = a.w > 0 && a.h > 0 ? QStringLiteral("%1 × %2").arg(a.w).arg(a.h) : QString();
    if (!a.author.empty()) {
        out += (out.isEmpty() ? QString() : QStringLiteral("  ·  ")) + qs(a.author);
    }
    if (feeds_.size() > 1) {  // nazwa serwisu z przodu: długi autor ucina się na końcu
        out = qs(std::string(app::art_label(provider))) +
              (out.isEmpty() ? QString() : QStringLiteral("  ·  ")) + out;
    }
    return out;
}

void ArtBrowser::restart() {
    ++*list_;
    ++*names_;
    ++*shown_;
    asks_.clear();
    pool_.clear();
    heavy_.clear();
    full_.clear();
    beginResetModel();
    items_.clear();
    endResetModel();
    feeds_.clear();
    searching_ = false;
    pending_ = 0;
    message_.clear();
    preview_.clear();
    preview_failed_ = false;
    emit countChanged();
    emit previewChanged();
}

void ArtBrowser::failed(api::ArtProvider provider, const app::ArtFail& f) {
    using Why = app::ArtFail::Why;
    const QString who = QString::fromUtf8(app::art_label(provider).data(),
                                          static_cast<qsizetype>(app::art_label(provider).size()));
    message_ =
        f.why == Why::rejected
            ? QStringLiteral("%1 nie przyjmuje klucza. Wpisz nowy w Ustawieniach → Źródła grafik.").arg(who)
        : f.why == Why::limited
            ? QStringLiteral("%1 prosi o przerwę. Spróbuj za %2 s.").arg(who).arg(f.retry_after.count())
            : QStringLiteral("%1 nie odpowiada. Spróbuj ponownie później.").arg(who);
}

void ArtBrowser::open(const QString& gameId, const QString& title, int year) {
    restart();
    kept_.clear();
    picks_.clear();
    titles_.clear();
    games_.clear();
    game_id_ = gameId;
    game_ = app::art_game(gameId.toStdString(), title.toStdString(),
                          year > 0 ? std::optional(year) : std::nullopt);
    backend_ = nullptr;
    if (make_) {
        auto made = std::make_shared<Backend>(make_());
        if (app::libretro_repo(game_.system)
                .empty()) {  // zostaje podpowiedź o kluczu zamiast pustego serwisu
            std::erase_if(made->providers,
                          [](const auto& p) { return p.provider == api::ArtProvider::libretro; });
        }
        backend_ = std::move(made);
    }
    emit sourcesChanged();
    if (!backend_ || backend_->providers.empty()) {
        message_ =
            QStringLiteral("Brak klucza do serwisu z grafikami. Dodaj go w Ustawieniach → Źródła grafik.");
        emit changed();
        return;
    }
    if (only_ && !std::ranges::contains(backend_->providers, *only_, &app::ArtProviderClient::provider)) {
        only_.reset();  // ostatnio wybrany serwis zostaje, o ile dalej ma klucz
    }
    const std::string id = gameId.toStdString();
    for (const auto& [key, match] : matches_) {
        if (key.first == id) {
            picks_[key.second] = match;
            // Pozostałe serwisy szukają tytułu wskazanego przez gracza, nie tego z biblioteki.
            game_.title = match.title.substr(0, match.title.rfind(" ("));
            game_.year.reset();
            game_.steam_app.clear();
        }
    }
    trim(backend_->dir);
    load();
}

std::vector<const app::ArtProviderClient*> ArtBrowser::active(bool any) const {
    std::vector<const app::ArtProviderClient*> out;
    if (backend_) {
        for (const app::ArtProviderClient& p : backend_->providers) {
            if ((!only_ || *only_ == p.provider) && (any || p.offers(kind_, animated_))) {
                out.push_back(&p);
            }
        }
    }
    return out;
}

const app::ArtProviderClient& ArtBrowser::client(api::ArtProvider provider) const {
    return *std::ranges::find(backend_->providers, provider, &app::ArtProviderClient::provider);
}

ArtBrowser::Feed& ArtBrowser::feed(api::ArtProvider provider) {
    return *std::ranges::find(feeds_, provider, &Feed::provider);
}

void ArtBrowser::start(api::ArtProvider provider) {
    if (const auto it = picks_.find(provider); it != picks_.end()) {
        if (!it->second.id.empty()) {
            fetchPage(provider, 0);
        }
        return;
    }
    feed(provider).busy = true;
    run(
        asks_, list_,
        [b = backend_, p = &client(provider), game = game_] { return app::identify_game(*p, game); },
        [this, provider](const std::expected<std::optional<std::string>, app::ArtFail>& id) {
            feed(provider).busy = false;
            if (!id) {
                failed(provider, id.error());
            } else {
                picks_[provider] = {id->value_or(""), {}};
                if (*id) {
                    fetchPage(provider, 0);
                }
            }
            settle();
        });
}

void ArtBrowser::settle() {
    if (feeds_.empty()) {
        message_ = QStringLiteral("Ten serwis nie ma grafik tego rodzaju.");
    } else if (!busy() && items_.empty() &&
               (message_.isEmpty() || std::ranges::any_of(feeds_, [&](const Feed& f) {
                    return picks_.contains(f.provider);  // jeden odmówił, inny odpowiedział
                }))) {
        const bool known = std::ranges::any_of(feeds_, [&](const Feed& f) {
            const auto it = picks_.find(f.provider);
            return it != picks_.end() && !it->second.id.empty();
        });
        if (!known) {
            find(qs(game_.title), true, true);  // niepewne: najbliższy tytuł i lista do poprawienia
            return;
        }
        if (!message_.isEmpty()) {
            emit changed();
            return;
        }
        message_ = animated_ ? QStringLiteral("Nie ma animowanych grafik tego rodzaju dla tej gry.")
                             : QStringLiteral("Nie ma grafik tego rodzaju dla tej gry.");
    }
    emit changed();
}

QVariantList ArtBrowser::sources() const {
    QVariantList out;
    if (backend_) {
        if (backend_->providers.size() > 1) {
            out.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("all")},
                                   {QStringLiteral("label"), QStringLiteral("Wszystkie")}});
        }
        for (const app::ArtProviderClient& p : backend_->providers) {
            out.append(QVariantMap{{QStringLiteral("id"), qs(std::string(api::to_string(p.provider)))},
                                   {QStringLiteral("label"), qs(std::string(app::art_label(p.provider)))}});
        }
    }
    return out;
}

QString ArtBrowser::source() const {
    return only_ ? qs(std::string(api::to_string(*only_))) : QStringLiteral("all");
}

QString ArtBrowser::picked() const {
    for (const Feed& f : feeds_) {
        if (const auto it = picks_.find(f.provider); it != picks_.end() && !it->second.id.empty()) {
            return title_id(f.provider, it->second.id);
        }
    }
    return {};
}

QString ArtBrowser::pickedTitle() const {
    for (const Feed& f : feeds_) {
        if (const auto it = picks_.find(f.provider); it != picks_.end() && !it->second.title.empty()) {
            return qs(it->second.title);
        }
    }
    return {};
}

std::optional<api::ArtProvider> ArtBrowser::providerOf(const QString& ref) const {
    const std::string wanted = ref.toStdString();
    const auto it = std::ranges::find_if(items_, [&](const Item& i) { return i.art.ref == wanted; });
    return it == items_.end() ? std::nullopt : std::optional(it->provider);
}

void ArtBrowser::useSource(const QString& id) {
    const auto p = api::parse<api::ArtProvider>(id.toStdString());
    if (p == only_ || !backend_ ||
        (p && !std::ranges::contains(backend_->providers, *p, &app::ArtProviderClient::provider))) {
        return;
    }
    keep();
    only_ = p;
    titles_.clear();
    games_.clear();
    restart();
    load();
}

void ArtBrowser::close() {
    restart();
    kept_.clear();
    picks_.clear();
    titles_.clear();
    game_id_.clear();
    games_.clear();
    emit changed();
}

void ArtBrowser::show(const QString& kind, bool animated) {
    animated = animated && kind != QStringLiteral("logo");  // logo jest zawsze nieruchome
    const auto k = api::parse<api::MediaKind>(kind.toStdString());
    if (!k || (*k == kind_ && animated == animated_)) {
        return;
    }
    keep();
    kind_ = *k;
    animated_ = animated;
    restart();
    if (active(true).empty()) {
        emit changed();
        return;
    }
    load();
}

// Lista z miniaturami zostaje do wyjścia z wyboru grafik: powrót do rodzaju albo serwisu nie pyta od nowa.
void ArtBrowser::keep() {
    if (items_.empty()) {
        return;
    }
    for (Item& i : items_) {
        i.asked = i.failed || !i.thumb.isEmpty();  // przerwane pobieranie zacznie się znowu
    }
    for (Feed& f : feeds_) {
        f.busy = false;
    }
    kept_[{only_, kind_, animated_}] = {items_, feeds_};
}

void ArtBrowser::load() {
    if (const auto it = kept_.find({only_, kind_, animated_}); it != kept_.end()) {
        beginResetModel();
        items_ = it->second.items;
        endResetModel();
        feeds_ = it->second.feeds;
        emit countChanged();
    } else {
        for (const app::ArtProviderClient* p : active()) {
            feeds_.push_back({.provider = p->provider});
        }
    }
    for (std::size_t i = 0; i < feeds_.size(); ++i) {
        if (feeds_[i].page < 0) {  // nowa lista albo serwis, który poprzednio nie zdążył
            start(feeds_[i].provider);
        }
    }
    settle();
}

// `automatic`: dalszy ciąg nieudanego rozpoznania, więc bez serwisów, które właśnie odmówiły.
void ArtBrowser::find(const QString& title, bool show, bool automatic) {
    auto asked = active();
    const QString refused = automatic ? message_ : QString();
    if (automatic) {
        std::erase_if(asked, [&](const auto* p) { return !picks_.contains(p->provider); });
    }
    if (asked.empty() || title.trimmed().isEmpty()) {
        return;
    }
    if (asked.size() > 1) {  // miesięczna pula zapytań: nie na każde wpisane słowo
        std::erase_if(asked, [](const auto* p) { return p->provider == api::ArtProvider::thegamesdb; });
    }
    if (show) {
        kept_.clear();  // listy poprzedniej gry
        restart();
        searching_ = true;
    }
    ++*names_;
    titles_.clear();
    games_.clear();
    message_ = refused;
    pending_ = static_cast<int>(asked.size());
    emit changed();
    app::ArtGame game = game_;
    game.title = title.trimmed().toStdString();
    for (const app::ArtProviderClient* p : asked) {
        run(
            asks_, names_,
            [b = backend_, p, game]() -> std::expected<std::vector<app::ArtCandidate>, app::ArtFail> {
                for (const std::string& phrase : app::search_phrases(game.title)) {
                    auto found = p->search(app::ArtGame{phrase, {}, {}, game.system});
                    if (!found || !found->empty()) {
                        if (found) {
                            app::rank_games(game, *found);
                        }
                        return found;
                    }
                }
                return std::vector<app::ArtCandidate>{};
            },
            [this, show, game, provider = p->provider](
                const std::expected<std::vector<app::ArtCandidate>, app::ArtFail>& found) {
                --pending_;
                if (found) {
                    addTitles(provider, *found);
                } else {
                    failed(provider, found.error());
                }
                if (pending_ == 0) {
                    if (titles_.empty() && message_.isEmpty()) {
                        message_ = QStringLiteral(
                            "Serwisy nie znają takiego tytułu. Wpisz inny, na przykład krótszy.");
                    }
                    searching_ = false;
                    if (show && !titles_.empty()) {
                        showNearest(game);
                        return;
                    }
                }
                emit changed();
            });
    }
}

// Późniejsze serwisy tylko dokładają na końcu: pozycja pod kursorem nie zmienia się w trakcie wybierania.
void ArtBrowser::addTitles(api::ArtProvider provider, const std::vector<app::ArtCandidate>& found) {
    const std::size_t limit = only_ || backend_->providers.size() == 1 ? 24 : 10;  // Libretro podaje tysiące
    for (std::size_t i = 0; i < std::min(found.size(), limit); ++i) {
        const app::ArtCandidate& c = found[i];
        const std::string key = app::title_key(c.title);
        const auto same = std::ranges::find_if(titles_, [&](const Title& t) {
            return !t.ids.contains(provider) && app::title_key(t.name) == key &&
                   (!t.year || !c.year || *t.year == *c.year);
        });
        if (same == titles_.end()) {
            titles_.push_back({c.title, c.year, {{provider, c.id}}});
            continue;
        }
        same->ids.emplace(provider, c.id);
        if (!same->year) {
            same->year = c.year;
        }
    }
    games_.clear();
    for (const Title& t : titles_) {
        games_.append(
            QVariantMap{{QStringLiteral("id"), title_id(t.ids.begin()->first, t.ids.begin()->second)},
                        {QStringLiteral("title"), qs(label(t.name, t.year))}});
    }
}

void ArtBrowser::showNearest(const app::ArtGame& game) {
    std::vector<app::ArtCandidate> all;
    for (std::size_t i = 0; i < titles_.size(); ++i) {
        all.push_back({std::to_string(i), titles_[i].name, titles_[i].year});
    }
    app::rank_games(game, all);
    const Title& best = titles_[std::stoul(all.front().id)];
    for (const app::ArtProviderClient* p : active()) {
        const auto it = best.ids.find(p->provider);
        picks_[p->provider] = {it == best.ids.end() ? std::string() : it->second,
                               label(best.name, best.year)};
    }
    load();
}

void ArtBrowser::choose(const QString& id) {
    const auto it = std::ranges::find_if(
        titles_, [&](const Title& t) { return title_id(t.ids.begin()->first, t.ids.begin()->second) == id; });
    if (it == titles_.end()) {
        return;
    }
    const std::string target = game_id_.toStdString();
    app::ArtSync::Matches changes;
    restart();
    kept_.clear();
    for (const app::ArtProviderClient* p : active(true)) {
        const auto own = it->ids.find(p->provider);
        if (own != it->ids.end()) {
            picks_[p->provider] = {own->second, label(it->name, it->year)};
        } else {
            picks_.erase(p->provider);  // ten serwis poszuka wskazanego tytułu sam
            if (matches_.erase({target, p->provider}) > 0) {
                changes[{target, p->provider}] = {};
            }
        }
    }
    game_.title = it->name;
    game_.year = it->year;
    game_.steam_app.clear();
    game_.reissue_year = false;
    for (const auto& [provider, own] : it->ids) {
        auto& known = matches_[{target, provider}];
        if (known != picks_[provider]) {
            known = picks_[provider];
            changes[{target, provider}] = known;
        }
    }
    load();
    if (!changes.empty()) {
        emit matched(changes);
    }
}

void ArtBrowser::remember(api::ArtProvider provider) {
    const auto it = picks_.find(provider);
    if (it == picks_.end() || it->second.id.empty() || it->second.title.empty()) {
        return;  // serwis sam rozpoznał grę
    }
    const std::pair key{game_id_.toStdString(), provider};
    if (matches_[key] != it->second) {
        matches_[key] = it->second;
        emit matched({{key, it->second}});
    }
}

void ArtBrowser::loadMore() {
    bool asked = false;
    for (std::size_t i = 0; i < feeds_.size(); ++i) {
        if (feeds_[i].more && !feeds_[i].busy) {
            fetchPage(feeds_[i].provider, feeds_[i].page + 1);
            asked = true;
        }
    }
    if (asked) {
        emit changed();
    }
}

void ArtBrowser::fetchPage(api::ArtProvider provider, int page) {
    feed(provider).busy = true;
    const app::ArtAsk ask{kind_, animated_, page};
    run(
        asks_, list_,
        [b = backend_, p = &client(provider), id = picks_[provider].id, ask] { return p->art(id, ask); },
        [this, provider, page](const std::expected<app::ArtPage, app::ArtFail>& got) {
            Feed& f = feed(provider);
            f.busy = false;
            if (!got) {
                failed(provider, got.error());
                settle();
                return;
            }
            std::vector<Item> fresh;
            for (const app::ArtItem& a : got->items) {
                const auto same = [&](const Item& i) { return i.provider == provider && i.art.ref == a.ref; };
                if (app::art_url(provider, a.ref) && std::ranges::none_of(items_, same)) {
                    fresh.push_back(
                        {provider, a, {}, false, false});  // strony mogą się przesunąć: bez powtórek
                }
            }
            if (!fresh.empty()) {
                beginInsertRows({}, count(), count() + static_cast<int>(fresh.size()) - 1);
                std::ranges::move(fresh, std::back_inserter(items_));
                endInsertRows();
                emit countChanged();
            }
            f.page = page;
            f.more = got->more;
            settle();
        });
}

void ArtBrowser::loadThumb(int row) {
    if (row < 0 || row >= count() || items_[static_cast<std::size_t>(row)].asked) {
        return;
    }
    Item& item = items_[static_cast<std::size_t>(row)];
    item.asked = true;
    // Animacja zawsze w całości: jej miniatura bywa nieruchomym obrazkiem.
    const bool moving = animated_;
    const bool whole = moving || item.art.thumb.empty();
    run(
        moving ? heavy_ : pool_, list_,
        [b = backend_, p = item.provider, ref = whole ? item.art.ref : item.art.thumb, moving,
         current = list_, mine = list_->load()] {
            return fetch_art(*b, p, ref, moving, moving ? kAnimatedTile : kThumbSide,
                             [&] { return *current != mine; });
        },
        [this, row](const fs::path& file) {
            Item& i = items_[static_cast<std::size_t>(row)];  // lista tylko rośnie, dopóki nie ma `restart`
            i.thumb = url_of(file);
            i.failed = file.empty();
            emit dataChanged(index(row), index(row));
        });
}

void ArtBrowser::openPreview(int row) {
    ++*shown_;
    full_.clear();
    preview_.clear();
    preview_failed_ = false;
    emit previewChanged();
    if (row < 0 || row >= count()) {
        return;
    }
    if (animated_) {  // animacja z kafelka od razu, pełna po przygotowaniu
        preview_ = items_[static_cast<std::size_t>(row)].thumb;
        emit previewChanged();
    }
    run(
        full_, shown_,
        [b = backend_, p = items_[static_cast<std::size_t>(row)].provider,
         ref = items_[static_cast<std::size_t>(row)].art.ref, moving = animated_, current = shown_,
         mine = shown_->load()] {
            return fetch_art(*b, p, ref, moving, moving ? kAnimatedSide : kFullSide,
                             [&] { return *current != mine; });
        },
        [this](const fs::path& file) {
            if (!file.empty()) {
                preview_ = url_of(file);
            }
            preview_failed_ = preview_.isEmpty();
            emit previewChanged();
        });
}

}  // namespace es::ui
