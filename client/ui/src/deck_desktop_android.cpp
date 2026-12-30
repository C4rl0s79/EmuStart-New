// Deck to okna na pulpicie Windows; na Androidzie nie istnieje. Zamiast `deck_desktop.cpp`.

#include "es/ui/deck_desktop.hpp"

#include <QWindow>

namespace es::ui {

bool show_running_client() {
    return false;
}

struct DeckDesktop::Tray {};

DeckDesktop::DeckDesktop(QObject* parent) : QObject(parent) {}
DeckDesktop::~DeckDesktop() = default;

void DeckDesktop::measure() {}

void DeckDesktop::guard(bool /*all*/) {}

void DeckDesktop::pin(QObject* /*window*/) {}

void DeckDesktop::popup(const QVariantList& /*items*/) {}

void DeckDesktop::notice(const QString& /*text*/) {}

void DeckDesktop::setTopmost(bool on) {
    if (std::exchange(topmost_, on) != on) {
        emit topmostChanged();
    }
}

bool DeckDesktop::hovered(QObject* /*window*/, int /*margin*/) const {
    return false;
}

}  // namespace es::ui
