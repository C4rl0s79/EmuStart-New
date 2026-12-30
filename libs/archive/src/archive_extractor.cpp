#include "es/archive/archive_extractor.hpp"

#include "es/common/cmdline.hpp"
#include "es/common/path.hpp"

#ifdef _WIN32
#include <windows.h>
// po windows.h
#endif

#include <boost/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace es::archive {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

#ifdef _WIN32
struct Handle {
    HANDLE h = nullptr;
    ~Handle() {
        if (h != nullptr) {
            CloseHandle(h);
        }
    }
    Handle() = default;
    explicit Handle(HANDLE v) : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
#endif

struct RunOutput {
    std::uint32_t exit_code = 1;
    std::string stdout_text;
    std::string stderr_text;
};

#ifdef _WIN32
std::expected<RunOutput, std::string> run_isolated(const fs::path& exe, const std::wstring& cmdline,
                                                   std::chrono::milliseconds timeout) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;

    HANDLE out_r = nullptr;
    HANDLE out_w = nullptr;
    HANDLE err_r = nullptr;
    HANDLE err_w = nullptr;
    if (CreatePipe(&out_r, &out_w, &sa, 0) == 0 || CreatePipe(&err_r, &err_w, &sa, 0) == 0) {
        if (out_r != nullptr)
            CloseHandle(out_r);
        if (out_w != nullptr)
            CloseHandle(out_w);
        if (err_r != nullptr)
            CloseHandle(err_r);
        if (err_w != nullptr)
            CloseHandle(err_w);
        return std::unexpected("es-extract: CreatePipe failed");
    }
    Handle h_out_r(out_r);
    Handle h_out_w(out_w);
    Handle h_err_r(err_r);
    Handle h_err_w(err_w);
    SetHandleInformation(h_out_r.h, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(h_err_r.h, HANDLE_FLAG_INHERIT, 0);

    Handle job(CreateJobObjectW(nullptr, nullptr));
    if (job.h == nullptr) {
        return std::unexpected("es-extract: CreateJobObjectW failed");
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jli{};
    jli.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    jli.ProcessMemoryLimit = std::size_t{512} * 1024U * 1024U;  // 512 MiB
    if (SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &jli, sizeof jli) == 0) {
        return std::unexpected("es-extract: SetInformationJobObject failed");
    }

    // Dziecko dostaje tylko swoje dwa potoki. Bez listy przejęłoby też potoki procesu uruchamianego obok w
    // innym wątku (es-imgdec), a ten czekałby na koniec danych aż do zakończenia rozpakowywania.
    std::array<HANDLE, 2> inherit{h_out_w.h, h_err_w.h};
    SIZE_T attr_size = 0;
    (void)InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<std::byte> attr_buf(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());  // NOLINT
    if (InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) == 0) {
        return std::unexpected("es-extract: atrybuty procesu");
    }
    const auto free_attrs =
        std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                        decltype(&DeleteProcThreadAttributeList)>(attrs, DeleteProcThreadAttributeList);
    if (UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  static_cast<void*>(inherit.data()), sizeof(HANDLE) * inherit.size(),
                                  nullptr, nullptr) == 0) {
        return std::unexpected("es-extract: atrybuty procesu");
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = h_out_w.h;
    si.StartupInfo.hStdError = h_err_w.h;
    si.StartupInfo.hStdInput = nullptr;
    si.lpAttributeList = attrs;

    PROCESS_INFORMATION pi{};
    std::wstring mutable_cmd = cmdline;
    const BOOL ok = CreateProcessW(exe.c_str(), mutable_cmd.data(), nullptr, nullptr, TRUE,
                                   EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                   nullptr, nullptr, &si.StartupInfo, &pi);
    if (ok == 0) {
        return std::unexpected("es-extract: CreateProcessW failed");
    }
    Handle proc(pi.hProcess);
    Handle thr(pi.hThread);

    if (AssignProcessToJobObject(job.h, proc.h) == 0) {
        TerminateProcess(proc.h, 1);
        return std::unexpected("es-extract: AssignProcessToJobObject failed");
    }
    ResumeThread(thr.h);

    // Zamykamy końce zapisu po naszej stronie, żeby ReadFile dostał EOF po końcu procesu.
    CloseHandle(h_out_w.h);
    h_out_w.h = nullptr;
    CloseHandle(h_err_w.h);
    h_err_w.h = nullptr;

    // Odczyt stdout/stderr współbieżnie, żeby proces potomny nie zakleszczył się na pełnym buforze potoku.
    RunOutput res;
    const auto drain = [](HANDLE h, std::string& dst) {
        std::array<char, 4096> buf{};
        DWORD got = 0;
        while (ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) != 0 && got > 0) {
            if (dst.size() < std::size_t{16} * 1024U * 1024U) {
                dst.append(buf.data(), got);
            }
        }
    };
    std::thread t_out(drain, h_out_r.h, std::ref(res.stdout_text));
    std::thread t_err(drain, h_err_r.h, std::ref(res.stderr_text));

    const DWORD wait_ms = static_cast<DWORD>(std::max<std::int64_t>(1, timeout.count()));
    const DWORD wr = WaitForSingleObject(proc.h, wait_ms);
    if (wr == WAIT_TIMEOUT) {
        TerminateJobObject(job.h, 1);
        t_out.join();
        t_err.join();
        return std::unexpected("es-extract: przekroczono limit czasu");
    }

    DWORD code = 1;
    GetExitCodeProcess(proc.h, &code);
    res.exit_code = code;
    t_out.join();
    t_err.join();
    return res;
}
#else
std::expected<RunOutput, std::string> run_isolated(const fs::path& /*exe*/, const std::wstring& /*cmdline*/,
                                                   std::chrono::milliseconds /*timeout*/) {
    return std::unexpected("rozpakowywanie archiwów nie działa jeszcze na tym urządzeniu");
}
#endif

}  // namespace

