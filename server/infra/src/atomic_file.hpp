#pragma once

// Wewnętrzny zapis atomowy pliku `es_srv_infra` (sejf, certyfikat, grafiki): plik tymczasowy o losowej nazwie
// w tym samym katalogu, tworzony tylko jako nowy, `FlushFileBuffers`, potem `MoveFileExW` z zastąpieniem
// i zapisem przez pamięć podręczną. Przerwanie przed podmianą zostawia poprzedni plik i nie zostawia pliku
// tymczasowego.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>

namespace es::srv::infra::detail {

enum class AtomicWrite { ok, create_failed, write_failed, interrupted, replace_failed };

// `before_replace` (testy) jest wołane po zapisie, przed podmianą; wyjątek przerywa zapis.
[[nodiscard]] AtomicWrite write_file_atomic(const std::filesystem::path& file,
                                            std::span<const std::uint8_t> bytes,
                                            const std::function<void()>& before_replace = {});

}  // namespace es::srv::infra::detail
