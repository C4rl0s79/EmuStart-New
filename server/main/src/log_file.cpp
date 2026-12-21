#include "es/srv/main/log_file.hpp"

#include "es/common/path.hpp"

#include <array>
#include <ctime>
#include <system_error>
#include <utility>

namespace es::srv::main {
namespace {

// Czas lokalny w formacie `strftime`.
std::string local_text(std::chrono::system_clock::time_point at, const char* format) {
    const std::time_t t = std::chrono::system_clock::to_time_t(at);
    std::tm tm{};
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) {
        return "?";
    }
#else
    if (localtime_r(&t, &tm) == nullptr) {
        return "?";
    }
#endif
    std::array<char, 32> buf{};
    const std::size_t n = std::strftime(buf.data(), buf.size(), format, &tm);
    return {buf.data(), n};
}

}  // namespace

LogTee::LogTee(std::ostream& stream, std::filesystem::path dir, Clock now)
    : stream_(&stream), console_(stream.rdbuf()), dir_(std::move(dir)), now_(std::move(now)) {
    open(now_());
    stream_->rdbuf(this);
}

LogTee::~LogTee() {
    stream_->rdbuf(console_);
}

std::string LogTee::file_name(std::chrono::system_clock::time_point at) {
    return "es-server_" + local_text(at, "%Y-%m-%d_%H-%M-%S") + ".log";
}

std::filesystem::path LogTee::file() const {
    const std::scoped_lock lock(mu_);
    return file_;
}

void LogTee::open(std::chrono::system_clock::time_point at) {
    out_.close();
    file_.clear();
    opened_ = at;
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    const std::filesystem::path path = dir_ / file_name(at);
    out_.open(path, std::ios::binary | std::ios::app);  // drugi start w tej samej sekundzie: ten sam plik
    if (out_) {
        file_ = path;
        return;
    }
    if (!warned_ && console_ != nullptr) {
        warned_ = true;
        const std::string msg =
            "es-server: log w pliku wyłączony — nie można otworzyć " + es::common::utf8_of(path) + "\n";
        console_->sputn(msg.data(), static_cast<std::streamsize>(msg.size()));
    }
}

void LogTee::to_file(std::string_view s) {
    while (!s.empty()) {
        if (line_start_) {
            const auto now = now_();
            if (now - opened_ >= kRotate) {
                open(now);
            }
            if (out_) {
                out_ << local_text(now, "%Y-%m-%d %H:%M:%S") << ' ';
            }
            line_start_ = false;
        }
        const std::size_t nl = s.find('\n');
        const std::string_view part = s.substr(0, nl == std::string_view::npos ? s.size() : nl + 1);
        if (out_) {
            out_.write(part.data(), static_cast<std::streamsize>(part.size()));
        }
        if (nl != std::string_view::npos) {
            line_start_ = true;
            if (out_) {
                out_.flush();  // każda linia od razu na dysku: log czytany w trakcie pracy serwera
            }
        }
        s.remove_prefix(part.size());
    }
}

void LogTee::note(std::string_view line) {
    const std::scoped_lock lock(mu_);
    if (!line_start_) {
        to_file("\n");
    }
    to_file(line);
    if (line.empty() || line.back() != '\n') {
        to_file("\n");
    }
}

LogTee::int_type LogTee::overflow(int_type ch) {
    if (traits_type::eq_int_type(ch, traits_type::eof())) {
        return traits_type::not_eof(ch);
    }
    const char c = traits_type::to_char_type(ch);
    return xsputn(&c, 1) == 1 ? ch : traits_type::eof();
}

std::streamsize LogTee::xsputn(const char* s, std::streamsize n) {
    const std::scoped_lock lock(mu_);
    const std::streamsize written = console_ != nullptr ? console_->sputn(s, n) : n;
    to_file({s, static_cast<std::size_t>(n)});
    return written;
}

int LogTee::sync() {
    const std::scoped_lock lock(mu_);
    if (out_) {
        out_.flush();
    }
    return console_ != nullptr ? console_->pubsync() : 0;
}

}  // namespace es::srv::main
