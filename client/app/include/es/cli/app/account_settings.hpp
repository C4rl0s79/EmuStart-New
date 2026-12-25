#pragma once

// Ustawienia gracza wspólne dla jego urządzeń (6d-2): `/me/settings`. Zmiana działa bez połączenia i czeka na
// wysłanie w `setting_pending`. Poza listą zostają ustawienia zależne od ekranu i komputera.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/db/sqlite.hpp"

#include <functional>
#include <string>
#include <string_view>

namespace es::cli::app {

// Gracz łączy się z innym kontem: niewysłane sesje i ustawienia poprzedniego nie mogą na nie trafić.
[[nodiscard]] ClientResult<void> forget_account(db::Database& db);

[[nodiscard]] bool shared_setting(std::string_view key);
// Zapisuje ustawienie; wspólne czeka na wysłanie.
[[nodiscard]] ClientResult<void> save_setting(db::Database& db, const std::string& key,
                                              const std::string& value);
// Najpierw własne oczekujące zmiany, potem wartości serwera, na końcu to, czego serwer jeszcze nie zna.
// `valid` odrzuca wartość z serwera, której ten program nie rozumie. true = coś się tutaj zmieniło.
[[nodiscard]] ClientResult<bool> sync_settings(
    Session& session, db::Database& db,
    const std::function<bool(const std::string& key, const std::string& value)>& valid);

}  // namespace es::cli::app
