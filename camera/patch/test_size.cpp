// test_size.cpp - the Player size page, without a game and without a window.
//
//     python camera/tools/run_tests.py        (the "== player size page" section)
//
// What it checks, and why each one is here rather than in game:
//
//   * Big and mini are the sizes the rows say, and "Normal" puts the page out of the way so
//     the game's own size comes back;
//   * a number typed by a player is read the way they wrote it - "2.5", "250%", "2.5x", with
//     spaces - and refused (not read as 0) when it is not a number, or is zero or negative;
//   * a size that would break the matrix is clamped, so a typo cannot put a NaN where the
//     renderer reads its world matrix;
//   * the matrix a read gives back has the game's own numbers underneath: the diagonal and
//     the translation scale, the rotation and the shear do not, and 3.0 then 1.0 lands back
//     on the matrix the game made - which is what "Normal" has to mean;
//   * the page writes once and then stops, and writes again when the game hands the player a
//     new node or the engine rewrites ours - the two cases that made a one-shot version of
//     this feature look broken in game.
#include "size_core.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what, const std::string& detail = std::string()) {
    ++g_checks;
    std::printf("%-6s%-52s%s\n", ok ? "ok" : "FAIL", what, detail.c_str());
    if (!ok) ++g_failures;
}

std::string Num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%g", v);
    return buf;
}

bool Near(double a, double b, double eps = 1e-4) { return std::fabs(a - b) <= eps; }

// A node as the game holds one: turned 90 degrees about Z, standing at (12, -34, 5), with a
// non-zero bottom row (the engine's matrices are row-vector).
tw::size::Xform GameNode() {
    tw::size::Xform x;
    const float m[16] = {0, 1, 0, 0,
                         1, 0, 0, 0,
                         0, 0, 1, 0,
                         12, -34, 5, 1};
    for (int i = 0; i < 16; ++i) x.m[i] = m[i];
    return x;
}

// ---- the presets ---------------------------------------------------------------------

void CheckPresets() {
    check(tw::size::SizeCount() == 3, "three presets", Num(tw::size::SizeCount()));
    check(std::string(tw::size::SizePresets()[0].name) == "Normal", "Normal is first");
    check(tw::size::SizeIndex("Big") == 1, "Big is index 1", Num(tw::size::SizeIndex("Big")));
    check(tw::size::SizeIndex("Huge") == -1, "an unknown preset is -1", Num(tw::size::SizeIndex("Huge")));
    check(Near(tw::size::kBigSize, 3.0), "Big is three times the player", Num(tw::size::kBigSize));
    check(Near(tw::size::kMiniSize, 0.4), "Mini is under half", Num(tw::size::kMiniSize));

    tw::size::SizeState s;
    tw::size::ChoosePreset(s, tw::size::SizeIndex("Big"));
    check(s.on && Near(s.size, 3.0), "Big turns the page on at 3.0", tw::size::FormatSize(s.size));
    tw::size::ChoosePreset(s, tw::size::SizeIndex("Mini"));
    check(s.on && Near(s.size, 0.4), "Mini turns it on at 0.4", tw::size::FormatSize(s.size));
    tw::size::ChoosePreset(s, tw::size::SizeIndex("Normal"));
    check(!s.on && Near(s.size, 1.0), "Normal turns the page off", tw::size::FormatSize(s.size));
    check(Near(tw::size::Wanted(s), 1.0), "off asks the game for its own size",
          Num(tw::size::Wanted(s)));
}

// ---- the numbers the rows take -------------------------------------------------------

