// size_core.h - the debug menu's Player size page: Big player, mini player, and the
// uniform scale in between, written into the player's own transform.
//
// Why it is written rather than asked for
// ---------------------------------------
// sneakyevil's Sleeping Dogs menu has the same feature under "Model Scale", and both games
// run UFG's engine, so this walks the same ground. What that engine keeps is a transform
// node: a 4x4 matrix at node + 0x80..+0xbf, in four rows of four floats (the matrix copy in
// the game at 0x445290 fills +0x80, +0x90, +0xa0 and +0xb0 from source +0, +0x10, +0x20 and
// +0x30). The first three rows are the node's axes and the fourth is its position, so the
// node's scale is the length of those rows - not the diagonal, which is meaningless for a
// turned matrix: a player facing north-east has a diagonal of (0.7, 0.7, 1) at size 1.
//
// The player's node is the object at the node pointer the menu already reads to teleport
// (the local player's +0x58, read the same way by game_hooks.cpp).
//
// So a size is not a message to the renderer: it is the matrix the renderer reads. The page
// multiplies the twelve entries of the first three rows - the axes - and the three of the
// position by the size, and leaves the fourth column (the homogeneous part) alone. That is a
// uniform scale whatever way the player is facing, the player's feet stay on the ground, and
// everything drawn for them - the model, the clothes, the collision shape the engine derives
// from it - is drawn at that size. 0.4 is the mini player, 1.0 is the game's own, 3.0 is a
// giant.
//
// Everything decidable without the game is in size_core.cpp and checked by
// camera/patch/test_size.cpp: what each row asks for, the matrix a read gives back, the
// numbers the rows accept and refuse, and that a read that changes nothing is not written.
// What needs the game is in size_menu.cpp behind TW_HAVE_MENU.

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace tw {

// The menu's own model (menu_core.h) lives here, in tw::, but this header cannot include it:
// the Weather page's header and this one are both pulled into win_menu.cpp before the menu's,
// and a page that included it would decide that order for both. So it is forward-declared,
// once, at the scope it belongs to. Only where there is a menu at all - the bodies in the
// .cpp are compiled out of the test build.
class Menu;

namespace size {

// ---- the transform node --------------------------------------------------------------
//
// The offsets are the game's, not this file's invention; they are named so the game half
// and the test agree on them, and so a future reader can check them against the binary.
namespace xform {
constexpr std::size_t kMatrix = 0x80;   // the 4x4, 16 floats: +0x80..+0xbf
constexpr std::size_t kRow = 0x10;      // floats between the matrix's rows (+0x80, +0x90, +0xa0, +0xb0)
constexpr std::size_t kEnd = 0xc0;      // one past the matrix, so a read can check its size
}  // namespace xform

// The matrix as 16 floats: rows of four. For each row the first three are the axis and the
// fourth is the homogeneous part, which a scale leaves alone; row 3's first three are the
// position. The page scales every entry whose index is not 3 mod 4, which is exactly the
// axes and the position - correct however the player is facing.
constexpr bool ScalesEntry(int i) { return i % 4 != 3; }
constexpr int kRows = 3;            // the axes, as rows 0..2

// ---- the sizes -----------------------------------------------------------------------
//
// A size is one number: 1.0 is the game's own player. The presets are the two a player
// wants a keypress for, plus the one that puts everything back.

constexpr float kMinSize = 0.05f;   // smaller than this and the model is a speck
constexpr float kMaxSize = 10.0f;   // larger than this and the matrix stops being sane
constexpr float kBigSize = 3.0f;    // "Big player"
constexpr float kMiniSize = 0.4f;   // "mini player"
constexpr float kNormalSize = 1.0f; // the game's own

struct SizePreset {
    const char* name;
    float size;
    const char* note;   // what the row's status line says when it is picked
};

const std::vector<SizePreset>& SizePresets();
int SizeCount();
// The preset with this name, or -1.
int SizeIndex(const std::string& name);

// The size a typed number means: "1.5" is one and a half times the player, "300%" is 3.
// Both spellings the page accepts, refused rather than read as 0 when they are not numbers,
// and clamped to kMinSize..kMaxSize rather than left to break the matrix.
bool ParseSize(const std::string& text, float& out);

// The number a row shows for a size: "3.0x" for 3.0, "40%" is never shown - one spelling
// per row, so the row and what the page accepts cannot disagree.
std::string FormatSize(float size);

// A size brought inside the limits and rounded to the page's own step (0.05), so holding a
// direction walks the same numbers every time and the row never shows 0.30000001.
float RoundSize(float size);

// ---- the matrices --------------------------------------------------------------------
//
// A transform as the page touches it: only what "make this bigger" needs. ReadScaled takes
// the 16 floats the game holds (base = 1.0) and returns them with the size applied;
// ScaleOf reads a size back out of a matrix, so the page can show what the game has rather
// than what was last asked for - and notice when the game has replaced the node.

struct Xform {
    float m[16] = {1, 0, 0, 0,
                   0, 1, 0, 0,
                   0, 0, 1, 0,
                   0, 0, 0, 1};
};

// The same matrix with the size applied, from a matrix that is at base size. Uniform: the
// diagonal is multiplied, the translation is multiplied, the rest is left alone. The
// translation is scaled so a player standing on the ground keeps their feet on it.
Xform ScaleXform(const Xform& base, float size);

// True when every entry is finite and the diagonal is not zero - a matrix worth writing.
bool XformSane(const Xform& x);

// The uniform scale a matrix shows, or 0 when it does not show one (a matrix that is not
// square on its diagonal, which is a node with a non-uniform scale the page must not fight).
// The value is the average of the diagonal's magnitude, so a matrix sheared by the engine's
// own animation still reads as the size it was given.
float ScaleOf(const Xform& x);

// A matrix that is the game's own: what the page restores a node to when the size goes back
// to 1.0 and the node still has the page's numbers in it.
Xform IdentityXform();

// ---- what the page acts on -----------------------------------------------------------

struct SizeState {
    bool on = false;        // a size other than the game's own is being asked for
    float size = 1.0f;      // the size asked for, 1.0 = the game's own
    bool found = false;     // the player's node has been read and is the game's own
    bool keyboard = true;   // the page's own keys are listened for
    std::string problem;    // why the last number was refused, for the status line
};

enum SizeRowId {
    SizeRowCurrent = 0,   // what the game has now
    SizeRowSize,          // the number, typed
    SizeRowBig,
    SizeRowMini,
    SizeRowReset,
    SizeRowKeys,          // whether the page's own keys answer while the menu is closed
    SizeRowStatus,
    SizeRowCount
};

struct SizeRow {
    std::string label;
    std::string value;
    bool field;         // Enter on it types a number rather than running it
};

std::vector<SizeRow> SizeRows(const SizeState& state);

// What the Status row says, in the menu's own words.
std::string StatusLine(const SizeState& state);

// A preset chosen from the page: sets the size, and "Normal" switches the page off so the
// game's own size can come back.
void ChoosePreset(SizeState& state, int preset);

// A typed number accepted: the state's size, rounded, and the page on unless it is 1.0.
// Returns false, and says why in state.problem, when the text is not a number.
bool SetSizeText(SizeState& state, const std::string& text);

// The size the page wants the game to have: 1.0 when it is off.
float Wanted(const SizeState& state);

// The inverse of ScaleXform, for the page's own bookkeeping: a node it has already sized,
// divided back to what the game made. A size of zero is refused (returns the matrix as it is).
Xform UnscaleXform(const Xform& scaled, float size);

// ---- following the node ---------------------------------------------------------------
//
// This is the part that has to be right, because it is what makes the size stay put: the
// game hands the player a new node when they get in a car, a cutscene runs, or the level
// reloads, and the engine rewrites a node's matrix as the character animates. The page
// keeps one thing - the node as the game made it - and re-takes it whenever it sees a node
// that is not the one it sized, or one whose numbers are no longer its own.
//
// It is here, and not in the half that touches the game, so a test can run a whole sequence
// of frames through it: this is the "big player" that goes back to normal wrongly, or the
// "mini player" that shrinks a little more every frame, if it is wrong.
struct Node {
    Xform base;                 // the node as the game made it, at the game's own size
    bool have_base = false;     // base is the node it saw at size 1.0
    float applied = 1.0f;       // the size written into the node, 1.0 = never changed
    const void* id = nullptr;   // which node the base belongs to
    bool warned_foreign = false;
};

enum FollowResult {
    FollowWaiting = 0,  // no node yet: get in game, and the page follows
    FollowIdle,         // the node already shows what the page wants
    FollowWrite,        // write Step::write into the node
    FollowForeign,      // the node is at a size this page did not write: leave it alone
};

struct Step {
    FollowResult result = FollowWaiting;
    Xform write;        // meaningful when result == FollowWrite
};

// One frame: what `now` (the node's matrix) at `id` means for the page, and whether it has
// to be written. `state` is updated - found, problem - so the rows show what happened.
Step FollowNode(const Xform& now, const void* id, SizeState& state, Node& node);
// The node could not be read this frame: a cutscene, a car, the main menu. The base is
// dropped (the next node may be a different object) but what was written is remembered, so
// a node that comes back with the page's own numbers is still recognised as the page's.
void FollowMissing(SizeState& state, Node& node);

// A key the page takes while the menu is closed: B big, V mini, N normal. Returns true when
// it was one of the page's, in which case the caller must not treat it as a game key.
enum KeyPress { KeyNone, KeyBig, KeyMini, KeyNormal };
KeyPress PageKey(bool ctrl, bool shift, bool alt, char key);
KeyPress ApplyPageKey(SizeState& state, KeyPress press);

// ---- the menu half -------------------------------------------------------------------
//
// tw::Menu, forward-declared above.

// Adds the page's rows to a menu that is already built, in the order above.
void AddSizeRows(tw::Menu& menu);

// Once a frame while the menu is drawn: the rows follow the state and the game.
void TickSizeMenu(tw::Menu& menu);

// Once a frame, from the present hook, before the menu is drawn: read the player's node and
// write the size if it is not what the page wants. A still size reads the node and writes
// nothing, so this is not sixty writes a second; a node the game replaced (a car, a cutscene,
// a reload) is re-based and written once. `menuOpen` is the menu's own state: the page's keys
// only answer while the menu is closed, so they cannot be taken for the menu's navigation.
void TickSize(bool menuOpen);

// The page's typed number, while the menu is open, the same arrangement as the Weather
// page's: a digit, a dot, a percent sign, Backspace, Enter or Escape.
bool SizeTyping();
bool SizeKey(int vk);

}  // namespace size
}  // namespace tw
