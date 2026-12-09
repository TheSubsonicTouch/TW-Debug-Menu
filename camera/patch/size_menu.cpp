// size_menu.cpp - the Player size page in the menu, and the matrix it writes into the
// player's transform node.
//
// See size_core.h for what the page is and why the size is a matrix rather than a call. The
// split is the one the rest of camera/patch uses: the model is in size_core.cpp and compiled
// by camera/patch/test_size.cpp on any machine, and what touches the game and the menu is
// here, behind TW_HAVE_MENU (which the test build turns off).
//
//     menu_core.cpp   patched  tw::AddSizeRows(menu), beside the other sections
//     win_menu.cpp    patched  tw::TickSize(), and tw::SizeKey(vk) while typing
//
// The node the page reads is the one the menu already trusts for the player: the pointer at
// the local player's +0x58, whose matrix is at +0x80 (game_hooks.cpp reads the same node to
// teleport). No new RVA is invented here; the size lives in the matrix that is already read.
//
// The write is made on the present hook's thread - the thread the game presents from, which
// is the thread drainJobs() runs the menu's other writes on. It is not a job: the write has
// to happen every frame the size is wrong (a car or a cutscene hands the player a new node),
// and the value is already safe for the game's own rendering.
#include "size_core.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef TW_SIZE_TEST
#define TW_HAVE_MENU 0
#else
#include <windows.h>

#include "menu_core.h"
#define TW_HAVE_MENU 1
#endif

namespace tw {
namespace size {
namespace {

#if TW_HAVE_MENU

// The local player global and the node pointer, as game_hooks.cpp has them. They are named
// here so the two halves cannot drift apart silently.
constexpr std::uintptr_t kPlayerGlobal = 0x23f25f8;
constexpr std::size_t kPlayerNode = 0x58;

SizeState g_state;
int g_typing = -1;              // the Size row is being typed into
std::string g_typed;

Node g_follow;

std::uintptr_t Base() { return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)); }

// The same guarded read the rest of the menu uses before it touches a pointer it did not
// allocate: the memory has to be committed and readable.
bool Readable(const void* p, std::size_t n) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(p, &mbi, sizeof mbi) != sizeof mbi) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    (void)n;
    return true;
}

// The player's transform node, or null when there is no player yet (the main menu before a
// game is started, a loading screen, a cutscene that replaced it).
void* PlayerNode() {
    void* player = *reinterpret_cast<void**>(Base() + kPlayerGlobal);
    if (!Readable(player, 0x60)) return nullptr;
    void* node = *reinterpret_cast<void**>(static_cast<std::uint8_t*>(player) + kPlayerNode);
    if (!Readable(node, xform::kEnd)) return nullptr;
    return node;
}

bool ReadNode(void* node, Xform& out) {
    if (!node || !Readable(node, xform::kEnd)) return false;
    std::memcpy(out.m, static_cast<std::uint8_t*>(node) + xform::kMatrix, sizeof out.m);
    return true;
}

// Writes the twelve entries the page changes and nothing else: the renderer may be reading
// this matrix on another thread, and rewriting the whole thing would make a torn read
// likelier for no gain.
void WriteNode(void* node, const Xform& x) {
    if (!node || !Readable(node, xform::kEnd)) return;
    float* m = reinterpret_cast<float*>(static_cast<std::uint8_t*>(node) + xform::kMatrix);
    for (int i = 0; i < 16; ++i) {
        if (ScalesEntry(i)) m[i] = x.m[i];   // the axes and the position; not the 4th column
    }
}

// One frame: read the node, let the model decide, and make the one write it asks for.
void Follow() {
    void* node = PlayerNode();
    Xform now;
    if (!node || !ReadNode(node, now)) {
        // A cutscene, a car, the main menu: no node this frame.
        FollowMissing(g_state, g_follow);
        return;
    }
    const Step step = FollowNode(now, node, g_state, g_follow);
    if (step.result != FollowWrite) return;
    if (XformSane(step.write)) WriteNode(node, step.write);
}

bool TypingKey(int vk, bool& finished) {
    finished = false;
    if (g_typing < 0) return false;
    const bool digit = vk >= '0' && vk <= '9';
    const bool pad = vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9;
    if (digit || pad) {
        if (g_typed.size() < 6) g_typed.push_back(static_cast<char>('0' + (vk & 0x0f) % 10));
        return true;
    }
    if (vk == VK_OEM_PERIOD || vk == VK_DECIMAL) {
        if (g_typed.find('.') == std::string::npos && g_typed.size() < 6) g_typed.push_back('.');
        return true;
    }
    if (vk == VK_OEM_5) {
        // Shift+5 is '%' on most layouts; the key below it is the one the page takes, and
        // the parser is what decides what a percent means.
        if (g_typed.size() < 7) g_typed.push_back('%');
        return true;
    }
    if (vk == 'X') {
        if (g_typed.size() < 7) g_typed.push_back('x');
        return true;
    }
    if (vk == VK_BACK) {
        if (!g_typed.empty()) g_typed.pop_back();
        return true;
    }
    if (vk == VK_RETURN || vk == VK_ESCAPE) {
        finished = true;
        return true;
    }
    return false;
}

