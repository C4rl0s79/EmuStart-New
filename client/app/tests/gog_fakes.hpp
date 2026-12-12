#pragma once

// Atrapa rejestru dla testów finalizacji GOG (ADR 0010): wartości w pamięci, bez prawdziwego rejestru.
#include "es/cli/app/gog_finalizer.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace es_cli_test {

struct FakeRegistry final : es::cli::app::RegistryAccess {
    std::map<std::string, es::cli::app::RegValue> values;  // klucz: gałąź|klucz|nazwa
    static std::string id(const es::cli::app::RegValue& v) {
        return std::string(v.hive == es::cli::app::RegHive::hklm ? "hklm|" : "hkcu|") + v.subkey + "|" +
               v.name;
    }
    std::optional<es::cli::app::RegValue> read(const es::cli::app::RegValue& where) override {
        const auto it = values.find(id(where));
        return it == values.end() ? std::nullopt : std::optional(it->second);
    }
    bool write_user(const es::cli::app::RegValue& v) override {
        values[id(v)] = v;
        return true;
    }
    bool remove_user(const es::cli::app::RegValue& where) override {
        values.erase(id(where));
        return true;
    }
    // Klucz istnieje, gdy ma wartość (widoki HKLM nie są rozróżniane).
    bool key_exists(const es::cli::app::RegValue& where) override {
        const std::string prefix = id({where.hive, where.subkey, ""});
        return std::ranges::any_of(values, [&](const auto& kv) { return kv.first.starts_with(prefix); });
    }
    bool remove_user_key(const std::string& subkey) override {
        removed_keys.push_back(subkey);
        std::erase_if(values, [&](const auto& kv) { return kv.first.starts_with("hkcu|" + subkey + "|"); });
        return true;
    }
    std::vector<std::string> removed_keys;
};

}  // namespace es_cli_test
