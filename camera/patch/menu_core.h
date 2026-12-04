// menu_core.h - the menu model the "Attach to the player" row is built against.
//
// This is the debug menu's own platform-independent model (no Windows, no game calls),
// reduced to what the attach feature touches: the item kinds, the menu, and the item
// lookup the row's per-frame sync needs. It is here so that feature can be built and
// tested on its own, without a copy of the game's repository:
//
//     python camera/tools/run_tests.py
//
// Apply it over the menu's copy with camera/patch/apply_menu_patch.py - it adds exactly
// one method (Menu::findItem) to the real header and leaves everything else alone.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace tw {

enum class Key { None, Up, Down, Left, Right, Select, Back, Toggle };

enum class ItemKind { Action, Toggle, Slider, Selector };

struct MenuItem {
    std::string label;
    ItemKind kind = ItemKind::Action;
    bool toggled = false;             // for Toggle
    float value = 0.0f;               // for Slider
    float minValue = 0.0f;
    float maxValue = 1.0f;
    float step = 0.1f;
    std::vector<std::string> options; // for Selector
    std::size_t optionIndex = 0;      // for Selector
    std::function<void()> onAction;   // Action: runs on Select
    std::function<void(bool)> onToggle;   // Toggle: receives new state
    std::function<void(float)> onChange;  // Slider: receives new value
    // Selector: runs on Select with the current option; returns the status
    // line to display (empty string keeps the previous status).
    std::function<std::string(const std::string&)> onPick;
};

class Menu {
public:
    void addItem(MenuItem item) { items_.push_back(std::move(item)); }
    void clear() { items_.clear(); selected_ = 0; }

    bool handleKey(Key key);
    void setVisible(bool v) { visible_ = v; }
    bool visible() const { return visible_; }
    void toggleVisible() { visible_ = !visible_; }

    std::size_t selectedIndex() const { return selected_; }
    void select(std::size_t i) { if (i < items_.size()) selected_ = i; }
    const std::vector<MenuItem>& items() const { return items_; }

    // The row with this label, or nullptr. Added to the menu for the attach row, whose
    // switch follows the camera's answer and has to be corrected every frame.
    MenuItem* findItem(const std::string& label) {
        for (MenuItem& it : items_)
            if (it.label == label) return &it;
        return nullptr;
    }

    std::vector<std::string> renderLines() const;
    void setStatus(std::string s) { status_ = std::move(s); }
    const std::string& status() const { return status_; }

private:
    std::vector<MenuItem> items_;
    std::size_t selected_ = 0;
    bool visible_ = false;
    std::string status_;
};

}  // namespace tw