// The row's value follows the state and the game every frame, so "Player size" says what the
// node actually shows rather than what was last clicked.
void SyncRows(tw::Menu& menu) {
    const std::vector<SizeRow> rows = SizeRows(g_state);
    for (const SizeRow& row : rows) {
        MenuItem* item = menu.findItem(row.label);
        if (!item || item->options.empty()) continue;
        if (item->options[0] != row.value) item->options[0] = row.value;
    }
}

#endif  // TW_HAVE_MENU

}  // namespace

// ---- the page ------------------------------------------------------------------------

void AddSizeRows(tw::Menu& menu) {
#if TW_HAVE_MENU
    const std::vector<SizeRow> rows = SizeRows(g_state);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        MenuItem item;
        item.label = rows[i].label;
        item.kind = ItemKind::Selector;
        item.options.assign(1, rows[i].value);
        menu.addItem(item);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        MenuItem* item = menu.findItem(rows[i].label);
        if (!item) continue;
        const int which = static_cast<int>(i);
        item->onPick = [&menu, which](const std::string&) -> std::string {
            switch (which) {
            case SizeRowBig:
                ChoosePreset(g_state, SizeIndex("Big"));
                menu.setStatus(StatusLine(g_state));
                break;
            case SizeRowMini:
                ChoosePreset(g_state, SizeIndex("Mini"));
                menu.setStatus(StatusLine(g_state));
                break;
            case SizeRowReset:
                ChoosePreset(g_state, SizeIndex("Normal"));
                menu.setStatus("Player size: back to the game's own");
                break;
            case SizeRowSize:
                g_typing = SizeRowSize;
                g_typed.clear();
                menu.setStatus("Type a size - 2.5, or 250% - Enter takes it, Escape drops it");
                break;
            case SizeRowKeys:
                g_state.keyboard = !g_state.keyboard;
                menu.setStatus(g_state.keyboard ? "B / V / N work while the menu is closed"
                                                : "the page's keys are off");
                break;
            default:
                menu.setStatus(StatusLine(g_state));
                break;
            }
            return std::string();
        };
    }
#else
    (void)menu;
#endif
}

void TickSizeMenu(tw::Menu& menu) {
#if TW_HAVE_MENU
    SyncRows(menu);
#else
    (void)menu;
#endif
}

void TickSize(bool menuOpen) {
#if TW_HAVE_MENU
    // The page's own keys: they work with the menu closed, which is the point of a size that
    // changes while playing. With the menu open the arrow keys and Enter are the menu's, and
    // B / V / N would be indistinguishable from a player walking the list.
    static bool kBig = false, kMini = false, kNormal = false;
    if (g_state.keyboard && !menuOpen && !SizeTyping()) {
        const bool big = (GetAsyncKeyState('B') & 0x8000) != 0;
        const bool mini = (GetAsyncKeyState('V') & 0x8000) != 0;
        const bool normal = (GetAsyncKeyState('N') & 0x8000) != 0;
        const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        // A shortcut with a modifier is the game's: Ctrl+B and Alt+V are not this page's.
        if (!ctrl && !alt) {
            if (big && !kBig) ApplyPageKey(g_state, KeyBig);
            if (mini && !kMini) ApplyPageKey(g_state, KeyMini);
            if (normal && !kNormal) ApplyPageKey(g_state, KeyNormal);
        }
        kBig = big;
        kMini = mini;
        kNormal = normal;
    }
    Follow();
#endif
}

bool SizeTyping() {
#if TW_HAVE_MENU
    return g_typing >= 0;
#else
    return false;
#endif
}

bool SizeKey(int vk) {
#if TW_HAVE_MENU
    if (g_typing < 0) return false;
    bool finished = false;
    if (!TypingKey(vk, finished)) return false;
    if (finished) {
        if (vk == VK_RETURN) SetSizeText(g_state, g_typed);
        g_typing = -1;
        g_typed.clear();
    }
    return true;
#else
    (void)vk;
    return false;
#endif
}

}  // namespace size
}  // namespace tw