void CheckNumbers() {
    struct Case { const char* text; bool ok; float size; };
    const Case cases[] = {
        {"2.5", true, 2.5f},
        {"250%", true, 2.5f},
        {"2.5x", true, 2.5f},
        {" 1.5 ", true, 1.5f},
        {"0.4", true, 0.4f},
        {"40%", true, 0.4f},
        {"100", true, 10.0f},     // 100x is clamped, not 100
        {"0", false, 0.0f},       // zero would flatten the matrix: refused, not clamped
        {"-2", false, 0.0f},
        {"abc", false, 0.0f},
        {"", false, 0.0f},
        {"1.2.3", false, 0.0f},
        {"1e5", false, 0.0f},     // not a spelling this page accepts
        {"nan", false, 0.0f},
    };
    for (const Case& c : cases) {
        float out = -1.0f;
        const bool got = tw::size::ParseSize(c.text, out);
        std::string detail = std::string("'") + c.text + "' -> " +
                             (got ? tw::size::FormatSize(out) : std::string("refused"));
        check(got == c.ok && (!got || Near(out, c.size)), "a typed size", detail);
    }

    // A refused number leaves the size alone and says why, rather than silently becoming 1.
    tw::size::SizeState s;
    tw::size::ChoosePreset(s, tw::size::SizeIndex("Big"));
    check(!tw::size::SetSizeText(s, "banana"), "a refused number is refused");
    check(Near(s.size, 3.0) && s.on, "and leaves the size as it was", tw::size::FormatSize(s.size));
    check(!s.problem.empty(), "and says why", s.problem);
    check(tw::size::SetSizeText(s, "0.5"), "a good number after a bad one is taken");
    check(s.problem.empty() && Near(s.size, 0.5), "and clears the complaint",
          tw::size::FormatSize(s.size));
    check(tw::size::SetSizeText(s, "1"), "typing 1 is allowed");
    check(!s.on, "and it means the game's own size, so the page steps back");

    // Rounding: the step and the display agree, so what is shown is what is written.
    check(Near(tw::size::RoundSize(1.234f), 1.25), "rounds to the page's step",
          tw::size::FormatSize(tw::size::RoundSize(1.234f)));
    check(Near(tw::size::RoundSize(0.001f), tw::size::kMinSize), "clamps below",
          tw::size::FormatSize(tw::size::RoundSize(0.001f)));
    check(Near(tw::size::RoundSize(99.0f), tw::size::kMaxSize), "clamps above",
          tw::size::FormatSize(tw::size::RoundSize(99.0f)));
    check(tw::size::FormatSize(3.0f) == "3.0x", "the row shows 3.0x", tw::size::FormatSize(3.0f));
    check(tw::size::FormatSize(0.4f) == "0.4x", "the row shows 0.4x", tw::size::FormatSize(0.4f));
    check(tw::size::FormatSize(1.25f) == "1.25x", "and two places when it needs them",
          tw::size::FormatSize(1.25f));
}

// ---- the matrix ----------------------------------------------------------------------

