#include "es/ui/android_bridge.hpp"

#include <QtGlobal>

#ifdef Q_OS_ANDROID
#include "es/cli/app/device_launch.hpp"
#include "es/common/path.hpp"
#include "es/imgdec/image_decoder.hpp"
#include "es/storage/system_cipher.hpp"

#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <android/keycodes.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#endif

namespace es::ui {

#ifdef Q_OS_ANDROID

namespace {

constexpr const char* kScanner = "io/github/c4rl0s79/emustartnew/Scanner";
constexpr const char* kDecoder = "io/github/c4rl0s79/emustartnew/Decoder";
constexpr const char* kVault = "io/github/c4rl0s79/emustartnew/Vault";

constexpr const char* kStorage = "io/github/c4rl0s79/emustartnew/Storage";
constexpr const char* kDownload = "io/github/c4rl0s79/emustartnew/DownloadService";
constexpr const char* kEmulators = "io/github/c4rl0s79/emustartnew/Emulators";
constexpr const char* kActivity = "io/github/c4rl0s79/emustartnew/MainActivity";

std::mutex g_mutex;
PadEvents g_pads;
std::function<void(const QString&, bool)> g_scanned;

void scanned(JNIEnv* /*env*/, jclass /*self*/, jstring text, jboolean failed) {
    std::function<void(const QString&, bool)> done;
    {
        const std::scoped_lock lock(g_mutex);
        done = std::exchange(g_scanned, nullptr);
    }
    if (done) {
        done(QJniObject(text).toString(), failed == JNI_TRUE);
    }
}

std::optional<PadButton> button_of(jint code) {
    switch (code) {
        case AKEYCODE_BUTTON_A:
        case AKEYCODE_DPAD_CENTER:
            return PadButton::a;
        case AKEYCODE_BUTTON_B:
            return PadButton::b;
        case AKEYCODE_BUTTON_X:
            return PadButton::x;
        case AKEYCODE_BUTTON_Y:
            return PadButton::y;
        case AKEYCODE_BUTTON_SELECT:
            return PadButton::back;
        case AKEYCODE_BUTTON_START:
        case AKEYCODE_MENU:
            return PadButton::start;
        case AKEYCODE_BUTTON_L1:
            return PadButton::lb;
        case AKEYCODE_BUTTON_R1:
            return PadButton::rb;
        case AKEYCODE_BUTTON_L2:
            return PadButton::lt;
        case AKEYCODE_BUTTON_R2:
            return PadButton::rt;
        case AKEYCODE_DPAD_UP:
            return PadButton::up;
        case AKEYCODE_DPAD_DOWN:
            return PadButton::down;
        case AKEYCODE_DPAD_LEFT:
            return PadButton::left;
        case AKEYCODE_DPAD_RIGHT:
            return PadButton::right;
        default:
            return std::nullopt;
    }
}

QString pad_kind(jint vendor) {
    return vendor == 0x054c   ? QStringLiteral("ps")
           : vendor == 0x057e ? QStringLiteral("nintendo")
                              : QStringLiteral("xbox");
}

void pad_button(JNIEnv* /*env*/, jclass /*self*/, jint code, jboolean down, jint vendor) {
    const std::scoped_lock lock(g_mutex);  // odbiorca nie zniknie w trakcie wywołania
    if (const auto b = button_of(code); b && g_pads.button) {
        g_pads.button(*b, down == JNI_TRUE, pad_kind(vendor));
    }
}

std::int16_t axis(float v) {
    return static_cast<std::int16_t>(std::clamp(v, -1.0F, 1.0F) * 32767.0F);
}

// Kolejność jak w `MainActivity`: X, Y, prawy drążek, krzyżak X, krzyżak Y, spusty.
void pad_axes(JNIEnv* env, jclass /*self*/, jfloatArray values, jint /*vendor*/) {
    std::array<jfloat, 7> v{};
    env->GetFloatArrayRegion(values, 0, static_cast<jsize>(v.size()), v.data());
    const std::scoped_lock lock(g_mutex);
    if (g_pads.axes && env->ExceptionCheck() == JNI_FALSE) {
        // Krzyżak będący osią ma pierwszeństwo przed drążkiem.
        const bool hat = v[3] != 0.0F || v[4] != 0.0F;
        g_pads.axes({axis(hat ? v[3] : v[0]), axis(hat ? v[4] : v[1]), axis(v[2]), axis(v[5]), axis(v[6])});
    }
}

void pad_devices(JNIEnv* env, jclass /*self*/, jobjectArray ids, jobjectArray names) {
    QVariantList list;
    for (jsize i = 0; i < env->GetArrayLength(ids); ++i) {
        const auto text = [&](jobjectArray from) {
            return QJniObject::fromLocalRef(env->GetObjectArrayElement(from, i)).toString();
        };
        list.append(QVariantMap{{QStringLiteral("id"), text(ids)}, {QStringLiteral("name"), text(names)}});
    }
    const std::scoped_lock lock(g_mutex);
    if (g_pads.devices) {
        g_pads.devices(list);
    }
}

QJniObject java_bytes(QJniEnvironment& env, const void* data, std::size_t size) {
    if (size > static_cast<std::size_t>(std::numeric_limits<jsize>::max())) {
        return {};
    }
    auto out = QJniObject::fromLocalRef(env->NewByteArray(static_cast<jsize>(size)));
    if (out.isValid()) {
        env->SetByteArrayRegion(out.object<jbyteArray>(), 0, static_cast<jsize>(size),
                                static_cast<const jbyte*>(data));
    }
    return out;
}

// `Vault.seal` / `Vault.open`: tablica bajtów w obie strony; null = dane obce, wyjątek = chwilowa odmowa.
storage::Unsealed vault(const char* method, std::span<const std::uint8_t> bytes, std::string_view context) {
    QJniEnvironment env;
    const QJniObject in = java_bytes(env, bytes.data(), bytes.size());
    const QJniObject aad = java_bytes(env, context.data(), context.size());
    if (!in.isValid() || !aad.isValid()) {
        env.checkAndClearExceptions();
        return std::unexpected(storage::CipherError::unavailable);
    }
    const QJniObject out = QJniObject::callStaticObjectMethod(
        kVault, method, "([B[B)[B", in.object<jbyteArray>(), aad.object<jbyteArray>());
    if (env.checkAndClearExceptions()) {
        return std::unexpected(storage::CipherError::unavailable);
    }
    if (!out.isValid()) {
        return std::unexpected(storage::CipherError::foreign);
    }
    std::vector<std::uint8_t> result(static_cast<std::size_t>(env->GetArrayLength(out.object<jbyteArray>())));
    env->GetByteArrayRegion(out.object<jbyteArray>(), 0, static_cast<jsize>(result.size()),
                            reinterpret_cast<jbyte*>(result.data()));  // NOLINT: bajty JNI
    // Kopia w pamięci Javy zostaje do sprzątania; treść zerowana od razu.
    const std::vector<jbyte> zeros(result.size());
    env->SetByteArrayRegion(out.object<jbyteArray>(), 0, static_cast<jsize>(zeros.size()), zeros.data());
    return result;
}

}  // namespace

bool handheld() noexcept {
    return true;
}

QString device_model() {
    return QJniObject::getStaticObjectField<jstring>("android/os/Build", "MODEL").toString();
}

void scan_code(std::function<void(const QString& text, bool failed)> done) {
    QJniEnvironment env;
    static const bool ready = env.registerNativeMethods(
        kScanner, {{"done", "(Ljava/lang/String;Z)V", reinterpret_cast<void*>(scanned)}});  // NOLINT: JNI
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!ready || !activity.isValid()) {
        done({}, true);
        return;
    }
    {
        const std::scoped_lock lock(g_mutex);
        g_scanned = std::move(done);
    }
    QJniObject::callStaticMethod<void>(kScanner, "scan", "(Landroid/app/Activity;)V",
                                       activity.object<jobject>());
    if (env.checkAndClearExceptions()) {
        scanned(nullptr, nullptr, nullptr, JNI_TRUE);
    }
}

