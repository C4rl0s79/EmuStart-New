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

QUrl url_of(const fs::path& file) {
    return file.empty() ? QUrl() : QUrl::fromLocalFile(QString::fromStdWString(file.wstring()));
}

}  // namespace

ArtBrowser::ArtBrowser(QObject* parent) : QAbstractListModel(parent) {
    pool_.setMaxThreadCount(3);
    heavy_.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 4, 1, 3));
    full_.setMaxThreadCount(1);
}

ArtBrowser::~ArtBrowser() {
    ++*list_;
    ++*names_;
    ++*shown_;
}

ArtBrowser::Backend ArtBrowser::program(const fs::path& root) {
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
    const auto keys = storage::SecretStore::open(root / "data" / "keys.bin");
    b.providers = app::art_providers(
        keys ? &*keys : nullptr,
        [http = client(app::art_key_hosts(), std::chrono::seconds(30), std::size_t{16} << 20U)](
            const net::PublicRequest& q) { return http->send(q); },
        root / "data" / "libretro");
    b.download = [http = client(app::art_file_hosts(), std::chrono::seconds(180), std::size_t{96} << 20U)](
                     const net::PublicRequest& q) { return http->send(q); };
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
    const app::ArtItem& a = items_[static_cast<std::size_t>(row)].art;
    QString out = a.w > 0 && a.h > 0 ? QStringLiteral("%1 × %2").arg(a.w).arg(a.h) : QString();
    if (!a.author.empty()) {
        out += (out.isEmpty() ? QString() : QStringLiteral("  ·  ")) + qs(a.author);
    }
    return out;
}

void ArtBrowser::restart() {
    ++*list_;
    ++*names_;
    ++*shown_;
    pool_.clear();
    heavy_.clear();
    full_.clear();
    beginResetModel();
    items_.clear();
    endResetModel();
    busy_ = more_ = false;
    page_ = 0;
    message_.clear();
    preview_.clear();
    preview_failed_ = false;
    emit countChanged();
    emit previewChanged();
}

void ArtBrowser::failed(const app::ArtFail& f) {
    busy_ = false;
    using Why = app::ArtFail::Why;
    message_ = f.why == Why::rejected
                   ? QStringLiteral("Serwis nie przyjmuje klucza. Wpisz nowy w Ustawieniach → Źródła grafik.")
               : f.why == Why::limited
                   ? QStringLiteral("Serwis prosi o przerwę. Spróbuj za %1 s.").arg(f.retry_after.count())
                   : QStringLiteral("Serwis grafik nie odpowiada. Spróbuj ponownie później.");
    emit changed();
}

void ArtBrowser::open(const QString& gameId, const QString& title, int year) {
    restart();
    kept_.clear();
    picks_.clear();
    game_id_ = gameId;
    games_.clear();
    picked_.clear();
    picked_title_.clear();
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
    if (!backend_ || backend_->providers.empty()) {
        message_ =
            QStringLiteral("Brak klucza do serwisu z grafikami. Dodaj go w Ustawieniach → Źródła grafik.");
        emit changed();
        return;
    }
    if (client() == nullptr) {  // ostatnio wybrany serwis zostaje, o ile dalej ma klucz
        provider_ = backend_->providers.front().provider;
    }
    trim(backend_->dir);
    identify();
}

const app::ArtProviderClient* ArtBrowser::client() const {
    if (!backend_) {
        return nullptr;
    }
    const auto it = std::ranges::find(backend_->providers, provider_, &app::ArtProviderClient::provider);
    return it == backend_->providers.end() ? nullptr : &*it;
}

void ArtBrowser::identify() {
    if (const auto it = matches_.find({game_id_.toStdString(), provider_}); it != matches_.end()) {
        picked_title_ = qs(it->second.title);
        pick(qs(it->second.id));
        return;
    }
    busy_ = true;
    emit changed();
    run(
        pool_, list_, [b = backend_, p = client(), game = game_] { return app::identify_game(*p, game); },
        [this](const std::expected<std::optional<std::string>, app::ArtFail>& id) {
            if (!id) {
                failed(id.error());
            } else if (*id) {
                pick(qs(**id));
            } else {
                search(qs(game_.title), true);  // niepewne: najbliższy tytuł i lista do poprawienia
            }
        });
}

QVariantList ArtBrowser::sources() const {
    QVariantList out;
    if (backend_) {
        for (const app::ArtProviderClient& p : backend_->providers) {
            out.append(QVariantMap{{QStringLiteral("id"), qs(std::string(api::to_string(p.provider)))},
                                   {QStringLiteral("label"), qs(std::string(app::art_label(p.provider)))}});
        }
    }
    return out;
}

QString ArtBrowser::source() const {
    return qs(std::string(api::to_string(provider_)));
}

void ArtBrowser::useSource(const QString& id) {
    const auto p = api::parse<api::ArtProvider>(id.toStdString());
    if (!p || *p == provider_ || !backend_ ||
        !std::ranges::contains(backend_->providers, *p, &app::ArtProviderClient::provider)) {
        return;
    }
    keep();
    provider_ = *p;
    restart();
    games_.clear();
    picked_.clear();
    picked_title_.clear();
    if (const auto it = picks_.find(provider_); it != picks_.end()) {
        picked_ = it->second.first;
        picked_title_ = it->second.second;
        load();
        return;
    }
    identify();
}

void ArtBrowser::close() {
    restart();
    kept_.clear();
    picks_.clear();
    game_id_.clear();
    games_.clear();
    picked_.clear();
    picked_title_.clear();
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
    if (picked_.isEmpty()) {
        emit changed();  // trwa rozpoznawanie albo czeka wybór gry; lista przyjdzie po nim
        return;
    }
    restart();
    load();
}

