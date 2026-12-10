// gore_overlay.h - the screen-blood overlay (Dinky's screen debris, ported).
//
// Pure drawing: takes the splatter events gore_core already holds and paints
// them with ImGui's foreground draw list. Called from win_menu.cpp between
// ImGui::NewFrame() and ImGui::Render().
#pragma once

namespace tw {
namespace gore {

// True when the overlay would draw something right now (screen blood armed
// and a live event in the ring). win_menu.cpp uses this to skip its early-out
// when the menu itself is closed.
bool OverlayActive();

// Paint the splatter. Requires a valid ImGui context.
void DrawOverlay();

}  // namespace gore
}  // namespace tw