QString shared_games_dir() {
    const QString root = QJniObject::callStaticObjectMethod<jstring>(kStorage, "folder").toString();
    return root.isEmpty() ? QString() : root + QStringLiteral("/EmuStartNew");
}

bool storage_allowed() {
    return QJniObject::callStaticMethod<jboolean>(kStorage, "allowed") == JNI_TRUE;
}

QStringList storage_roots() {
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return QJniObject::callStaticObjectMethod(
               kStorage, "roots", "(Landroid/content/Context;)Ljava/lang/String;", context.object<jobject>())
        .toString()
        .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

void ask_storage() {
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    QJniObject::callStaticMethod<void>(kStorage, "ask", "(Landroid/app/Activity;)V",
                                       activity.object<jobject>());
}

void show_download(const QString& title, int percent) {
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    QJniObject::callStaticMethod<void>(kDownload, "show", "(Landroid/content/Context;Ljava/lang/String;I)V",
                                       context.object<jobject>(),
                                       QJniObject::fromString(title).object<jstring>(), jint{percent});
}

void connect_vault() {
    storage::set_system_cipher(
        [](std::span<const std::uint8_t> b,
           std::string_view context) -> std::optional<std::vector<std::uint8_t>> {
            auto sealed = vault("seal", b, context);
            return sealed ? std::optional(std::move(*sealed)) : std::nullopt;
        },
        [](std::span<const std::uint8_t> b, std::string_view context) { return vault("open", b, context); });
}

void connect_emulators() {
    auto& system = cli::app::device_emulators();
    system.find = [](const std::string& family) {
        QJniEnvironment env;
        const QJniObject context = QNativeInterface::QAndroidApplication::context();
        const QJniObject name = QJniObject::callStaticObjectMethod(
            kEmulators, "find", "(Landroid/content/Context;Ljava/lang/String;)Ljava/lang/String;",
            context.object<jobject>(),
            QJniObject::fromString(QString::fromStdString(family)).object<jstring>());
        return env.checkAndClearExceptions() ? std::string() : name.toString().toStdString();
    };
    system.play = [](const cli::app::DeviceGame& game) -> std::expected<void, std::string> {
        QJniEnvironment env;
        const auto text = [](const std::string& s) {
            return QJniObject::fromString(QString::fromStdString(s));
        };
        const QJniObject activity = QNativeInterface::QAndroidApplication::context();
        const QJniObject family = text(game.family);
        const QJniObject core = text(game.core);
        const QJniObject rom = text(common::utf8_of(game.rom));
        const QJniObject config = text(common::utf8_of(game.config));
        const QJniObject problem = QJniObject::callStaticObjectMethod(
            kEmulators, "play",
            "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/"
            "String;Z)"
            "Ljava/lang/String;",
            activity.object<jobject>(), family.object<jstring>(), core.object<jstring>(),
            rom.object<jstring>(), config.object<jstring>(), static_cast<jboolean>(game.fresh));
        if (env.checkAndClearExceptions() || !problem.isValid()) {
            return std::unexpected("system nie otworzył emulatora");
        }
        if (const std::string why = problem.toString().toStdString(); !why.empty()) {
            return std::unexpected(why);
        }
        return {};
    };
}

void connect_decoder() {
    imgdec::set_isolated_process([](int input, int output, const std::vector<std::string>& args,
                                    std::chrono::milliseconds timeout) -> std::function<void()> {
        QJniEnvironment env;
        const QJniObject context = QNativeInterface::QAndroidApplication::context();
        const auto list = QJniObject::fromLocalRef(
            env->NewObjectArray(static_cast<jsize>(args.size()), env.findClass("java/lang/String"), nullptr));
        for (std::size_t i = 0; list.isValid() && i < args.size(); ++i) {
            env->SetObjectArrayElement(list.object<jobjectArray>(), static_cast<jsize>(i),
                                       QJniObject::fromString(QString::fromStdString(args[i])).object());
        }
        const QJniObject run = context.isValid() && list.isValid()
                                   ? QJniObject::callStaticObjectMethod(
                                         kDecoder, "start",
                                         "(Landroid/content/Context;II[Ljava/lang/String;J)Lio/github/"
                                         "c4rl0s79/emustartnew/Decoder;",
                                         context.object(), jint{input}, jint{output},
                                         list.object<jobjectArray>(), static_cast<jlong>(timeout.count()))
                                   : QJniObject();
        if (env.checkAndClearExceptions() || !run.isValid()) {
            ::close(input);
            ::close(output);
            return {};
        }
        return [run] { run.callMethod<void>("stop"); };
    });
}

void connect_pads(PadEvents events) {
    {
        const std::scoped_lock lock(g_mutex);
        g_pads = std::move(events);
    }
    QJniEnvironment env;
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): rejestracja metod JNI
    static const bool ready = env.registerNativeMethods(
        kActivity,
        {{"button", "(IZI)V", reinterpret_cast<void*>(pad_button)},
         {"axes", "([FI)V", reinterpret_cast<void*>(pad_axes)},
         {"devices", "([Ljava/lang/String;[Ljava/lang/String;)V", reinterpret_cast<void*>(pad_devices)}});
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
    if (ready) {
        QJniObject::callStaticMethod<void>(kActivity, "connect");
    }
    env.checkAndClearExceptions();
}

