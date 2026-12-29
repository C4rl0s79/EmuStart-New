#include "es/srv/emu/emu_check.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/release_verifier.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <system_error>
#include <vector>

namespace es::srv::emu {
namespace {

net::PublicRequest get_request(std::string url, bool head = false) {
    net::PublicRequest r;
    r.method = head ? boost::beast::http::verb::head : boost::beast::http::verb::get;
    r.url = std::move(url);
    r.headers.emplace_back("Accept", "application/vnd.github+json");
    return r;
}

// Nazwa katalogu bez znaków spoza [a-z0-9._-@] (wersja i id pochodzą z odpowiedzi wydawcy).
std::string safe_name(std::string_view s) {
    std::string out;
    for (const char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '-' || c == '_' || c == '@';
        out.push_back(ok ? c : '_');
    }
    return out.empty() || out == "." || out == ".." ? std::string("_") : out;
}

// Ostatnie znane wydanie emulatora w kanale (dowolny stan poza odrzuconym); pusta wersja = brak.
struct Known {
    std::int64_t id = 0;
    std::string version;
    bool pending = false;
    bool packaged = false;
};

std::expected<Known, std::string> known_release(db::Database& db, const std::string& emulator_id,
                                                api::ReleaseChannel channel) {
    auto s = db.prepare(
        "SELECT id, version, state = 'pending_approval', package_version_id IS NOT NULL FROM "
        "emulator_releases WHERE emulator_id = ?1 AND channel = ?2 AND state <> 'rejected' "
        "ORDER BY id DESC LIMIT 1");
    if (!s || !s->bind_text(1, emulator_id) || !s->bind_text(2, api::to_string(channel))) {
        return std::unexpected("baza: wersja emulatora");
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected("baza: " + row.error().message);
    }
    return *row ? Known{s->column_int(0), s->column_text(1), s->column_int(2) != 0, s->column_int(3) != 0}
                : Known{};
}

// Zgoda na skok wersji liczy się od ostatniego zatwierdzonego wydania, nie od czekającego.
std::expected<ReleaseDecision, std::string> decide_release(db::Database& db, const EmulatorDef& def,
                                                           api::ReleaseChannel channel,
                                                           const std::string& version) {
    auto s = db.prepare(
        "SELECT (SELECT version FROM emulator_releases WHERE emulator_id = ?1 AND channel = ?2 AND "
        "state IN ('approved', 'current') ORDER BY id DESC LIMIT 1), "
        "EXISTS(SELECT 1 FROM emulator_releases WHERE emulator_id = ?1 AND channel = ?2)");
    if (!s || !s->bind_text(1, def.id) || !s->bind_text(2, api::to_string(channel))) {
        return std::unexpected("baza: zatwierdzona wersja emulatora");
    }
    auto row = s->step();
    if (!row || !*row) {
        return std::unexpected("baza: zatwierdzona wersja emulatora");
    }
    const std::string approved = s->column_text(0);
    if (approved.empty() && s->column_int(1) != 0) {  // wcześniejsze wydania są, ale żadne nie ma zgody
        return ReleaseDecision{api::EmulatorReleaseState::pending_approval,
                               api::ReleaseHoldReason::manual_policy};
    }
    return evaluate_release(def, approved, version, {}, {});
}

}  // namespace

std::expected<std::string, std::string> fetch_text(const EmuNet& net, const std::string& url) {
    auto res = net.send(get_request(url));
    if (!res) {
        return std::unexpected("sieć: " + res.error().message);
    }
    if (res->result_int() != 200) {
        return std::unexpected("HTTP " + std::to_string(res->result_int()) + " z " + url);
    }
    return res->body();
}

std::expected<crypto::Sha256Digest, std::string> download_file(
    const EmuNet& net, const std::string& url, const std::filesystem::path& target,
    const std::optional<crypto::Sha256Digest>& digest, std::uint64_t max_bytes) {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    std::filesystem::path part = target;
    part += ".part";
    net::PublicRequest req = get_request(url);
    req.headers.clear();  // zasób: bez nagłówka API
    auto res = net.send_to_file(req, part, max_bytes);
    if (!res || res->result_int() != 200) {
        std::filesystem::remove(part, ec);
        return std::unexpected("pobieranie: " +
                               (res ? "HTTP " + std::to_string(res->result_int()) : res.error().message));
    }
    auto sha = app::DbLock::unlocked([&] { return sha256_file(part); });
    if (!sha || (digest && *digest != *sha)) {
        std::filesystem::remove(part, ec);
        return std::unexpected(sha ? "skrót pobranego pliku się nie zgadza" : sha.error());
    }
    std::filesystem::rename(part, target, ec);
    if (ec) {
        return std::unexpected("zapis paczki: " + ec.message());
    }
    return sha;
}

api::ReleaseChannel release_channel(const EmulatorDef& emulator) noexcept {
    return emulator.source_type == api::ReleaseSourceType::buildbot_nightly ? api::ReleaseChannel::nightly
                                                                            : api::ReleaseChannel::stable;
}

std::string core_package_id(std::string_view core) {
    return "core:" + std::string(core) + (core == kCapsimg ? ":stable" : ":nightly");
}

std::string core_waiting_key(std::string_view core) {
    return "emu.core_waiting." + std::string(core);
}

// Nowe wersje rdzenia wchodzą same; `cores.json` może zażądać zgody (ADR 0004).
api::UpdatePolicy core_policy(const EmulatorCatalog& bootstrap, const std::string& name) {
    const auto core = std::ranges::find(bootstrap.cores, name, &CoreDef::name);
    return core != bootstrap.cores.end() ? core->update_policy : api::UpdatePolicy::auto_;
}

std::filesystem::path download_dir(const std::filesystem::path& dir, std::string_view item,
                                   std::string_view version) {
    return version.empty() ? dir / safe_name(item) : dir / safe_name(item) / safe_name(version);
}

std::expected<crypto::Sha256Digest, std::string> sha256_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("brak pobranego pliku");
    }
    crypto::Sha256 h;
    std::vector<char> buf(std::size_t{1} << 20U);  // na stercie: 1 MiB na stosie przepełniał wątek zadań
    while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0) {
        h.update(std::span(reinterpret_cast<const std::uint8_t*>(buf.data()),  // NOLINT(*-reinterpret-cast)
                           static_cast<std::size_t>(in.gcount())));
    }
    return h.finalize();
}

