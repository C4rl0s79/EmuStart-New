#include "es/srv/infra/secret_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h musi być pierwszy
#include <dpapi.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <utility>

namespace es::srv::infra {

namespace {

// Nagłówek pliku: magia + wersja formatu. Po nim blob DPAPI.
constexpr std::array<char, 8> kMagic = {'E', 'S', 'S', 'E', 'C', 'R', '0', '1'};
// Entropia aplikacji: blob DPAPI innej aplikacji tego samego konta nie odszyfruje się jako sejf EmuStart.
constexpr std::string_view kEntropy = "EmuStart secrets.bin v1";
constexpr std::size_t kMaxFileBytes = std::size_t{16} * 1024U * 1024U;

std::unexpected<SecretError> fail(SecretErrc code, std::string message) {
    return std::unexpected(SecretError{code, std::move(message)});
}

void wipe(std::string& s) noexcept {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
    }
    s.clear();
}

void wipe(std::vector<std::uint8_t>& v) noexcept {
    if (!v.empty()) {
        SecureZeroMemory(v.data(), v.size());
    }
    v.clear();
}

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t n) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(n >> (8 * i)));
    }
}

bool get_u32(const std::vector<std::uint8_t>& in, std::size_t& pos, std::uint32_t& n) {
    if (in.size() - pos < 4) {
        return false;
    }
    n = 0;
    for (int i = 0; i < 4; ++i) {
        n |= static_cast<std::uint32_t>(in[pos + i]) << (8 * i);
    }
    pos += 4;
    return true;
}

// Treść jawna: liczba wpisów, potem (długość nazwy, nazwa, długość wartości, wartość).
std::vector<std::uint8_t> encode(const std::map<std::string, SecretValue, std::less<>>& entries) {
    std::vector<std::uint8_t> out;
    put_u32(out, static_cast<std::uint32_t>(entries.size()));
    for (const auto& [name, value] : entries) {
        put_u32(out, static_cast<std::uint32_t>(name.size()));
        out.insert(out.end(), name.begin(), name.end());
        const std::string_view v = value.reveal();
        put_u32(out, static_cast<std::uint32_t>(v.size()));
        out.insert(out.end(), v.begin(), v.end());
    }
    return out;
}

bool decode(const std::vector<std::uint8_t>& in, std::map<std::string, SecretValue, std::less<>>& out) {
    std::size_t pos = 0;
    std::uint32_t count = 0;
    if (!get_u32(in, pos, count)) {
        return false;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t nlen = 0;
        if (!get_u32(in, pos, nlen) || in.size() - pos < nlen) {
            return false;
        }
        std::string name(reinterpret_cast<const char*>(in.data() + pos), nlen);  // NOLINT: bajty → tekst
        pos += nlen;
        std::uint32_t vlen = 0;
        if (!get_u32(in, pos, vlen) || in.size() - pos < vlen) {
            return false;
        }
        std::string value(reinterpret_cast<const char*>(in.data() + pos), vlen);  // NOLINT: bajty → tekst
        pos += vlen;
        if (!SecretStore::valid_name(name) ||
            !out.emplace(std::move(name), SecretValue(std::move(value))).second) {
            return false;
        }
    }
    return pos == in.size();
}

DATA_BLOB blob_of(const void* data, std::size_t size) {
    return DATA_BLOB{static_cast<DWORD>(size), static_cast<BYTE*>(const_cast<void*>(data))};  // NOLINT: API C
}

}  // namespace

// ------------------------------------------------------------------------------------------------
// SecretValue
void SecretValue::wipe() noexcept {
    infra::wipe(value_);
}

SecretValue& SecretValue::operator=(const SecretValue& other) {
    if (this != &other) {
        wipe();
        value_ = other.value_;
    }
    return *this;
}

SecretValue::SecretValue(SecretValue&& other) noexcept : value_(std::move(other.value_)) {
    other.wipe();
}

SecretValue& SecretValue::operator=(SecretValue&& other) noexcept {
    if (this != &other) {
        wipe();
        value_ = std::move(other.value_);
        other.wipe();
    }
    return *this;
}

SecretValue::~SecretValue() {
    wipe();
}

// ------------------------------------------------------------------------------------------------
// SecretStore
bool SecretStore::valid_name(std::string_view name) noexcept {
    return !name.empty() && name.size() <= 128 && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
               c == '-';
    });
}

