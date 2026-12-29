#include "es/ui/deck_desktop.hpp"

#include "es/ui/deck_layer.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// po windows.h
#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <string_view>

namespace es::ui {

namespace {

constexpr const wchar_t* kTrayClass = L"EmuStartDeckTray";
constexpr UINT kTrayEvent = WM_APP + 1;

UINT show_message() {
    static const UINT id = RegisterWindowMessageW(L"EmuStartShow");
    return id;
}

UINT taskbar_message() {
    static const UINT id = RegisterWindowMessageW(L"TaskbarCreated");
    return id;
}

bool on_windows() {  // testy działają bez okien systemu
    return QGuiApplication::platformName() == QStringLiteral("windows");
}

std::vector<TopWindow> top_windows() {
    constexpr std::size_t kMax = 20'000;  // kolejność zmienia się w trakcie; pętla nie może krążyć
    std::vector<TopWindow> out;
    for (HWND w = GetTopWindow(nullptr); w != nullptr && out.size() < kMax; w = GetWindow(w, GW_HWNDNEXT)) {
        std::array<wchar_t, 32> name{};
        const int n = GetClassNameW(w, name.data(), static_cast<int>(name.size()));
        const std::wstring_view cls(name.data(), static_cast<std::size_t>(std::max(n, 0)));
        out.push_back({reinterpret_cast<std::uintptr_t>(w), cls == L"Progman" || cls == L"WorkerW",
                       IsWindowVisible(w) != 0});
    }
    return out;
}

// Gra, film albo prezentacja na całym ekranie: Deck na wierzchu by je zasłonił.
bool full_screen_running() {
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    return SUCCEEDED(SHQueryUserNotificationState(&state)) &&
           (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE);
}

bool is_topmost(QWindow& window) {
    return (GetWindowLongPtrW(reinterpret_cast<HWND>(window.winId()), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

HMENU build_menu(const QVariantList& items, QStringList& ids) {
    const HMENU menu = CreatePopupMenu();
    for (const QVariant& entry : items) {
        const QVariantMap item = entry.toMap();
        const QString label =
            item.value(QStringLiteral("label")).toString().replace(QLatin1Char('&'), QStringLiteral("&&"));
        const QVariantList inner = item.value(QStringLiteral("items")).toList();
        const auto* text = reinterpret_cast<const wchar_t*>(label.utf16());
        if (label.isEmpty()) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        } else if (!inner.isEmpty()) {
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(build_menu(inner, ids)), text);
        } else {
            ids.append(item.value(QStringLiteral("id")).toString());
            const auto id = static_cast<UINT>(ids.size());  // od 1: 0 = nic nie wybrano
            AppendMenuW(menu, item.value(QStringLiteral("checked")).toBool() ? MF_CHECKED : MF_STRING, id,
                        text);
            if (item.value(QStringLiteral("main")).toBool()) {
                SetMenuDefaultItem(menu, id, FALSE);
            }
        }
    }
    return menu;
}

void place(QWindow& window, bool topmost) {
    const HWND own = reinterpret_cast<HWND>(window.winId());
    // Qt przy `WindowDoesNotAcceptFocus` nie ustawia stylu: okno trafiałoby do menu nad grą jako okno
    // programu.
    const LONG_PTR style = GetWindowLongPtrW(own, GWL_EXSTYLE);
    if ((style & WS_EX_NOACTIVATE) == 0) {
        SetWindowLongPtrW(own, GWL_EXSTYLE, style | WS_EX_NOACTIVATE);
    }
    constexpr UINT kOrderOnly = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    if (topmost != is_topmost(window)) {
        SetWindowPos(own, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, kOrderOnly);
    }
    if (topmost) {
        return;
    }
    auto order = top_windows();
    for (;;) {
        const DeckPlace to = deck_place(order, window.winId());
        if (to.kind != DeckPlace::Kind::top && to.kind != DeckPlace::Kind::below) {
            return;
        }
        const HWND after = to.kind == DeckPlace::Kind::top ? HWND_TOP : reinterpret_cast<HWND>(to.after);
        if (SetWindowPos(own, after, 0, 0, 0, 0, kOrderOnly) != 0 || to.kind == DeckPlace::Kind::top) {
            return;
        }
        // Pod okno programu z prawami administratora system nie wpuszcza: następne w górę.
        std::erase_if(order, [&to](const TopWindow& w) { return w.id == to.after; });
    }
}

}  // namespace

bool show_running_client() {
    const HWND tray = FindWindowW(kTrayClass, nullptr);
    if (tray == nullptr) {
        return false;
    }
    AllowSetForegroundWindow(ASFW_ANY);
    return PostMessageW(tray, show_message(), 0, 0) != 0;
}

struct DeckDesktop::Tray {
    explicit Tray(DeckDesktop& owner) : deck(owner) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = &Tray::proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = kTrayClass;
        RegisterClassW(&cls);  // drugi raz w procesie: już jest
        // Zwykłe ukryte okno: okna „tylko na komunikaty” nie dostają wiadomości o starcie Explorera.
        window = CreateWindowExW(WS_EX_TOOLWINDOW, kTrayClass, L"EmuStart Deck", WS_POPUP, 0, 0, 0, 0,
                                 nullptr, nullptr, cls.hInstance, this);
        icon =
            static_cast<HICON>(LoadImageW(cls.hInstance, L"IDI_ICON1", IMAGE_ICON,
                                          GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
        add();
    }
    ~Tray() {
        NOTIFYICONDATAW data = base();
        Shell_NotifyIconW(NIM_DELETE, &data);
        DestroyWindow(window);
        DestroyIcon(icon);
    }
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;
    Tray(Tray&&) = delete;
    Tray& operator=(Tray&&) = delete;

    [[nodiscard]] NOTIFYICONDATAW base() const {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = window;
        data.uID = 1;
        return data;
    }
    void add() const {
        NOTIFYICONDATAW data = base();
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        data.uCallbackMessage = kTrayEvent;
        data.hIcon = icon;
        constexpr std::wstring_view tip = L"EmuStart";
        std::ranges::copy(tip, data.szTip);
        Shell_NotifyIconW(NIM_ADD, &data);
    }
    static LRESULT CALLBACK proc(HWND w, UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_NCCREATE) {
            const auto* made =
                reinterpret_cast<const CREATESTRUCTW*>(lp);  // NOLINT(performance-no-int-to-ptr)
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(made->lpCreateParams));
        }
        // NOLINTNEXTLINE(performance-no-int-to-ptr)
        const auto* tray = reinterpret_cast<const Tray*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (tray != nullptr) {
            if (message == kTrayEvent && LOWORD(lp) == WM_LBUTTONUP) {
                QMetaObject::invokeMethod(&tray->deck, &DeckDesktop::openRequested, Qt::QueuedConnection);
                return 0;
            }
            if (message == kTrayEvent && LOWORD(lp) == WM_RBUTTONUP) {
                QMetaObject::invokeMethod(&tray->deck, &DeckDesktop::menuRequested, Qt::QueuedConnection);
                return 0;
            }
            if (message == show_message()) {
                QMetaObject::invokeMethod(&tray->deck, &DeckDesktop::openRequested, Qt::QueuedConnection);
                return 0;
            }
            if (message == taskbar_message()) {  // Explorer wstał od nowa: ikona i pulpit są nowe
                tray->add();
                tray->deck.guard(true);
            }
        }
        return DefWindowProcW(w, message, wp, lp);
    }

