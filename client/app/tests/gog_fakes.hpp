#pragma once

// Atrapa rejestru dla testów finalizacji GOG (ADR 0010): wartości w pamięci, bez prawdziwego rejestru.
#include "es/cli/app/gog_finalizer.hpp"

#include <map>
#include <string>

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
};

}  // namespace es_cli_test