SecretResult<SecretStore> SecretStore::open(std::filesystem::path file) {
    SecretStore store(std::move(file));
    std::error_code ec;
    if (!std::filesystem::exists(store.file_, ec)) {
        if (ec) {
            return fail(SecretErrc::io_error, "nie da się sprawdzić pliku sejfu");
        }
        return store;
    }
    std::ifstream in(store.file_, std::ios::binary);
    if (!in) {
        return fail(SecretErrc::io_error, "nie da się otworzyć pliku sejfu");
    }
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Nagłówek jest jawny (nie sekret), więc zwykłe porównanie.
    const auto header = [&] {
        return std::string_view(reinterpret_cast<const char*>(bytes.data()), kMagic.size());  // NOLINT: bajty
    };
    if (bytes.size() > kMaxFileBytes || bytes.size() < kMagic.size() ||
        header() != std::string_view(kMagic.data(), kMagic.size())) {
        return fail(SecretErrc::corrupt, "plik nie jest sejfem EmuStart w tej wersji");
    }
    DATA_BLOB cipher = blob_of(bytes.data() + kMagic.size(), bytes.size() - kMagic.size());
    DATA_BLOB entropy = blob_of(kEntropy.data(), kEntropy.size());
    DATA_BLOB plain{};
    if (!CryptUnprotectData(&cipher, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &plain)) {
        return fail(SecretErrc::corrupt,
                    "DPAPI odrzuca sejf (zmieniony plik, inne konto albo inny komputer)");
    }
    std::vector<std::uint8_t> clear(plain.pbData, plain.pbData + plain.cbData);
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    const bool ok = decode(clear, store.entries_);
    wipe(clear);
    if (!ok) {
        return fail(SecretErrc::corrupt, "niepoprawna treść sejfu");
    }
    return store;
}

bool SecretStore::contains(std::string_view name) const {
    return entries_.contains(name);
}

std::optional<SecretValue> SecretStore::get(std::string_view name) const {
    const auto it = entries_.find(name);
    return it == entries_.end() ? std::nullopt : std::optional<SecretValue>(it->second);
}

std::vector<std::string> SecretStore::names() const {
    std::vector<std::string> out;
    out.reserve(entries_.size());
    for (const auto& [name, value] : entries_) {
        out.push_back(name);
    }
    return out;
}

SecretResult<void> SecretStore::set(std::string_view name, SecretValue value) {
    if (!valid_name(name)) {
        return fail(SecretErrc::invalid_name, "niedozwolona nazwa sekretu");
    }
    auto next = entries_;
    next.insert_or_assign(std::string(name), std::move(value));
    if (auto saved = save(next); !saved) {
        return saved;
    }
    entries_ = std::move(next);
    return {};
}

SecretResult<void> SecretStore::erase(std::string_view name) {
    if (!entries_.contains(name)) {
        return {};
    }
    auto next = entries_;
    next.erase(next.find(name));
    if (auto saved = save(next); !saved) {
        return saved;
    }
    entries_ = std::move(next);
    return {};
}

SecretResult<void> SecretStore::save(const std::map<std::string, SecretValue, std::less<>>& entries) const {
    std::vector<std::uint8_t> clear = encode(entries);
    DATA_BLOB plain = blob_of(clear.data(), clear.size());
    DATA_BLOB entropy = blob_of(kEntropy.data(), kEntropy.size());
    DATA_BLOB cipher{};
    const BOOL protected_ok = CryptProtectData(&plain, L"EmuStart secrets", &entropy, nullptr, nullptr,
                                               CRYPTPROTECT_UI_FORBIDDEN, &cipher);
    wipe(clear);
    if (!protected_ok) {
        return fail(SecretErrc::crypto_error, "DPAPI odmówiło szyfrowania");
    }
    std::vector<std::uint8_t> bytes(kMagic.begin(), kMagic.end());
    bytes.insert(bytes.end(), cipher.pbData, cipher.pbData + cipher.cbData);
    LocalFree(cipher.pbData);

    // Plik tymczasowy w tym samym katalogu (podmiana w obrębie woluminu), nazwa losowa, tworzony tylko jako
    // nowy.
    std::random_device rd;
    const std::filesystem::path tmp = file_.parent_path() / (file_.filename().wstring() + L".tmp-" +
                                                             std::to_wstring(rd()) + std::to_wstring(rd()));
    HANDLE h =
        CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return fail(SecretErrc::io_error, "nie da się utworzyć pliku tymczasowego sejfu");
    }
    DWORD written = 0;
    const BOOL wrote = WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    const BOOL flushed = wrote ? FlushFileBuffers(h) : FALSE;
    CloseHandle(h);
    const auto cleanup = [&] {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
    };
    if (!wrote || written != bytes.size() || !flushed) {
        cleanup();
        return fail(SecretErrc::io_error, "zapis pliku tymczasowego sejfu nie powiódł się");
    }
    try {
        if (before_replace_for_tests) {
            before_replace_for_tests();
        }
    } catch (...) {
        cleanup();
        return fail(SecretErrc::io_error, "zapis sejfu przerwany przed podmianą");
    }
    if (!MoveFileExW(tmp.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        cleanup();
        return fail(SecretErrc::io_error, "podmiana pliku sejfu nie powiodła się");
    }
    return {};
}

}  // namespace es::srv::infra
