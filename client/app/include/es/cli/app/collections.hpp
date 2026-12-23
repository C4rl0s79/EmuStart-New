#pragma once

// Kolekcje gracza (7-7b): kopia `/me/collections` w bazie klienta. Zmiana działa bez połączenia i czeka
// (`pending`) na najbliższą synchronizację.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/db/sqlite.hpp"

#include <string>
#include <vector>

namespace es::cli::app {

// Wszystkie wpisy, w których gra należy do kolekcji.
[[nodiscard]] ClientResult<std::vector<api::CollectionEntry>> load_collections(db::Database& db);
[[nodiscard]] ClientResult<void> set_collection(db::Database& db, const api::CollectionEntry& entry);
// Własne zmiany na serwer, potem zmiany z innych urządzeń. true = coś przyszło.
[[nodiscard]] ClientResult<bool> sync_collections(Session& session, db::Database& db);

}  // namespace es::cli::app