void CheckMatrix() {
    const tw::size::Xform node = GameNode();

    // The game's own node reads as the size it is.
    check(Near(tw::size::ScaleOf(node), 1.0), "the game's node is size 1", Num(tw::size::ScaleOf(node)));

    const tw::size::Xform big = tw::size::ScaleXform(node, 3.0f);
    check(tw::size::XformSane(big), "a 3.0 matrix is sane");
    check(Near(tw::size::ScaleOf(big), 3.0), "and reads back as 3.0", Num(tw::size::ScaleOf(big)));
    // The player is turned 90 degrees here, so their diagonal is (0,0,1) - the size is in
    // the whole 3x3 block, not in the diagonal. This is the case a diagonal-only version of
    // the page got wrong, and it is exactly how a player stands in game most of the time.
    check(Near(big.m[1], 3.0) && Near(big.m[4], 3.0) && Near(big.m[10], 3.0),
          "the axes carry the size, turned or not");
    check(Near(big.m[0], 0.0) && Near(big.m[5], 0.0), "the zero diagonal stays zero");
    check(Near(big.m[12], 36.0) && Near(big.m[13], -102.0) && Near(big.m[14], 15.0),
          "the position is scaled with it (the feet stay on the ground)");
    check(Near(big.m[3], 0.0) && Near(big.m[7], 0.0) && Near(big.m[11], 0.0),
          "and the homogeneous column is not");
    // The rotation's direction is kept: the axes are scaled, not turned, so the ratio of
    // the two off-diagonal entries is still 1:1 and nothing on the diagonal appeared.
    check(Near(big.m[1] / node.m[1], big.m[4] / node.m[4]) && Near(big.m[0], 0.0),
          "the rotation is scaled, not turned");
    check(Near(big.m[3], node.m[3]) && Near(big.m[15], node.m[15]),
          "and the last column is not touched");

    // Normal after Big: the base is the game's own, so the result is the game's own matrix.
    const tw::size::Xform back = tw::size::ScaleXform(node, 1.0f);
    bool identical = true;
    for (int i = 0; i < 16; ++i) if (!Near(back.m[i], node.m[i])) identical = false;
    check(identical, "1.0 gives the game's own matrix back, entry for entry");

    // A sheared diagonal (the engine's own idle) still reads as one size, not as "not ours".
    tw::size::Xform sheared = big;
    sheared.m[1] *= 1.01f;
    check(tw::size::ScaleOf(sheared) > 2.9f && tw::size::ScaleOf(sheared) < 3.1f,
          "a 1% engine nudge still reads as our size", Num(tw::size::ScaleOf(sheared)));

    // A node with three different axes has no one size, and the page must not guess.
    tw::size::Xform stretched = node;
    stretched.m[4] = 2.0f;   // one axis twice the others
    check(Near(tw::size::ScaleOf(stretched), 0.0), "a stretched node reads as no size",
          Num(tw::size::ScaleOf(stretched)));

    // A broken matrix is refused rather than written.
    tw::size::Xform nan = node;
    nan.m[0] = std::nanf("");
    check(!tw::size::XformSane(nan), "a NaN matrix is not written");
    tw::size::Xform flat = node;
    for (int r = 0; r < 3; ++r) flat.m[r * 4] = flat.m[r * 4 + 1] = flat.m[r * 4 + 2] = 0.0f;
    check(!tw::size::XformSane(flat), "a matrix with no axes is not written");
}

// ---- following the node, frame by frame ----------------------------------------------
//
// The game, reduced to what the page touches: a node that holds a matrix, a page that reads
// it every frame and may write it, and a game that sometimes rewrites the matrix on its own
// or hands the player a different node. Every case here is one that a size that only works
// for one frame would fail.

struct World {
    tw::size::Xform node = GameNode();
    void* id = reinterpret_cast<void*>(0x1000);
    tw::size::SizeState state;
    tw::size::Node follow;

    // One presented frame. Returns what the page decided.
    tw::size::FollowResult Frame() {
        const tw::size::Step step = tw::size::FollowNode(node, id, state, follow);
        if (step.result == tw::size::FollowWrite) node = step.write;
        return step.result;
    }

    // Frames until the page stops writing, and how many wrote: a page that writes every
    // frame is as wrong as one that never does.
    int Settle(int max = 8) {
        int writes = 0;
        for (int i = 0; i < max; ++i) {
            if (Frame() == tw::size::FollowWrite) ++writes;
        }
        return writes;
    }
};

