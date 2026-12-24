#pragma once

#include <string>
#include <vector>

namespace es::common {

// Wiersz poleceń, który `CommandLineToArgvW` rozbije dokładnie na `args`.
[[nodiscard]] std::wstring quote_argv(const std::vector<std::wstring>& args);

}  // namespace es::common