std::expected<std::string, std::string> package_label(db::Database& db, std::string_view package_id) {
    auto s = db.prepare(
        "SELECT v.label FROM packages p JOIN package_versions v ON v.id = p.current_version_id WHERE "
        "p.id = ?1");
    if (!s || !s->bind_text(1, package_id)) {
        return std::unexpected("baza: wersja pakietu");
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected("baza: " + row.error().message);
    }
    return *row ? s->column_text(0) : std::string{};
}

std::expected<LatestRelease, std::string> latest_release(const EmuNet& net, const EmulatorDef* emulator,
                                                         std::string_view core) {
    if (emulator == nullptr && core == kCapsimg) {
        auto text =
            fetch_text(net, "https://api.github.com/repos/" + std::string(kCapsimgRepo) + "/releases/latest");
        if (!text) {
            return std::unexpected(text.error());
        }
        return parse_github_release(*text, R"(Windows_x86-64\.(tar\.xz|zip)$)");
    }
    if (emulator == nullptr || emulator->source_type == api::ReleaseSourceType::buildbot_nightly) {
        const std::string url = buildbot_url(emulator == nullptr ? core : std::string_view{});
        auto res = net.send(get_request(url, true));
        if (!res) {
            return std::unexpected("sieć: " + res.error().message);
        }
        if (res->result_int() != 200) {
            return std::unexpected("HTTP " + std::to_string(res->result_int()) + " z buildbota");
        }
        auto ver = buildbot_version(std::string((*res)[boost::beast::http::field::last_modified]));
        if (!ver) {
            return std::unexpected(ver.error());
        }
        return LatestRelease{*ver, url, url.substr(url.rfind('/') + 1), std::nullopt};
    }
    switch (emulator->source_type) {
        case api::ReleaseSourceType::github_release: {
            auto text =
                fetch_text(net, "https://api.github.com/repos/" + emulator->source_ref + "/releases/latest");
            if (!text) {
                return std::unexpected(text.error());
            }
            return parse_github_release(*text, emulator->asset_regex);
        }
        case api::ReleaseSourceType::dolphin_cdn: {
            auto text =
                fetch_text(net, "https://api.github.com/repos/" + emulator->source_ref + "/tags?per_page=30");
            if (!text) {
                return std::unexpected(text.error());
            }
            return parse_dolphin_tags(*text);
        }
        case api::ReleaseSourceType::eden_page: {
            auto text = fetch_text(net, "https://" + emulator->source_ref);
            if (!text) {
                return std::unexpected(text.error());
            }
            return parse_eden_page(*text, emulator->asset_regex);
        }
        default:
            return std::unexpected("nieobsługiwane źródło " +
                                   std::string(api::to_string(emulator->source_type)));
    }
}

