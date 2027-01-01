#include "es/cli/app/vault_sync.hpp"

#include "es/cli/app/achievements.hpp"
#include "es/crypto/base64.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <charconv>
#include <format>
#include <set>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;

constexpr const char* kState = "vault.state";
constexpr const char* kRetired = "vault.retired";
constexpr const char* kOwner = "vault.owner";
constexpr std::size_t kRetiredMax = 32;
constexpr const char* kPath = "/api/v1/me/secret-vault";
constexpr int kTries = 4;  // zapis z innego komputera w tej samej chwili

std::string_view value_of(const VaultRecords& r, const std::string& name) {
    const auto it = r.find(name);
    return it == r.end() ? std::string_view{} : it->second.reveal();
}

std::unexpected<ClientError> refused(const net::Response& res) {
    return std::unexpected(
        ClientError{ClientErrc::protocol, std::format("serwer odpowiedział {}", res.result_int())});
}

std::unexpected<ClientError> local_error() {
    return std::unexpected(ClientError{ClientErrc::protocol, "nie da się przygotować paczki kluczy"});
}

// Pusty wynik = serwer nie ma paczki.
ClientResult<std::optional<api::SecretVault>> fetch(Session& session) {
    auto res = session.send(net::Request{http::verb::get, kPath, {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() == 404) {
        return std::nullopt;
    }
    if (res->result_int() != 200) {
        return refused(*res);
    }
    auto vault = api::parse_secret_vault(res->body());
    if (!vault) {
        return std::unexpected(ClientError{ClientErrc::protocol, "odpowiedź spoza kontraktu"});
    }
    return std::move(*vault);
}

// `false` = na serwerze jest już inna wersja.
ClientResult<bool> put(Session& session, const api::SecretVault& vault) {
    auto res = session.send(net::Request{http::verb::put, kPath, api::to_json(vault), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() == 404) {
        return std::unexpected(
            ClientError{ClientErrc::protocol, "serwer jest w starszej wersji i nie przechowuje kluczy"});
    }
    if (res->result_int() != 204 && res->result_int() != 409) {
        return refused(*res);
    }
    return res->result_int() == 204;
}

// Pierwszy wiersz; `rest` przechodzi za niego.
std::string_view take_line(std::string_view& rest) {
    const std::size_t end = rest.find('\n');
    const std::string_view line = rest.substr(0, end);
    rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
    return line;
}

std::string kept(std::string_view server, std::string_view user) {
    return std::format("kept:{}:{}:", server, user);
}

bool move_key(storage::SecretStore& keys, const std::string& from, const std::string& to) {
    const auto value = keys.get(from);
    return value && keys.set(to, *value) && keys.erase(from);
}

void retire(VaultState& state, const std::string& vault_id) {
    if (!vault_id.empty() && !std::ranges::contains(state.retired, vault_id)) {
        state.retired.push_back(vault_id);
        if (state.retired.size() > kRetiredMax) {
            state.retired.erase(state.retired.begin());
        }
    }
}

bool save_retired(storage::SecretStore& keys, const VaultState& state) {
    if (state.retired.empty()) {
        return true;
    }
    std::string text = std::format("{}\n{}", state.owner.server_id, state.owner.user_id);
    for (const std::string& id : state.retired) {
        text += '\n';
        text += id;
    }
    return keys.set(kRetired, storage::SecretValue(std::move(text))).has_value();
}

bool same(const VaultRecords& a, const VaultRecords& b) {
    return std::ranges::equal(a, b, [](const auto& x, const auto& y) {
        return x.first == y.first && x.second.reveal() == y.second.reveal();
    });
}

}  // namespace

VaultMerge merge_vault(const VaultRecords* base, const VaultRecords& local, const VaultRecords& remote,
                       const VaultChoices& choices) {
    std::set<std::string> names;
    for (const VaultRecords* r : {base, &local, &remote}) {
        if (r != nullptr) {
            for (const auto& [name, value] : *r) {
                names.insert(name);
            }
        }
    }
    VaultMerge out;
    for (const std::string& name : names) {
        if (name == kDroppedKey) {
            out.records.emplace(name, storage::SecretValue());
            continue;
        }
        const std::string_view l = value_of(local, name);
        const std::string_view r = value_of(remote, name);
        const bool known = base != nullptr && base->contains(name);
        const std::string_view b = known ? value_of(*base, name) : std::string_view{};
        std::string_view take = r;
        if (l != r) {
            const bool only_theirs = known ? l == b : l.empty();
            // Bez wspólnej wersji klucz usunięty gdzie indziej nie wraca sam: decyduje gracz.
            const bool only_mine = known ? r == b : !remote.contains(name);
            if (only_mine) {
                take = l;
            } else if (!only_theirs) {
                if (const auto c = choices.find(name); c == choices.end()) {
                    out.conflicts.push_back(name);
                } else if (c->second) {
                    take = l;
                }
            }
        }
        out.records.emplace(name, storage::SecretValue(std::string(take)));
    }
    return out;
}

std::optional<VaultOwner> keys_owner(const storage::SecretStore& keys) {
    const auto stored = keys.get(kOwner);
    if (!stored) {
        return std::nullopt;
    }
    std::string_view rest = stored->reveal();
    VaultOwner out{std::string(take_line(rest)), 0};
    std::from_chars(rest.data(), rest.data() + rest.size(), out.user_id);
    return out;
}

std::optional<bool> claim_keys(storage::SecretStore& keys, const VaultOwner& owner) {
    const std::string user = std::to_string(owner.user_id);
    bool changed = false;
    const auto before = keys_owner(keys);
    if (before != owner) {
        if (before) {
            const std::string prefix = kept(before->server_id, std::to_string(before->user_id));
            for (const std::string& name : keys.names()) {
                if (vault_allows(name) || name == kState || name == kRetired || name == kRaKey) {
                    if (!move_key(keys, name, prefix + name)) {
                        return std::nullopt;
                    }
                    changed = true;
                }
            }
        }
        if (!keys.set(kOwner, storage::SecretValue(std::format("{}\n{}", owner.server_id, user)))) {
            return std::nullopt;
        }
    }
    // Także po przerwaniu poprzedniej próby.
    const std::string mine = kept(owner.server_id, user);
    for (const std::string& name : keys.names()) {
        if (name.starts_with(mine)) {
            const std::string own = name.substr(mine.size());
            if (!(keys.contains(own) ? keys.erase(name).has_value() : move_key(keys, name, own))) {
                return std::nullopt;
            }
            changed = true;
        }
    }
    return changed;
}

bool drop_unused_keys(storage::SecretStore& keys) {
    bool ok = true;
    for (const std::string& name : keys.names()) {  // także odłożone klucze innych kont (`kept:…`)
        if (name == kDroppedKey || (name.starts_with("kept:") && name.ends_with(kDroppedKey))) {
            ok = keys.erase(name).has_value() && ok;
        }
    }
    return ok;
}

VaultState load_vault(const storage::SecretStore& keys, const VaultOwner& owner) {
    VaultState out;
    out.owner = owner;
    for (const std::string& name : keys.names()) {
        if (vault_allows(name)) {
            out.local.emplace(name, *keys.get(name));
        }
    }
    if (const auto retired = keys.get(kRetired)) {
        std::string_view rest = retired->reveal();
        if (take_line(rest) == owner.server_id && take_line(rest) == std::to_string(owner.user_id)) {
            while (!rest.empty()) {
                out.retired.emplace_back(take_line(rest));
            }
        }
    }
    // Wiersze: serwer, konto, „nowa”, klucz, paczka (może być pusta).
    const auto state = keys.get(kState);
    if (!state) {
        return out;
    }
    std::string_view rest = state->reveal();
    const auto line = [&rest] { return take_line(rest); };
    if (line() != owner.server_id || line() != std::to_string(owner.user_id)) {
        return out;
    }
    const std::string_view mark = line();  // „0” albo „1” i numer zastępowanej paczki
    const auto raw = crypto::base64url_decode(line());
    crypto::SecretKey key;
    if (!raw || raw->size() != key.bytes.size()) {
        return out;
    }
    const storage::SecretValue clear(*raw);
    std::ranges::transform(clear.reveal(), key.bytes.begin(),
                           [](char c) { return static_cast<std::uint8_t>(c); });
    out.key = key;
    if (auto vault = api::parse_secret_vault(rest)) {
        out.base = std::move(*vault);
        out.fresh = mark.starts_with('1');
        out.replaces = mark.substr(std::min<std::size_t>(1, mark.size()));
    }
    return out;
}

bool save_vault(storage::SecretStore& keys, const VaultState& state) {
    if (!state.key || !save_retired(keys, state)) {
        return false;
    }
    return keys
        .set(kState, storage::SecretValue(std::format(
                         "{}\n{}\n{}{}\n{}\n{}", state.owner.server_id, state.owner.user_id,
                         state.fresh ? 1 : 0, state.replaces, crypto::base64url_encode(state.key->bytes),
                         state.base ? api::to_json(*state.base) : std::string())))
        .has_value();
}

bool has_vault(const storage::SecretStore& keys) {
    return keys.contains(kState);
}

bool forget_vault(storage::SecretStore& keys) {
    return !has_vault(keys) || keys.erase(kState).has_value();
}

VaultResult<VaultState> start_vault(VaultState state, std::string_view code) {
    // Usunięte klucze przechodzą do nowej paczki, żeby nie wróciły z komputera, który o tym nie wie.
    VaultRecords records = state.local;
    if (state.base && state.key) {
        if (const auto old = open_vault(state.owner, *state.base, *state.key)) {
            for (const auto& [name, value] : *old) {
                records.try_emplace(name, "");
            }
        }
    }
    auto made = create_vault(state.owner, code, records);
    if (!made) {
        return std::unexpected(made.error());
    }
    if (!state.fresh) {
        state.replaces = state.base ? state.base->vault_id : std::string();
    }
    state.key = made->key;
    state.base = std::move(made->vault);
    state.fresh = true;
    return state;
}

ClientResult<VaultSync> sync_vault(Session& session, const VaultState& state, const VaultChoices& choices) {
    VaultSync out;
    bool fresh = state.fresh;
    for (int i = 0; i < kTries; ++i) {
        auto remote = fetch(session);
        if (!remote) {
            return std::unexpected(std::move(remote.error()));
        }
        if (!*remote && fresh && state.base) {
            const auto sent = put(session, *state.base);
            if (!sent) {
                return std::unexpected(sent.error());
            }
            fresh = false;
            if (!*sent) {
                continue;  // inny komputer założył swoją w tej samej chwili
            }
            *remote = *state.base;
        }
        if (!*remote) {
            out.status = state.key ? VaultStatus::missing : VaultStatus::off;
            return out;
        }
        const api::SecretVault& theirs = **remote;
        if (std::ranges::contains(state.retired, theirs.vault_id)) {
            out.status = VaultStatus::suspicious;
            return out;
        }
        if (!state.key || (state.base && state.base->vault_id != theirs.vault_id)) {
            out.status = VaultStatus::locked;
            return out;
        }
        std::optional<VaultRecords> base;
        if (state.base) {
            auto opened = open_vault(state.owner, *state.base, *state.key);
            if (!opened || theirs.revision < state.base->revision ||
                (theirs.revision == state.base->revision && theirs != *state.base)) {
                out.status = VaultStatus::suspicious;
                return out;
            }
            base = std::move(*opened);
        }
        const auto records = open_vault(state.owner, theirs, *state.key);
        if (!records) {
            // Bez wspólnej wersji to zwykle nowa paczka założona na innym komputerze: potrzebny jej kod.
            out.status = state.base ? VaultStatus::suspicious : VaultStatus::locked;
            return out;
        }
        VaultMerge merged = merge_vault(base ? &*base : nullptr, state.local, *records, choices);
        if (!merged.conflicts.empty()) {
            out.status = VaultStatus::conflict;
            out.conflicts = std::move(merged.conflicts);
            return out;
        }
        api::SecretVault next = theirs;
        if (!same(merged.records, *records)) {
            auto updated = update_vault(state.owner, theirs, *state.key, merged.records);
            if (!updated) {
                if (updated.error() != VaultErrc::too_big) {
                    return local_error();
                }
                out.status = VaultStatus::too_big;
                return out;
            }
            const auto sent = put(session, *updated);
            if (!sent) {
                return std::unexpected(sent.error());
            }
            if (!*sent) {
                continue;
            }
            next = std::move(*updated);
        }
        out.status = VaultStatus::on;
        out.key = state.key;
        out.base = std::move(next);
        out.records = std::move(merged.records);
        return out;
    }
    return std::unexpected(ClientError{ClientErrc::protocol, "klucze zmieniają się na innym komputerze"});
}

ClientResult<VaultSync> join_vault(Session& session, VaultState state, std::string_view code) {
    auto remote = fetch(session);
    if (!remote) {
        return std::unexpected(std::move(remote.error()));
    }
    VaultSync out;
    if (!*remote) {
        return out;
    }
    if (std::ranges::contains(state.retired, (*remote)->vault_id)) {
        out.status = VaultStatus::suspicious;
        return out;
    }
    const auto key = unlock_vault(state.owner, **remote, code);
    if (!key) {
        if (key.error() == VaultErrc::internal) {
            return local_error();
        }
        out.status = key.error() == VaultErrc::bad_code ? VaultStatus::bad_code : VaultStatus::suspicious;
        return out;
    }
    state.key = *key;
    state.base.reset();
    state.fresh = false;
    auto synced = sync_vault(session, state);
    if (synced && synced->status == VaultStatus::conflict) {
        synced->key = *key;  // kod był dobry: przy wyborze nie trzeba go wpisywać drugi raz
    }
    return synced;
}

ClientResult<VaultSync> join_vault_with_transfer(Session& session, VaultState state,
                                                 const crypto::SecretKey& pairing_key,
                                                 const api::VaultBox& transfer) {
    const auto key = open_vault_transfer(state.owner, pairing_key, transfer);
    if (!key) {
        VaultSync out;
        out.status = VaultStatus::suspicious;
        return out;
    }
    state.key = *key;
    state.base.reset();
    state.fresh = false;
    auto synced = sync_vault(session, state);
    if (synced && synced->status == VaultStatus::conflict) {
        synced->key = *key;
    }
    return synced;
}

ClientResult<VaultSync> renew_vault_code(Session& session, const VaultState& state, std::string_view code) {
    auto synced = sync_vault(session, state);
    if (!synced || synced->status != VaultStatus::on) {
        return synced;
    }
    auto next = change_code(state.owner, *synced->base, *synced->key, code);
    if (!next) {
        return local_error();
    }
    const auto sent = put(session, *next);
    if (!sent) {
        return std::unexpected(sent.error());
    }
    if (!*sent) {
        return std::unexpected(
            ClientError{ClientErrc::protocol, "klucze zmieniły się właśnie na innym komputerze"});
    }
    synced->base = std::move(*next);
    return synced;
}

ClientResult<VaultStatus> delete_vault(Session& session, const std::string& password) {
    const auto remote = fetch(session);
    if (!remote) {
        return std::unexpected(remote.error());
    }
    if (!*remote) {
        return VaultStatus::off;
    }
    auto res = session.send(net::Request{http::verb::post, std::string(kPath) + "/reset",
                                         api::to_json(api::SecretVaultReset{password, (*remote)->vault_id}),
                                         std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    switch (res->result_int()) {
        case 204:
            return VaultStatus::off;
        case 403:
        case 422:  // za krótkie na hasło konta
            return VaultStatus::bad_password;
        case 429:
            return std::unexpected(
                ClientError{ClientErrc::protocol, "za dużo prób, spróbuj ponownie za kilka minut"});
        default:
            return refused(*res);
    }
}

std::optional<bool> apply_vault(storage::SecretStore& keys, const VaultState& before,
                                const VaultSync& result) {
    bool changed = false;
    if (result.status == VaultStatus::on) {
        // Najpierw klucze, potem wspólna wersja: po przerwaniu różnica zniknie przy następnym uzgodnieniu.
        for (const auto& [name, value] : result.records) {
            const auto now = keys.get(name);
            const std::string_view current = now ? now->reveal() : std::string_view{};
            if (current != value_of(before.local, name) || current == value.reveal()) {
                continue;
            }
            if (!(value.empty() ? keys.erase(name) : keys.set(name, value))) {
                return std::nullopt;
            }
            changed = true;
        }
    }
    if (result.key) {
        VaultState next = before;
        next.key = result.key;
        next.base = result.base;
        next.fresh = false;
        next.replaces.clear();
        if (before.fresh && result.status == VaultStatus::on) {
            retire(next, before.replaces);
        }
        if (!save_vault(keys, next)) {
            return std::nullopt;
        }
    } else if (result.status == VaultStatus::locked && before.key) {
        // Na serwerze jest inna paczka: stary klucz jej nie otworzy.
        VaultState old = before;
        if (!old.fresh) {  // niewysłanej serwer nigdy nie miał
            retire(old, old.base ? old.base->vault_id : std::string());
        }
        if (!save_retired(keys, old) || !forget_vault(keys)) {
            return std::nullopt;
        }
    }
    return changed;
}

namespace {
constexpr const char* kTransfer = "vault.transfer";
}  // namespace

bool save_pending_transfer(storage::SecretStore& keys, const VaultOwner& owner,
                           const PendingVaultTransfer& transfer) {
    return keys
        .set(kTransfer, storage::SecretValue(std::format("{}\n{}\n{}\n{}", owner.server_id, owner.user_id,
                                                         crypto::base64url_encode(transfer.pairing_key.bytes),
                                                         api::to_json(transfer.box))))
        .has_value();
}

std::optional<PendingVaultTransfer> load_pending_transfer(const storage::SecretStore& keys,
                                                          const VaultOwner& owner) {
    const auto saved = keys.get(kTransfer);
    if (!saved) {
        return std::nullopt;
    }
    std::string_view rest = saved->reveal();
    const auto line = [&rest] { return take_line(rest); };
    if (line() != owner.server_id || line() != std::to_string(owner.user_id)) {
        return std::nullopt;
    }
    const auto raw = crypto::base64url_decode(line());
    crypto::SecretKey key;
    if (!raw || raw->size() != key.bytes.size()) {
        return std::nullopt;
    }
    const storage::SecretValue clear(*raw);
    std::ranges::transform(clear.reveal(), key.bytes.begin(),
                           [](char c) { return static_cast<std::uint8_t>(c); });
    const auto box = api::parse_vault_box(rest);
    if (!box) {
        return std::nullopt;
    }
    return PendingVaultTransfer{key, *box};
}

bool clear_pending_transfer(storage::SecretStore& keys) {
    return keys.erase(kTransfer).has_value();
}

ClientResult<VaultSync> relay_vault_keys(Session& session, VaultState state,
                                         std::optional<crypto::X25519Keypair>& pending_kp,
                                         const VaultChoices& choices) {
    auto synced = sync_vault(session, state, choices);
    if (!synced) {
        return synced;
    }
    if (synced->status == VaultStatus::on && synced->key) {
        pending_kp.reset();
        const auto reqs =
            session.send(net::Request{http::verb::get, std::string(kPath) + "/requests", {}, std::nullopt},
                         Session::Busy::yield);
        if (reqs && reqs->result_int() == 200) {
            if (const auto list = api::parse_vault_key_request_list(reqs->body())) {
                for (const api::VaultKeyRequestItem& item : list->items) {
                    if (const auto grant =
                            seal_vault_grant(state.owner, item.device_id, item.public_key, *synced->key)) {
                        [[maybe_unused]] const auto sent = session.send(
                            net::Request{http::verb::put, std::format("{}/grants/{}", kPath, item.device_id),
                                         api::to_json(*grant), std::nullopt},
                            Session::Busy::yield);
                    }
                }
            }
        }
        return synced;
    }
    if (synced->status != VaultStatus::locked) {
        pending_kp.reset();
        return synced;
    }
    if (pending_kp) {
        const auto got =
            session.send(net::Request{http::verb::get, std::string(kPath) + "/grant", {}, std::nullopt},
                         Session::Busy::yield);
        if (got && got->result_int() == 200) {
            if (const auto grant = api::parse_vault_key_grant(got->body())) {
                if (const auto key =
                        open_vault_grant(state.owner, session.identity().device_id, *pending_kp, *grant)) {
                    pending_kp.reset();
                    state.key = *key;
                    state.base.reset();
                    state.fresh = false;
                    auto unlocked = sync_vault(session, state, choices);
                    if (unlocked && unlocked->status == VaultStatus::conflict) {
                        unlocked->key = *key;
                    }
                    return unlocked;
                }
            }
            pending_kp.reset();
            return synced;
        }
    }
    if (!pending_kp) {
        if (auto kp = crypto::x25519_keypair()) {
            pending_kp = std::move(*kp);
        }
    }
    if (pending_kp) {
        [[maybe_unused]] const auto sent = session.send(
            net::Request{http::verb::post, std::string(kPath) + "/requests",
                         api::to_json(api::VaultKeyRequest{crypto::base64url_encode(pending_kp->public_key)}),
                         std::nullopt},
            Session::Busy::yield);
    }
    return synced;
}

}  // namespace es::cli::app
