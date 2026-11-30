#pragma once

#include <string>
#include <string_view>

namespace es::common {

inline constexpr std::string_view kRedactedMarker = "[REDACTED]";

// Jedyna droga tekstu do logów (THREAT-MODEL R2-06, T-45, T-83): każdy komunikat, URL, nagłówek i tekst
// wyjątku musi przejść przez `redact`, zanim trafi do dziennika. Zastępuje wartość znacznikiem `[REDACTED]`:
//   - nagłówki Authorization, Proxy-Authorization, Cookie, Set-Cookie (do końca wiersza);
//   - wartości kluczy (`klucz=wartość`, `"klucz": "wartość"`): code, token, access_token, refresh_token,
//     device_token, client_secret, poll_secret, key, api_key, signature, sig, hdnea, secure_link, password,
//     passwd, pwd, secret oraz każdy klucz kończący się na `_token`, `_secret`, `_key`, `_password`
//     (także z `-` zamiast `_`);
//   - po `password=` (i pokrewnych) wszystko do `&` lub końca wiersza, bo hasło może zawierać spacje;
//   - hasło w adresie (`schemat://użytkownik:hasło@host`);
//   - `Bearer <token>`, `Basic <token>` oraz tokeny w formacie `esa_…` i `esd_…`.
// Funkcja jest celowo zachowawcza: woli zredagować za dużo niż ujawnić sekret. Nie zmienia długości
// przetwarzanych wierszy poza zastąpieniem wartości.
[[nodiscard]] std::string redact(std::string_view text);

}  // namespace es::common
