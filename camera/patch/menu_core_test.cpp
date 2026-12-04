// menu_core_test.cpp - the menu model's key handling, for the attach row's tests.
//
// The game has this already, in the menu's own menu_core.cpp. This is the part of it the
// tests stand on: the same rules for a switch (Select flips it and calls onToggle), and
// a render pass, so a test can look at the row through the same path a player does.
// It is not linked into the game build.

#include "menu_core.h"

#include <cstdio>

namespace tw {

bool Menu::handleKey(Key key) {
    if (key == Key::Toggle) {
        toggleVisible();
        return true;
    }
    if (!visible_ || items_.empty()) return false;

    switch (key) {
    case Key::Up:
        selected_ = (selected_ == 0) ? items_.size() - 1 : selected_ - 1;
        return true;
    case Key::Down:
        selected_ = (selected_ + 1) % items_.size();
        return true;
    case Key::Left:
    case Key::Right:
        return true;
    case Key::Select: {
        MenuItem &it = items_[selected_];
        if (it.kind == ItemKind::Toggle) {
            it.toggled = !it.toggled;
            if (it.onToggle) it.onToggle(it.toggled);
        } else if (it.kind == ItemKind::Action) {
            if (it.onAction) it.onAction();
        }
        return true;
    }
    case Key::Back:
        visible_ = false;
        return true;
    default:
        return false;
    }
}

std::vector<std::string> Menu::renderLines() const {
    std::vector<std::string> lines;
    if (!visible_) return lines;
    lines.push_back("Triad Wars Debug Menu");
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const MenuItem &it = items_[i];
        char buf[512];
        const char *prefix = (i == selected_) ? "> " : "  ";
        if (it.kind == ItemKind::Toggle) {
            std::snprintf(buf, sizeof buf, "%s%s [%s]", prefix, it.label.c_str(),
                          it.toggled ? "ON" : "OFF");
        } else {
            std::snprintf(buf, sizeof buf, "%s%s", prefix, it.label.c_str());
        }
        lines.emplace_back(buf);
    }
    if (!status_.empty()) lines.push_back("Status: " + status_);
    return lines;
}

}  // namespace tw
