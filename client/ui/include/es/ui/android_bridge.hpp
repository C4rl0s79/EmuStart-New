#pragma once

// Części Androida, które istnieją tylko w Javie (`client/android/src`): skaner kodów QR, Android Keystore i
// pad. W Windows: `handheld()` = false, reszta nic nie robi.

#include "es/ui/pad_mapping.hpp"

#include <QString>
#include <QStringList>
#include <QVariantList>

#include <cstdint>
#include <functional>

namespace es::ui {

// Telefon albo tablet: ekran mówi o urządzeniu, nie o komputerze, i ma skaner.
[[nodiscard]] bool handheld() noexcept;

// Nazwa modelu do pola „nazwa urządzenia”; pusta poza Androidem.
[[nodiscard]] QString device_model();

// Pusty tekst bez `failed` = rezygnacja. `done` woła wątek ekranu Androida, nie Qt.
void scan_code(std::function<void(const QString& text, bool failed)> done);

// Podłącza Android Keystore do `storage::system_protect`; przed pierwszym odczytem sekretów.
void connect_vault();

// Podłącza proces izolowany do `imgdec::ImageDecoder`; przed pierwszą grafiką.
void connect_decoder();

// Podłącza emulatory zainstalowane w systemie do uruchamiania gier.
void connect_emulators();

// Folder gier we wspólnej pamięci, widoczny dla emulatorów; pusty poza Androidem (tam jest obok programu).
[[nodiscard]] QString shared_games_dir();
// Zgoda systemu na ten folder; poza Androidem niepotrzebna. `ask_storage` otwiera ustawienia systemu.
[[nodiscard]] bool storage_allowed();
// Pamięć urządzenia (pierwsza) i karty SD; na Windows pusta lista.
[[nodiscard]] QStringList storage_roots();
void ask_storage();

// Powiadomienie i praca w tle na czas pobierania gier; pusty tytuł = koniec, `percent` < 0 = jeszcze
// nieznany.
void show_download(const QString& title, int percent);

// Uruchamia systemowy instalator pobranej aktualizacji APK; false = najpierw potrzebna zgoda w ustawieniach.
[[nodiscard]] bool install_apk(const QString& path);

struct PadAxes {
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t scroll = 0;
    std::int16_t lt = 0;
    std::int16_t rt = 0;
};
struct PadEvents {
    std::function<void(PadButton button, bool down, const QString& kind)> button;  // kind: patrz `padUsed`
    std::function<void(const PadAxes& axes)> axes;
    std::function<void(const QVariantList& pads)> devices;  // `id`, `name`
};
// Pad z okna Androida; zdarzenia woła jego wątek. Puste = koniec odbierania.
void connect_pads(PadEvents events);

}  // namespace es::ui