    DeckDesktop& deck;
    HWND window = nullptr;
    HICON icon = nullptr;
};

DeckDesktop::DeckDesktop(QObject* parent) : QObject(parent) {
    measure();
    if (on_windows()) {
        tray_ = std::make_unique<Tray>(*this);
    }
    timer_.setInterval(std::chrono::seconds(3));
    connect(&timer_, &QTimer::timeout, this, [this] {
        measure();
        guard(false);
    });
    timer_.start();
}

DeckDesktop::~DeckDesktop() = default;

void DeckDesktop::measure() {
    const QScreen* s = QGuiApplication::primaryScreen();
    if (s == nullptr) {
        return;  // ekran odłączony; wróci przy następnym sprawdzeniu
    }
    const QString key = QStringLiteral("%1x%2@%3")
                            .arg(s->geometry().width())
                            .arg(s->geometry().height())
                            .arg(s->devicePixelRatio());
    if (s->availableGeometry() != area_ || s->geometry() != screen_ || key != screen_key_) {
        area_ = s->availableGeometry();
        screen_ = s->geometry();
        screen_key_ = key;
        emit areaChanged();
    }
}

void DeckDesktop::guard(bool all) {
    std::erase_if(pinned_, [](const auto& w) { return w.isNull(); });
    if (!on_windows()) {
        return;
    }
    const bool top = topmost_ && !full_screen_running();
    const auto order = top_windows();
    for (const auto& w : pinned_) {
        if (w->isVisible() && (all || top != is_topmost(*w) || under_desktop(order, w->winId()))) {
            place(*w, top);
        }
    }
}

void DeckDesktop::pin(QObject* window) {
    auto* w = qobject_cast<QWindow*>(window);
    if (w == nullptr) {
        return;
    }
    if (std::ranges::none_of(pinned_, [w](const auto& p) { return p == w; })) {
        pinned_.emplace_back(w);
        // Pokazane okno system stawia na wierzchu, a QML pokazuje je czasem dopiero po `pin`.
        connect(w, &QWindow::visibleChanged, this, [this] { guard(true); }, Qt::QueuedConnection);
    }
    if (on_windows()) {
        place(*w, topmost_ && !full_screen_running());
    }
}

void DeckDesktop::setTopmost(bool on) {
    if (on != topmost_) {
        topmost_ = on;
        emit topmostChanged();
        guard(true);
    }
}

void DeckDesktop::notice(const QString& text) {
    if (!tray_) {
        return;
    }
    NOTIFYICONDATAW data = tray_->base();
    data.uFlags = NIF_INFO;
    data.dwInfoFlags = NIIF_INFO;
    constexpr std::wstring_view title = L"EmuStart";
    std::ranges::copy(title, data.szInfoTitle);
    const std::wstring body = text.left(static_cast<qsizetype>(std::size(data.szInfo)) - 1).toStdWString();
    std::ranges::copy(body, data.szInfo);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void DeckDesktop::popup(const QVariantList& items) {
    if (!tray_) {
        return;
    }
    const QPointer<DeckDesktop> self(this);
    QStringList ids;
    const HMENU menu = build_menu(items, ids);
    POINT at{};
    GetCursorPos(&at);
    SetForegroundWindow(tray_->window);  // inaczej menu nie zamyka się po kliknięciu obok
    const BOOL picked =
        TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, tray_->window, nullptr);
    DestroyMenu(menu);  // razem z podmenu
    if (self && picked > 0 && picked <= ids.size()) {
        // Kolejką: wybór może wyłączyć Deck, a z nim ten obiekt.
        QMetaObject::invokeMethod(
            this, [this, id = ids.at(picked - 1)] { emit chosen(id); }, Qt::QueuedConnection);
    }
}

bool DeckDesktop::hovered(QObject* window, int margin) const {
    const auto* w = qobject_cast<const QWindow*>(window);
    return w != nullptr && w->isVisible() &&
           w->geometry().adjusted(-margin, -margin, margin, margin).contains(QCursor::pos());
}

}  // namespace es::ui