void CheckFollowing() {
    World w;
    check(w.Frame() == tw::size::FollowWaiting || w.Frame() != tw::size::FollowWrite,
          "at the game's own size, nothing is written");
    check(Near(tw::size::ScaleOf(w.node), 1.0), "and the node is untouched", Num(tw::size::ScaleOf(w.node)));

    // Big player: one write, then quiet, and the node really is 3x.
    tw::size::ChoosePreset(w.state, tw::size::SizeIndex("Big"));
    check(w.Frame() == tw::size::FollowWrite, "Big writes once");
    check(Near(tw::size::ScaleOf(w.node), 3.0), "and the node is 3.0x", Num(tw::size::ScaleOf(w.node)));
    check(Near(w.node.m[12], 36.0), "with the position carried along", Num(w.node.m[12]));
    check(w.Settle() == 0, "and then it stops writing");

    // Back to normal: the node has to be the game's own matrix again, not 3x of 3x.
    tw::size::ChoosePreset(w.state, tw::size::SizeIndex("Normal"));
    check(w.Frame() == tw::size::FollowWrite, "Normal writes once");
    check(Near(tw::size::ScaleOf(w.node), 1.0), "and the node is the game's own size",
          Num(tw::size::ScaleOf(w.node)));
    check(Near(w.node.m[12], 12.0) && Near(w.node.m[13], -34.0),
          "standing where the game put them", Num(w.node.m[12]));
    check(w.Settle() == 0, "and stays quiet");
    bool identical = true;
    const tw::size::Xform own = GameNode();
    for (int i = 0; i < 16; ++i) if (!Near(w.node.m[i], own.m[i], 1e-3)) identical = false;
    check(identical, "the restored matrix is the game's own, entry for entry");

    // mini player, then a car: the node goes away for a few frames, then a new one arrives
    // at the game's own size. The size has to come back on its own.
    tw::size::ChoosePreset(w.state, tw::size::SizeIndex("Mini"));
    w.Frame();
    check(Near(tw::size::ScaleOf(w.node), 0.4), "mini is 0.4x", Num(tw::size::ScaleOf(w.node)));
    tw::size::FollowMissing(w.state, w.follow);
    tw::size::FollowMissing(w.state, w.follow);
    check(!w.state.found, "the page says it has lost the player");
    w.node = GameNode();             // the new node, the game's own size
    w.id = reinterpret_cast<void*>(0x2000);
    int writes = 0;
    for (int i = 0; i < 4; ++i) if (w.Frame() == tw::size::FollowWrite) ++writes;
    check(writes == 1, "a new node is written once", Num(writes));
    check(Near(tw::size::ScaleOf(w.node), 0.4), "and wears the size the page still wants",
          Num(tw::size::ScaleOf(w.node)));

    // The engine rewrites the node as the character animates - the same object, the game's
    // own matrix back. The size is put back, and put back at the size asked for, not 3x of
    // 3x: this is the bug a page that keeps only `applied` has.
    tw::size::ChoosePreset(w.state, tw::size::SizeIndex("Big"));
    w.Frame();
    w.node = GameNode();             // the engine's own rewrite, same object
    writes = w.Settle();
    check(writes >= 1, "a rewritten node is written again", Num(writes));
    check(Near(tw::size::ScaleOf(w.node), 3.0), "at 3.0x, not 9x", Num(tw::size::ScaleOf(w.node)));
    check(w.Settle() == 0, "and then quiet again");

    // A node whose size the page never wrote: the engine's own scaled character. It is left
    // alone (scaling it would compound every frame) and the page says so.
    World foreign;
    foreign.node = tw::size::ScaleXform(GameNode(), 1.7f);
    tw::size::ChoosePreset(foreign.state, tw::size::SizeIndex("Big"));
    check(foreign.Frame() == tw::size::FollowForeign, "a foreign size is left alone");
    check(Near(tw::size::ScaleOf(foreign.node), 1.7), "exactly as it was",
          Num(tw::size::ScaleOf(foreign.node)));
    check(!foreign.state.problem.empty(), "and the page says why", foreign.state.problem);

    // A page that starts while the player is already big (loaded, or the mod re-injected):
    // the node reads as the page's size and is recognised rather than compounded.
    World resumed;
    resumed.node = tw::size::ScaleXform(GameNode(), 3.0f);
    tw::size::ChoosePreset(resumed.state, tw::size::SizeIndex("Big"));
    check(resumed.Frame() == tw::size::FollowIdle, "a node already at the size is not written");
    check(Near(tw::size::ScaleOf(resumed.node), 3.0), "and does not grow to 9x",
          Num(tw::size::ScaleOf(resumed.node)));

    // Big, then mini, then big again: the size is absolute every time.
    World cycle;
    const float sizes[] = {3.0f, 0.4f, 3.0f, 1.0f, 0.4f};
    bool absolute = true;
    for (float want : sizes) {
        cycle.state.on = true;
        cycle.state.size = want;
        cycle.Settle();
        if (!Near(tw::size::ScaleOf(cycle.node), want, 1e-3)) absolute = false;
    }
    check(absolute, "every size is absolute, whatever came before");
}

