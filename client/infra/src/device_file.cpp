#include "es/cli/infra/device_file.hpp"

#include "es/common/error_text.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <random>
#include <sstream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Po windows.h: DPAPI korzysta z jego typów.
#include <dpapi.h>

namespace es::cli::infra {

namespace {

namespace json = boost::json;
namespace fs = std::filesystem;

constexpr std::string_view kFormat = "es-device-v1";
constexpr std::uintmax_t kMaxFile = std::uintmax_t{64} * 1024U;

std::wstring lower(std::wstring s) {
    std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

std::optional<fs::path> env_path(const wchar_t* name) {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(name, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) {
        return std::nullopt;
    }
    buf.resize(n);
    return fs::path(buf);
}

// `child` leży w `parent` albo jest nim (porównanie bez wielkości liter, po normalizacji).
bool within(const fs::path& child, const fs::path& parent) {
    const std::wstring c = lower(child.lexically_normal().native());
    std::wstring p = lower(parent.lexically_normal().native());
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) {
        p.pop_back();
    }
    return c == p ||
           (c.size() > p.size() && c.starts_with(p) && (c[p.size()] == L'\\' || c[p.size()] == L'/'));
}

std::unexpected<RootError> root_fail(RootErrc code, const std::string& message) {
    return std::unexpected(RootError{code, message});
}

std::unexpected<DeviceFileError> dev_fail(DeviceFileErrc code, const std::string& message) {
    return std::unexpected(DeviceFileError{code, message});
}

std::string entropy_of(const std::string& server_id, std::int64_t device_id) {
    return server_id + ":" + std::to_string(device_id);
}

DATA_BLOB blob_of(std::string& s) {
    return DATA_BLOB{static_cast<DWORD>(s.size()), reinterpret_cast<BYTE*>(s.data())};  // NOLINT
}

}  // namespace

std::expected<ClientRoot, RootError> ClientRoot::open(const fs::path& root) {
    return check(root, true);
}

std::expected<ClientRoot, RootError> ClientRoot::check(const fs::path& root, bool create_data) {
    if (!root.is_absolute()) {
        return root_fail(RootErrc::not_absolute, "katalog klienta musi być ścieżką bezwzględną");
    }
    const std::wstring& native = root.native();
    if (native.starts_with(L"\\\\")) {
        return root_fail(RootErrc::network_share, "katalog klienta nie może leżeć w udziale sieciowym");
    }
    for (const wchar_t* var :
         {L"SystemRoot", L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramW6432", L"ProgramData"}) {
        if (const auto p = env_path(var); p && within(root, *p)) {
            return root_fail(RootErrc::system_location,
                             "katalog klienta w katalogu systemowym: " + p->string());
        }
    }
    if (const auto sys = env_path(L"SystemDrive");
        sys && within(root, fs::path(sys->native() + L"\\")) && root.relative_path().empty()) {
        return root_fail(RootErrc::system_location,
                         "katalog klienta nie może być korzeniem dysku systemowego");
    }
    std::error_code ec;
    if (create_data) {
        fs::create_directories(root / "data", ec);
    }
    if (ec) {
        return root_fail(RootErrc::io_error,
                         "nie można utworzyć katalogu danych: " + es::common::error_text(ec));
    }
    // System plików woluminu: NTFS albo exFAT (uchwyt katalogu działa też w punktach montowania).
    std::wstring fs_name(MAX_PATH + 1, wchar_t{0});
    HANDLE dir = CreateFileW(root.c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    const bool known = dir != INVALID_HANDLE_VALUE &&
                       GetVolumeInformationByHandleW(dir, nullptr, 0, nullptr, nullptr, nullptr,
                                                     fs_name.data(), static_cast<DWORD>(fs_name.size())) != 0;
    if (dir != INVALID_HANDLE_VALUE) {
        CloseHandle(dir);
    }
    if (!known) {
        return root_fail(RootErrc::io_error, "nie można odczytać systemu plików woluminu (błąd " +
                                                 std::to_string(GetLastError()) + ")");
    }
    const std::wstring name = fs_name.c_str();
    if (name != L"NTFS" && name != L"exFAT") {
        return root_fail(RootErrc::unsupported_fs, "wymagany NTFS albo exFAT");
    }
    return ClientRoot{fs::path(root).make_preferred(), name == L"exFAT"};  // Qt podaje `/`
}

std::expected<void, DeviceFileError> save_device(const fs::path& file, const DeviceIdentity& id) {
    json::array endpoints;
    for (const ServerEndpoint& e : id.endpoints) {
        endpoints.push_back(json::object{{"host", e.host}, {"port", e.port}, {"ca", e.ca}});
    }
    std::string secret = json::serialize(json::object{{"device_token", id.device_token},
                                                      {"spki_sha256", id.spki_sha256},
                                                      {"host", id.host},
                                                      {"endpoints", std::move(endpoints)}});
    std::string entropy = entropy_of(id.server_id, id.device_id);
    DATA_BLOB in = blob_of(secret);
    DATA_BLOB ent = blob_of(entropy);
    DATA_BLOB out{};
    const BOOL ok =
        CryptProtectData(&in, L"EmuStart device", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    SecureZeroMemory(secret.data(), secret.size());
    if (ok == 0) {
        return dev_fail(DeviceFileErrc::io_error, "DPAPI: szyfrowanie nie powiodło się");
    }
    const std::string header =
        json::serialize(json::object{
            {"format", std::string(kFormat)}, {"server_id", id.server_id}, {"device_id", id.device_id}}) +
        "\n";
    const std::string body(reinterpret_cast<const char*>(out.pbData), out.cbData);  // NOLINT
    LocalFree(out.pbData);

    // Zapis atomowy: plik tymczasowy obok, potem podmiana z zapisem przez pamięć podręczną.
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    const fs::path tmp = file.parent_path() / (file.filename().native() + L"." +
                                               std::to_wstring(std::random_device{}()) + L".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << header << body;
        f.flush();
        if (!f) {
            fs::remove(tmp, ec);
            return dev_fail(DeviceFileErrc::io_error, "zapis device.bin nie powiódł się");
        }
    }
    if (MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        fs::remove(tmp, ec);
        return dev_fail(DeviceFileErrc::io_error, "podmiana device.bin nie powiodła się");
    }
    return {};
}

std::expected<DeviceIdentity, DeviceFileError> load_device(const fs::path& file) {
    std::ifstream f(file, std::ios::binary | std::ios::ate);
    if (!f) {
        return dev_fail(DeviceFileErrc::missing, "urządzenie niezarejestrowane");
    }
    if (static_cast<std::uintmax_t>(f.tellg()) > kMaxFile) {
        return dev_fail(DeviceFileErrc::invalid, "device.bin za duży");
    }
    f.seekg(0);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string all = ss.str();
    const std::size_t eol = all.find('\n');
    if (eol == std::string::npos) {
        return dev_fail(DeviceFileErrc::invalid, "device.bin bez nagłówka");
    }
    DeviceIdentity id;
    try {
        const json::object head = json::parse(std::string_view(all).substr(0, eol)).as_object();
        if (head.at("format").as_string() != kFormat) {
            return dev_fail(DeviceFileErrc::invalid, "nieznany format device.bin");
        }
        id.server_id = std::string(head.at("server_id").as_string());
        id.device_id = head.at("device_id").as_int64();
    } catch (const std::exception&) {
        return dev_fail(DeviceFileErrc::invalid, "uszkodzony nagłówek device.bin");
    }
    std::string body = all.substr(eol + 1);
    std::string entropy = entropy_of(id.server_id, id.device_id);
    DATA_BLOB in = blob_of(body);
    DATA_BLOB ent = blob_of(entropy);
    DATA_BLOB out{};
    if (CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) == 0) {
        return dev_fail(DeviceFileErrc::foreign, "device.bin z innego komputera albo konta Windows");
    }
    std::string secret(reinterpret_cast<const char*>(out.pbData), out.cbData);  // NOLINT
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    try {
        const json::object o = json::parse(secret).as_object();
        id.device_token = std::string(o.at("device_token").as_string());
        id.spki_sha256 = std::string(o.at("spki_sha256").as_string());
        id.host = std::string(o.at("host").as_string());
        for (const json::value& e : o.at("endpoints").as_array()) {
            const json::object& eo = e.as_object();
            id.endpoints.push_back(ServerEndpoint{std::string(eo.at("host").as_string()),
                                                  static_cast<std::uint16_t>(eo.at("port").as_int64()),
                                                  eo.contains("ca") && eo.at("ca").as_bool()});
        }
    } catch (const std::exception&) {
        SecureZeroMemory(secret.data(), secret.size());
        return dev_fail(DeviceFileErrc::invalid, "uszkodzona treść device.bin");
    }
    SecureZeroMemory(secret.data(), secret.size());
    return id;
}

}  // namespace es::cli::infra