std::expected<EmuCheckResult, std::string> check_item(db::Database& db, const EmulatorCatalog& catalog,
                                                      const EmuNet& net, const std::filesystem::path& dir,
                                                      const NeededItem& item, std::int64_t now_ms,
                                                      bool approved) {
    const auto emu = std::ranges::find(catalog.emulators, item.emulator_id, &EmulatorDef::id);
    const EmulatorDef* def = emu == catalog.emulators.end() ? nullptr : &*emu;
    EmuCheckResult out{def != nullptr ? def->id : "core:" + item.core, {}, {}};
    if (def == nullptr && item.core.empty()) {
        return std::unexpected("nieznany emulator " + item.emulator_id);
    }
    auto latest = latest_release(net, def, item.core);
    if (!latest) {
        return std::unexpected(latest.error());
    }
    out.version = latest->version;
    const std::filesystem::path target =
        download_dir(dir, out.item, latest->version) / safe_name(latest->asset);
    std::error_code ec;
    const bool on_disk = std::filesystem::exists(target, ec);
    if (def == nullptr) {
        auto current = package_label(db, core_package_id(item.core));
        if (!current) {
            return std::unexpected(current.error());
        }
        const bool manual = core_policy(catalog, item.core) == api::UpdatePolicy::manual;
        // Panel pokazuje wersję czekającą na zgodę (7-21).
        const auto waiting = [&](const std::optional<std::string>& version) {
            return !manual ||
                   infra::SettingsStore(db).set_text(core_waiting_key(item.core), version).has_value();
        };
        if (on_disk || *current == latest->version) {
            if (!waiting(std::nullopt)) {
                return std::unexpected("baza: wersja rdzenia do zgody");
            }
            out.outcome = "bez zmian";
            return out;
        }
        // Rdzeń z polityką `manual`: po pierwszej wersji nowa czeka na zgodę (ADR 0017).
        if (!approved && !current->empty() && manual) {
            if (!waiting(latest->version)) {
                return std::unexpected("baza: wersja rdzenia do zgody");
            }
            out.outcome = "nowa wersja czeka na zatwierdzenie";
            return out;
        }
        if (auto sha = download_file(net, latest->url, target, latest->digest); !sha) {
            return std::unexpected(sha.error());
        }
        if (!waiting(std::nullopt)) {
            return std::unexpected("baza: wersja rdzenia do zgody");
        }
        out.outcome = "pobrany";
        return out;
    }
    const api::ReleaseChannel channel = release_channel(*def);
    // Wersja odrzucona albo wycofana przez administratora: bez pobierania w kółko, czekamy na następną.
    auto refused = db.prepare(
        "SELECT 1 FROM emulator_releases WHERE emulator_id = ?1 AND channel = ?2 AND version = ?3 AND "
        "state = 'rejected'");
    if (!refused || !refused->bind_text(1, def->id) || !refused->bind_text(2, api::to_string(channel)) ||
        !refused->bind_text(3, latest->version)) {
        return std::unexpected("baza: odrzucone wydania");
    }
    const auto refused_row = refused->step();
    if (!refused_row) {
        return std::unexpected("baza: " + refused_row.error().message);
    }
    if (*refused_row) {
        out.outcome = "wersja odrzucona, czekam na następną";
        return out;
    }
    auto known = known_release(db, def->id, channel);
    if (!known) {
        return std::unexpected(known.error());
    }
    // Paczki brak, choć wersja jeszcze niespakowana (np. uszkodzona i usunięta) → pobranie od nowa.
    if (known->version == latest->version && (known->packaged || on_disk)) {
        out.outcome = "bez zmian";
        return out;
    }
    if (def->source_type == api::ReleaseSourceType::buildbot_nightly) {  // RetroArch: pliki `info/*.info`
        if (auto info =
                download_file(net, std::string(kRetroarchInfoUrl), target.parent_path() / "info.zip", {});
            !info) {
            return std::unexpected("info.zip: " + info.error());
        }
    }
    auto sha = download_file(net, latest->url, target, latest->digest);
    if (!sha) {
        return std::unexpected(sha.error());
    }
    const bool again = known->version == latest->version;  // ta sama wersja pobrana od nowa: stan zostaje
    auto decision =
        again
            ? std::expected<ReleaseDecision, std::string>(evaluate_release(*def, {}, latest->version, {}, {}))
            : decide_release(db, *def, channel, latest->version);
    if (!decision) {
        return std::unexpected(decision.error());
    }
    ReleaseRecord rec;
    rec.emulator_id = def->id;
    rec.channel = channel;
    rec.version = latest->version;
    rec.source_url = latest->url;
    rec.sha256 = *sha;
    rec.verified_by =
        latest->digest ? api::VerificationMethod::github_digest : api::VerificationMethod::tofu_pinned;
    rec.state = decision->state;
    rec.hold_reason = decision->hold_reason;
    auto id = record_emulator_release(db, rec, now_ms);
    if (!id) {
        return std::unexpected(id.error());
    }
    // Nowsza wersja zastępuje poprzednią, która wciąż czekała na zgodę: jej paczka nie zostaje na dysku.
    if (!again && known->pending) {
        auto old = db.prepare("UPDATE emulator_releases SET state = 'retired' WHERE id = ?1");
        if (!old || !old->bind_int(1, known->id) || !old->step()) {
            return std::unexpected("baza: poprzednie wydanie");
        }
        std::filesystem::remove_all(download_dir(dir, out.item, known->version), ec);
    }
    out.outcome = rec.state == api::EmulatorReleaseState::approved ? "nowe wydanie, zatwierdzone"
                  : rec.state == api::EmulatorReleaseState::rejected
                      ? "odrzucone: ta sama wersja z innym skrótem"
                      : "nowe wydanie, czeka na zatwierdzenie";
    return out;
}

}  // namespace es::srv::emu