// Lista z miniaturami zostaje do wyjścia z wyboru grafik: powrót do rodzaju albo serwisu nie pyta od nowa.
void ArtBrowser::keep() {
    if (picked_.isEmpty()) {
        return;
    }
    picks_[provider_] = {picked_, picked_title_};
    if (items_.empty()) {
        return;
    }
    for (Item& i : items_) {
        i.asked = i.failed || !i.thumb.isEmpty();  // przerwane pobieranie zacznie się znowu
    }
    kept_[{provider_, picked_, kind_, animated_}] = {items_, page_, more_};
}

void ArtBrowser::load() {
    const auto it = kept_.find({provider_, picked_, kind_, animated_});
    if (it == kept_.end()) {
        fetchPage(0);
        return;
    }
    beginResetModel();
    items_ = it->second.items;
    endResetModel();
    page_ = it->second.page;
    more_ = it->second.more;
    emit countChanged();
    emit changed();
}

void ArtBrowser::search(const QString& title, bool show) {
    if (client() == nullptr || title.trimmed().isEmpty()) {
        return;
    }
    if (show) {
        keep();
        restart();
        picked_.clear();
        picked_title_.clear();
        busy_ = true;
    }
    ++*names_;
    games_.clear();
    message_.clear();
    emit changed();
    run(
        full_, names_,
        [b = backend_, p = client(),
         game =
             [&] {
                 app::ArtGame g = game_;
                 g.title = title.trimmed().toStdString();
                 return g;
             }()]() -> std::expected<std::vector<app::ArtCandidate>, app::ArtFail> {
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
        [this, show](const std::expected<std::vector<app::ArtCandidate>, app::ArtFail>& found) {
            if (!found) {
                failed(found.error());
                return;
            }
            setGames(*found, show);
        });
}

void ArtBrowser::setGames(const std::vector<app::ArtCandidate>& found, bool show) {
    constexpr std::size_t kShown = 24;  // krótkie hasło w zbiorze Libretro daje ich tysiące
    if (show) {
        busy_ = false;
    }
    for (std::size_t i = 0; i < std::min(found.size(), kShown); ++i) {
        const app::ArtCandidate& c = found[i];
        games_.append(
            QVariantMap{{QStringLiteral("id"), qs(c.id)},
                        {QStringLiteral("title"),
                         qs(c.title) + (c.year ? QStringLiteral(" (%1)").arg(*c.year) : QString())}});
    }
    if (!found.empty()) {
        if (show) {
            picked_title_ = games_.front().toMap().value(QStringLiteral("title")).toString();
            pick(qs(found.front().id));
        } else {
            emit changed();
        }
        return;
    }
    message_ = QStringLiteral("Serwis nie zna takiego tytułu. Wpisz inny, na przykład krótszy.");
    emit changed();
}

void ArtBrowser::pick(const QString& id) {
    keep();
    restart();
    picked_ = id;
    load();
}

void ArtBrowser::choose(const QString& id) {
    const auto it = std::ranges::find_if(
        games_, [&](const QVariant& g) { return g.toMap().value(QStringLiteral("id")).toString() == id; });
    if (it == games_.end()) {
        return;
    }
    const QString title = it->toMap().value(QStringLiteral("title")).toString();
    keep();  // przed zmianą tytułu: zapisuje poprzednią grę
    picked_title_ = title;
    restart();
    picked_ = id;
    load();
    remember();
}

void ArtBrowser::remember() {
    if (picked_title_.isEmpty()) {  // serwis sam rozpoznał grę
        return;
    }
    const app::ArtSync::Match match{picked_.toStdString(), picked_title_.toStdString()};
    auto& known = matches_[{game_id_.toStdString(), provider_}];
    if (known != match) {
        known = match;
        emit matched(game_id_, source(), picked_, picked_title_);
    }
}

void ArtBrowser::loadMore() {
    if (more_ && !busy_) {
        fetchPage(page_ + 1);
    }
}

void ArtBrowser::fetchPage(int page) {
    busy_ = true;
    message_.clear();
    emit changed();
    const app::ArtAsk ask{kind_, animated_, page};
    run(
        pool_, list_,
        [b = backend_, p = client(), id = picked_.toStdString(), ask] { return p->art(id, ask); },
        [this, page](const std::expected<app::ArtPage, app::ArtFail>& got) {
            if (!got) {
                failed(got.error());
                return;
            }
            std::vector<Item> fresh;
            for (const app::ArtItem& a : got->items) {
                const auto same = [&](const Item& i) { return i.art.ref == a.ref; };
                if (app::art_url(provider_, a.ref) && std::ranges::none_of(items_, same)) {
                    fresh.push_back({a, {}, false, false});  // strony mogą się przesunąć: bez powtórek
                }
            }
            if (!fresh.empty()) {
                beginInsertRows({}, count(), count() + static_cast<int>(fresh.size()) - 1);
                std::ranges::move(fresh, std::back_inserter(items_));
                endInsertRows();
                emit countChanged();
            }
            busy_ = false;
            page_ = page;
            more_ = got->more;
            if (items_.empty()) {
                message_ = animated_
                               ? QStringLiteral("Serwis nie ma animowanych grafik tego rodzaju dla tej gry.")
                               : QStringLiteral("Serwis nie ma grafik tego rodzaju dla tej gry.");
            }
            emit changed();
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
        [b = backend_, p = provider_, ref = whole ? item.art.ref : item.art.thumb, moving, current = list_,
         mine = list_->load()] {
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
        [b = backend_, p = provider_, ref = items_[static_cast<std::size_t>(row)].art.ref, moving = animated_,
         current = shown_, mine = shown_->load()] {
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
