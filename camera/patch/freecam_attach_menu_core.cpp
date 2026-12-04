// freecam_attach_menu_core.cpp - the "Attach to the player" row in the menu model.
//
// Compiles against the menu's own menu_core.h and nothing else: no Windows, no game, no
// camera. The module's menu change is three one-liners (see camera/docs/INTEGRATION.md)
// and this file is one of them: AddAttachRow() where the row belongs, and SyncAttachRow()
// once a frame so the switch follows the camera instead of the last click.

#include "freecam_attach_menu.h"

#include "menu_core.h"

namespace tw {
namespace menu {

void AddAttachRow(Menu& menu) {
    MenuItem row;
    row.label = kAttachLabel;
    row.kind = ItemKind::Toggle;
    row.toggled = AttachToggled(false);
    row.onToggle = [&menu](bool on) {
        const std::string line = AttachApply(on);
        menu.setStatus(line.empty() ? AttachStatusLine() : line);
    };
    menu.addItem(row);
}

void SyncAttachRow(Menu& menu) {
    // Read the camera once per frame, then let the row say what it says. Reading it here
    // and not in the row is deliberate: one read, one answer for the whole frame.
    AttachReadCamera();
    MenuItem* row = menu.findItem(kAttachLabel);
    if (row) row->toggled = AttachToggled(row->toggled);
}

}  // namespace menu
}  // namespace tw
