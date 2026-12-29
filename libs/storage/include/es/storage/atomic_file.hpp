#pragma once

// Zapis atomowy pliku (sejf serwera i klienta, certyfikat, grafiki): plik tymczasowy o losowej nazwie
// w tym samym katalogu, tworzony tylko jako nowy, `FlushFileBuffers`, potem `MoveFileExW` z zastąpieniem
// i zapisem przez pamięć podręczną. Przerwanie przed podmianą zostawia poprzedni plik i nie zostawia pliku
// tymczasowego.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>

namespace es::storage {

enum class AtomicWrite { ok, create_failed, write_failed, interrupted, replace_failed };

enum class Durability {
    flushed,  // `FlushFileBuffers` i `MOVEFILE_WRITE_THROUGH`: plik na nośniku, zanim zapis się skończy
    cached,   // 5d-21: bez wymuszeń (pamięć podręczna systemu) — tylko treść sprawdzalna przy odczycie (chunk
              // GOG)
};
// `before_replace` (testy) jest wołane po zapisie, przed podmianą; wyjątek przerywa zapis.
[[nodiscard]] AtomicWrite write_file_atomic(const std::filesystem::path& file,
                                            std::span<const std::uint8_t> bytes,
                                            const std::function<void()>& before_replace = {},
                                            Durability durability = Durability::flushed);

// Treść gotowego pliku na nośniku, zanim zastąpi poprzedni albo stanie się jego jedyną kopią (zanik prądu).
// Pliku tylko do odczytu nie da się tak otworzyć; zostaje wtedy zwykły zapis systemu.
[[nodiscard]] bool flush_file(const std::filesystem::path& file);

}  // namespace es::storage
