#pragma once

// Log serwera w plikach (5d-8): kopia tego, co serwer pisze do strumienia (`std::cerr`), w
// `<katalog>\es-server_RRRR-MM-DD_GG-MM-SS.log`, każda linia z datą i godziną; nowy plik przy starcie i po
// `kRotate` pracy, stare pliki zostają.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <ostream>
#include <streambuf>
#include <string>
#include <string_view>

namespace es::srv::main {

class LogTee : public std::streambuf {
public:
    using Clock = std::function<std::chrono::system_clock::time_point()>;
    static constexpr std::chrono::hours kRotate{24};

    // Podpina się pod `stream` (konsola dostaje wszystko jak dotąd); destruktor przywraca poprzedni bufor.
    LogTee(std::ostream& stream, std::filesystem::path dir, Clock now = std::chrono::system_clock::now);
    LogTee(const LogTee&) = delete;
    LogTee& operator=(const LogTee&) = delete;
    LogTee(LogTee&&) = delete;
    LogTee& operator=(LogTee&&) = delete;
    ~LogTee() override;

    // Linia tylko do pliku (np. komunikaty startowe wypisane na `std::cout`).
    void note(std::string_view line);
    // Bieżący plik; pusty, gdy nie udało się go otworzyć.
    [[nodiscard]] std::filesystem::path file() const;
    [[nodiscard]] static std::string file_name(std::chrono::system_clock::time_point at);

protected:
    int_type overflow(int_type ch) override;
    std::streamsize xsputn(const char* s, std::streamsize n) override;
    int sync() override;

private:
    // Pod `mu_`: znacznik czasu na początku linii, zmiana pliku po `kRotate`.
    void to_file(std::string_view s);
    void open(std::chrono::system_clock::time_point at);

    std::ostream* stream_;
    std::streambuf* console_;
    std::filesystem::path dir_;
    Clock now_;
    mutable std::mutex mu_;
    std::ofstream out_;
    std::filesystem::path file_;
    std::chrono::system_clock::time_point opened_{};
    bool line_start_ = true;
    bool warned_ = false;
};

}  // namespace es::srv::main
