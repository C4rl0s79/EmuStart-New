// Ciche odświeżenia sekcji panelu (8-110): najwyżej jedno w drodze, następne prośby łączą się w jedną.
#pragma once

#include <map>
#include <string>

namespace es::admin {

class RefreshGate {
public:
    // true = wysłać teraz. `again` = sekcja zmieniła się w trakcie: po powrocie odświeżyć jeszcze raz.
    [[nodiscard]] bool start(const std::string& section, bool again) {
        const auto [it, fresh] = busy_.try_emplace(section, false);
        if (!fresh) {
            it->second = it->second || again;
        }
        return fresh;
    }
    // Odpowiedź wróciła; true = wysłać jeszcze raz.
    [[nodiscard]] bool done(const std::string& section) {
        const auto it = busy_.find(section);
        const bool again = it != busy_.end() && it->second;
        if (it != busy_.end()) {
            busy_.erase(it);
        }
        return again;
    }

private:
    std::map<std::string, bool> busy_;  // sekcja w drodze → czy powtórzyć
};

}  // namespace es::admin
