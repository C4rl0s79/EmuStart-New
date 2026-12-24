#include "es/common/cmdline.hpp"

#include <cstddef>

namespace es::common {

namespace {

void quote_one(std::wstring& out, const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        out += arg;
        return;
    }
    out += L'"';
    std::size_t slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        // Ukośniki przed cudzysłowem są podwajane, sam cudzysłów poprzedzony ukośnikiem.
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');  // przed zamykającym cudzysłowem
    out += L'"';
}

}  // namespace

std::wstring quote_argv(const std::vector<std::wstring>& args) {
    std::wstring out;
    for (const std::wstring& a : args) {
        if (!out.empty()) {
            out += L' ';
        }
        quote_one(out, a);
    }
    return out;
}

}  // namespace es::common