std::expected<std::vector<ArchiveEntry>, std::string> ArchiveExtractor::list(
    const fs::path& archive_path, std::chrono::milliseconds timeout) const {
    const std::wstring cmd = common::quote_argv({exe_.wstring(), L"list", archive_path.wstring()});
    auto run = run_isolated(exe_, cmd, timeout);
    if (!run) {
        return std::unexpected(std::move(run.error()));
    }
    if (run->exit_code != 0) {
        return std::unexpected(run->stderr_text.empty() ? "es-extract list failed" : run->stderr_text);
    }
    boost::system::error_code ec;
    const json::value doc = json::parse(run->stdout_text, ec);
    if (ec || !doc.is_array()) {
        return std::unexpected("es-extract list: nieprawidłowy JSON");
    }
    std::vector<ArchiveEntry> out;
    for (const json::value& item : doc.as_array()) {
        if (!item.is_object()) {
            continue;
        }
        const auto& o = item.as_object();
        ArchiveEntry e;
        if (const auto* p = o.if_contains("path"); p != nullptr && p->is_string()) {
            e.path = std::string(p->as_string());
        }
        if (const auto* s = o.if_contains("size"); s != nullptr && s->is_int64() && s->as_int64() >= 0) {
            e.size = static_cast<std::uint64_t>(s->as_int64());
        }
        if (const auto* d = o.if_contains("is_dir"); d != nullptr && d->is_bool()) {
            e.is_dir = d->as_bool();
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::expected<ExtractStats, std::string> ArchiveExtractor::extract(const fs::path& archive_path,
                                                                   const fs::path& dest_dir,
                                                                   const ExtractLimits& limits) const {
    const std::wstring cmd = common::quote_argv(
        {exe_.wstring(), L"extract", archive_path.wstring(), dest_dir.wstring(), L"--max-bytes",
         std::to_wstring(limits.max_bytes), L"--max-files", std::to_wstring(limits.max_files), L"--max-ratio",
         std::to_wstring(limits.max_ratio)});
    auto run = run_isolated(exe_, cmd, limits.timeout);
    if (!run) {
        return std::unexpected(std::move(run.error()));
    }
    if (run->exit_code != 0) {
        return std::unexpected(run->stderr_text.empty() ? "es-extract extract failed" : run->stderr_text);
    }
    boost::system::error_code ec;
    const json::value doc = json::parse(run->stdout_text, ec);
    if (ec || !doc.is_object()) {
        return std::unexpected("es-extract extract: nieprawidłowy JSON");
    }
    ExtractStats st;
    const auto& o = doc.as_object();
    if (const auto* f = o.if_contains("files"); f != nullptr && f->is_uint64()) {
        st.files = f->as_uint64();
    } else if (f != nullptr && f->is_int64() && f->as_int64() >= 0) {
        st.files = static_cast<std::uint64_t>(f->as_int64());
    }
    if (const auto* b = o.if_contains("bytes"); b != nullptr && b->is_uint64()) {
        st.bytes = b->as_uint64();
    } else if (b != nullptr && b->is_int64() && b->as_int64() >= 0) {
        st.bytes = static_cast<std::uint64_t>(b->as_int64());
    }
    return st;
}

}  // namespace es::archive