// ---- the rows and the keys ------------------------------------------------------------

void CheckRowsAndKeys() {
    tw::size::SizeState s;
    std::vector<tw::size::SizeRow> rows = tw::size::SizeRows(s);
    check(rows.size() == static_cast<std::size_t>(tw::size::SizeRowCount), "the page's row count",
          Num(static_cast<double>(rows.size())));
    check(rows[tw::size::SizeRowSize].label == "Size" && rows[tw::size::SizeRowSize].field,
          "the Size row is the one that types");
    check(rows[tw::size::SizeRowBig].label == "Big player", "there is a Big player row",
          rows[tw::size::SizeRowBig].label);
    check(rows[tw::size::SizeRowMini].label == "Mini player", "and a Mini player row",
          rows[tw::size::SizeRowMini].label);
    check(rows[tw::size::SizeRowReset].label == "Normal size", "and a way back",
          rows[tw::size::SizeRowReset].label);

    s.found = true;
    s.on = true;
    s.size = 3.0f;
    rows = tw::size::SizeRows(s);
    check(rows[tw::size::SizeRowCurrent].value == "3.0x", "the page shows the size it is on",
          rows[tw::size::SizeRowCurrent].value);
    check(rows[tw::size::SizeRowStatus].value.find("3.00x") != std::string::npos ||
              rows[tw::size::SizeRowStatus].value.find("3.0x") != std::string::npos,
          "and the status line says what is drawn", rows[tw::size::SizeRowStatus].value);

    s.on = false;
    s.problem.clear();
    rows = tw::size::SizeRows(s);
    check(rows[tw::size::SizeRowCurrent].value == "the game's own", "off says the game's own",
          rows[tw::size::SizeRowCurrent].value);

    // The keys: B, V, N while playing - and not when a modifier is held (the game's own
    // shortcuts must not be stolen).
    check(tw::size::PageKey(false, false, false, 'b') == tw::size::KeyBig, "b is Big");
    check(tw::size::PageKey(false, false, false, 'V') == tw::size::KeyMini, "V is Mini");
    check(tw::size::PageKey(false, false, false, 'n') == tw::size::KeyNormal, "n is Normal");
    check(tw::size::PageKey(true, false, false, 'b') == tw::size::KeyNone, "Ctrl+B is not ours");
    check(tw::size::PageKey(false, false, true, 'v') == tw::size::KeyNone, "Alt+V is not ours");
    check(tw::size::PageKey(false, true, false, 'b') == tw::size::KeyBig, "Shift does not matter");
    check(tw::size::PageKey(false, false, false, 'q') == tw::size::KeyNone, "q is the game's");

    tw::size::SizeState k;
    tw::size::ApplyPageKey(k, tw::size::KeyBig);
    check(k.on && Near(k.size, 3.0), "the B key is Big player");
    tw::size::ApplyPageKey(k, tw::size::KeyMini);
    check(k.on && Near(k.size, 0.4), "the V key is mini player");
    tw::size::ApplyPageKey(k, tw::size::KeyNormal);
    check(!k.on && Near(k.size, 1.0), "the N key is Normal");
}

}  // namespace

int main() {
    std::printf("== player size page\n");
    CheckPresets();
    CheckNumbers();
    CheckMatrix();
    CheckFollowing();
    CheckRowsAndKeys();
    std::printf("%d check(s), %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
