#include "es/ui/problem_log.hpp"

#include <QRegularExpression>

#include <deque>
#include <mutex>
#include <utility>

namespace es::ui {

namespace {

struct Log {
    std::mutex mu;
    std::deque<std::pair<QString, QString>> items;
};

Log& log() {
    static Log l;
    return l;
}

}  // namespace

void remember_problem(const QString& text, const QString& details) {
    Log& l = log();
    const std::scoped_lock lock(l.mu);
    std::erase_if(l.items, [&](const auto& i) { return i.first == text; });
    l.items.emplace_back(text, details);
    if (l.items.size() > 50) {
        l.items.pop_front();
    }
}

QString problem_details(const QString& text) {
    Log& l = log();
    const std::scoped_lock lock(l.mu);
    for (const auto& [known, details] : l.items) {
        if (known == text) {
            return details;
        }
    }
    return {};
}

QString redacted(QString text) {
    static const QRegularExpression link(QStringLiteral(R"(esn-enroll:\S+)"));
    static const QRegularExpression named(
        QStringLiteral(
            R"(\b(password|passwd|haslo|hasło|token|secret|api_?key|key|authorization|bearer)\b(["']?\s*[:=]\s*|\s+)["']?(?:bearer\s+)?[^\s"'&,;]+)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression token(QStringLiteral(R"(\bes[a-z]_[A-Za-z0-9_\-]{6,})"));
    static const QRegularExpression lengthy(QStringLiteral(R"([A-Za-z0-9_\-]{40,})"));
    static const QRegularExpression user(QStringLiteral(R"(([\\/]Users[\\/])[^\\/"'\r\n]+)"),
                                         QRegularExpression::CaseInsensitiveOption);
    text.replace(link, QStringLiteral("esn-enroll:…"));
    text.replace(named, QStringLiteral("\\1=…"));
    text.replace(token, QStringLiteral("…"));
    text.replace(lengthy, QStringLiteral("…"));
    text.replace(user, QStringLiteral("\\1…"));
    return text;
}

}  // namespace es::ui
