#include "es/cli/app/vault_sync.hpp"

#include "es/crypto/base64.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <format>
#include <set>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;

constexpr const char* kState = "vault.state";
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

VaultState load_vault(const storage::SecretStore& keys, const VaultOwner& owner) {
    VaultState out;
    out.owner = owner;
    for (const std::string& name : keys.names()) {
        if (vault_allows(name)) {
            out.local.emplace(name, *keys.get(name));
        }
    }
    // Wiersze: serwer, konto, „nowa”, klucz, paczka (może być pusta).
    const auto state = keys.get(kState);
    if (!state) {
        return out;
    }
    std::string_view rest = state->reveal();
    const auto line = [&rest] {
        const std::size_t end = rest.find('\n');
        const std::string_view l = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        return l;
    };
    if (line() != owner.server_id || line() != std::to_string(owner.user_id)) {
        return out;
    }
    const bool fresh = line() == "1";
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
        out.fresh = fresh;
    }
    return out;
}

bool save_vault(storage::SecretStore& keys, const VaultState& state) {
    if (!state.key) {
        return false;
    }
    return keys
        .set(kState, storage::SecretValue(
                         std::format("{}\n{}\n{}\n{}\n{}", state.owner.server_id, state.owner.user_id,
                                     state.fresh ? 1 : 0, crypto::base64url_encode(state.key->bytes),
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
    auto made = create_vault(state.owner, code, state.local);
    if (!made) {
        return std::unexpected(made.error());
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
            out.status = VaultStatus::suspicious;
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
        VaultState next{before.owner, result.key, result.base, false, {}};
        if (!save_vault(keys, next)) {
            return std::nullopt;
        }
    } else if (result.status == VaultStatus::locked && before.key && !forget_vault(keys)) {
        return std::nullopt;  // na serwerze jest inna paczka: stary klucz jej nie otworzy
    }
    return changed;
}

}  // namespace es::cli::app
