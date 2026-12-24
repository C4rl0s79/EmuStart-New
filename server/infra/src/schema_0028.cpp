// Migracja 0028 (6c-1): zapisy gier. `save_versions.id` rośnie na cały serwer, więc jest numerem wersji
// paczki. Kawałki należą do konta: inne konto nie dowie się, że serwer już je ma.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0028_script() {
    return "CREATE TABLE save_versions(id INTEGER PRIMARY KEY AUTOINCREMENT, user_id INTEGER NOT NULL "
           "REFERENCES users(id) ON DELETE CASCADE, game TEXT NOT NULL, family TEXT NOT NULL, core TEXT NOT "
           "NULL, slot INTEGER NOT NULL, kind TEXT NOT NULL, device_id INTEGER REFERENCES devices(id) ON "
           "DELETE SET NULL, saved_at INTEGER NOT NULL, file_count INTEGER NOT NULL, size INTEGER NOT NULL, "
           "files_json TEXT NOT NULL);\n"
           "CREATE INDEX save_versions_bundle ON save_versions(user_id, game, family, core, slot, kind, "
           "id);\n"
           "CREATE INDEX save_versions_device ON save_versions(device_id);\n"
           "CREATE TABLE save_chunks(user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE, sha256 "
           "TEXT NOT NULL, size INTEGER NOT NULL, used_at INTEGER NOT NULL, PRIMARY KEY(user_id, sha256)) "
           "WITHOUT ROWID;\n"
           "CREATE TABLE save_refs(version_id INTEGER NOT NULL REFERENCES save_versions(id) ON DELETE "
           "CASCADE, "
           "user_id INTEGER NOT NULL, sha256 TEXT NOT NULL, PRIMARY KEY(version_id, sha256)) WITHOUT ROWID;\n"
           "CREATE INDEX save_refs_chunk ON save_refs(user_id, sha256);\n";
}

}  // namespace es::srv::infra