bool install_apk(const QString& path) {
    QJniEnvironment env;
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    const QJniObject jpath = QJniObject::fromString(path);
    const jboolean ok = context.isValid() && jpath.isValid()
                            ? QJniObject::callStaticMethod<jboolean>(
                                  kActivity, "installApk", "(Landroid/content/Context;Ljava/lang/String;)Z",
                                  context.object(), jpath.object<jstring>())
                            : JNI_FALSE;
    return !env.checkAndClearExceptions() && ok == JNI_TRUE;
}

#else

bool handheld() noexcept {
    return false;
}

QString device_model() {
    return {};
}

QString shared_games_dir() {
    return {};
}

bool storage_allowed() {
    return true;
}

QStringList storage_roots() {
    return {};
}

void ask_storage() {}

void show_download(const QString& /*title*/, int /*percent*/) {}

bool install_apk(const QString& /*path*/) {
    return false;
}

// NOLINTNEXTLINE(performance-unnecessary-value-param): wersja dla Androida przejmuje `done`
void scan_code(std::function<void(const QString& text, bool failed)> done) {
    done({}, true);
}

void connect_vault() {}

void connect_emulators() {}

void connect_decoder() {}

// NOLINTNEXTLINE(performance-unnecessary-value-param): jak wyżej
void connect_pads(PadEvents /*events*/) {}

#endif

}  // namespace es::ui
