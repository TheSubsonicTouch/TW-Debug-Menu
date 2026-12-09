// size_core.cpp - the Player size page's model: the sizes, the numbers the rows take, and
// the matrix arithmetic. No Windows, no game, no window - see size_core.h for the offsets
// and why the page writes a matrix instead of asking the engine for a size.
//
//     python camera/tools/run_tests.py        (the "== player size page" section)
#include "size_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace tw {
namespace size {
namespace {

const char* kRefused = "not a number - left as it was";

SizePreset Make(const char* name, float size, const char* note) {
    SizePreset p;
    p.name = name;
    p.size = size;
    p.note = note;
    return p;
}

float Clamp(float v) {
    if (v < kMinSize) return kMinSize;
    if (v > kMaxSize) return kMaxSize;
    return v;
}

}  // namespace

// ---- the sizes -----------------------------------------------------------------------

const std::vector<SizePreset>& SizePresets() {
    static const std::vector<SizePreset> presets = {
        Make("Normal", kNormalSize, "the game's own size"),
        Make("Big", kBigSize, "three times the player"),
        Make("Mini", kMiniSize, "under half the player"),
    };
    return presets;
}

int SizeCount() { return static_cast<int>(SizePresets().size()); }

int SizeIndex(const std::string& name) {
    const std::vector<SizePreset>& presets = SizePresets();
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (name == presets[i].name) return static_cast<int>(i);
    }
    return -1;
}

float RoundSize(float size) {
    // Two decimal places, the step a typed number and the arrow keys share, so 1.1 typed by
    // hand and 1.1 walked to with the keys are the same float and the row shows one number.
    const float clamped = Clamp(size);
    const float stepped = std::floor(clamped * 20.0f + 0.5f) / 20.0f;
    return Clamp(stepped);
}

bool ParseSize(const std::string& text, float& out) {
    // Two spellings, because both are natural on this page: "1.5" (times the player) and
    // "150%" (of the player). Whitespace is forgiven; anything else is refused.
    std::string s;
    for (char c : text) {
        if (c == ' ' || c == '\t') continue;
        s.push_back(c);
    }
    if (s.empty()) return false;

    bool percent = false;
    if (s.back() == '%') {
        percent = true;
        s.pop_back();
    }
    // A trailing 'x' or 'X' reads as the multiplier too - "2x" is the way a player writes it.
    if (!s.empty() && (s.back() == 'x' || s.back() == 'X')) s.pop_back();
    if (s.empty()) return false;

    // Digits, one dot, and an optional leading sign: parse it here rather than trusting
    // strtof's appetite for "1.0e5" and "nan", which are not numbers this page accepts.
    int dots = 0;
    std::size_t start = 0;
    if (s[0] == '+' || s[0] == '-') start = 1;
    if (start >= s.size()) return false;
    for (std::size_t i = start; i < s.size(); ++i) {
        if (s[i] == '.') { ++dots; continue; }
        if (s[i] < '0' || s[i] > '9') return false;
    }
    if (dots > 1) return false;

    const double value = std::strtod(s.c_str(), nullptr);
    if (!std::isfinite(value)) return false;
    const double scaled = percent ? value / 100.0 : value;
    if (!(scaled > 0.0)) return false;          // 0 and negative are refused, not clamped

    out = RoundSize(static_cast<float>(scaled));
    return true;
}

std::string FormatSize(float size) {
    char buf[32];
    // One decimal is what a row shows: "3.0x" for Big, "0.4x" for Mini, "1.0x" for normal.
    if (std::fabs(size * 10.0f - std::floor(size * 10.0f + 0.5f)) < 1e-4f) {
        std::snprintf(buf, sizeof buf, "%.1fx", static_cast<double>(size));
        return buf;
    }
    std::snprintf(buf, sizeof buf, "%.2fx", static_cast<double>(size));
    return buf;
}

// ---- the matrices --------------------------------------------------------------------

Xform ScaleXform(const Xform& base, float size) {
    // Every axis entry and the position, in one rule: a uniform scale of a turned matrix is
    // the whole 3x3 block multiplied, not its diagonal (a player facing north-east has a
    // diagonal of 0.7 at size 1, and scaling only that would shear them).
    Xform out = base;
    for (int i = 0; i < 16; ++i) {
        if (ScalesEntry(i)) out.m[i] *= size;
    }
    // The position goes with it, so the feet stay on the ground the player is standing on:
    // the node's origin is the feet, and everything above it is drawn from there.
    return out;
}

bool XformSane(const Xform& x) {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(x.m[i])) return false;
    }
    // Three axes of zero length draw nothing; anything else the engine may do (a mirrored
    // axis, a small shear) is left to it.
    float total = 0.0f;
    for (int r = 0; r < kRows; ++r) {
        total += std::fabs(x.m[r * 4 + 0]) + std::fabs(x.m[r * 4 + 1]) + std::fabs(x.m[r * 4 + 2]);
    }
    return total > 1e-6f;
}

float ScaleOf(const Xform& x) {
    // The length of each of the three axes. A uniform scale is the same length on all three
    // whatever the rotation, which is why the diagonal is not used: a turned matrix's
    // diagonal says nothing about its size.
    float len[kRows] = {0, 0, 0};
    for (int r = 0; r < kRows; ++r) {
        const float a = x.m[r * 4 + 0], b = x.m[r * 4 + 1], c = x.m[r * 4 + 2];
        len[r] = std::sqrt(a * a + b * b + c * c);
    }
    const float hi = std::fmax(len[0], std::fmax(len[1], len[2]));
    const float lo = std::fmin(len[0], std::fmin(len[1], len[2]));
    if (hi <= 0.0f) return 0.0f;
    // A node that is not uniform (a stretched prop, a squash animation) has no one size, and
    // the page leaves it alone rather than picking an axis to believe.
    if (lo / hi < 0.9f) return 0.0f;
    return (len[0] + len[1] + len[2]) / 3.0f;
}

Xform UnscaleXform(const Xform& scaled, float size) {
    if (!(size > 0.0f)) return scaled;
    return ScaleXform(scaled, 1.0f / size);
}

Xform IdentityXform() {
    Xform x;
    for (int i = 0; i < 16; ++i) x.m[i] = (i % 5 == 0) ? 1.0f : 0.0f;   // ones on the diagonal
    return x;
}

// ---- what the page acts on -----------------------------------------------------------

std::vector<SizeRow> SizeRows(const SizeState& state) {
    std::vector<SizeRow> rows;
    SizeRow r;

    r.label = "Player size";
    r.field = false;
    if (!state.found) r.value = "no player";
    else if (!state.on) r.value = "the game's own";
    else r.value = FormatSize(state.size);
    rows.push_back(r);

    r.label = "Size";
    r.field = true;
    r.value = FormatSize(state.size);
    rows.push_back(r);

    r.label = "Big player";
    r.field = false;
    r.value = FormatSize(kBigSize);
    rows.push_back(r);

    r.label = "Mini player";
    r.field = false;
    r.value = FormatSize(kMiniSize);
    rows.push_back(r);

    r.label = "Normal size";
    r.field = false;
    r.value = FormatSize(kNormalSize);
    rows.push_back(r);

    r.label = "Keys while playing";
    r.field = false;
    r.value = state.keyboard ? "B / V / N" : "off";
    rows.push_back(r);

    r.label = "Status";
    r.field = false;
    r.value = StatusLine(state);
    rows.push_back(r);

    return rows;
}

std::string StatusLine(const SizeState& state) {
    if (!state.problem.empty()) return state.problem;
    if (!state.found) {
        return state.on ? "waiting for the player - get in game and it follows"
                        : "no player yet - start a game, then pick a size";
    }
    if (!state.on) return "the game's own size";
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s - the player and their clothes, at %.2fx",
                  state.found ? "on" : "queued", static_cast<double>(state.size));
    return buf;
}

void ChoosePreset(SizeState& state, int preset) {
    const std::vector<SizePreset>& presets = SizePresets();
    if (preset < 0 || preset >= static_cast<int>(presets.size())) return;
    state.problem.clear();
    state.size = RoundSize(presets[static_cast<std::size_t>(preset)].size);
    state.on = state.size != kNormalSize;
}

bool SetSizeText(SizeState& state, const std::string& text) {
    float value = 0.0f;
    if (!ParseSize(text, value)) {
        state.problem = kRefused;
        return false;
    }
    state.problem.clear();
    state.size = value;
    state.on = state.size != kNormalSize;
    return true;
}

float Wanted(const SizeState& state) { return state.on ? state.size : kNormalSize; }

namespace {

// Two sizes are the same when they agree to a few percent: the game's own animation nudges a
// matrix (a breathing idle, a step), and that must not read as "the page's numbers are gone".
bool SameSize(float a, float b) {
    const float scale = std::fmax(1.0f, std::fmax(std::fabs(a), std::fabs(b)));
    return std::fabs(a - b) <= 0.05f * scale;
}

}  // namespace

Step FollowNode(const Xform& now, const void* id, SizeState& state, Node& node) {
    Step step;
    if (!XformSane(now)) {
        FollowMissing(state, node);
        return step;
    }
    if (id != node.id) {
        // A different object: whatever the base was, it belonged to the old one.
        node.id = id;
        node.have_base = false;
        node.warned_foreign = false;
    }

    const float observed = ScaleOf(now);
    if (observed <= 0.0f) {
        // A node with no one size (a squash, a stretched prop): not a player to resize.
        FollowMissing(state, node);
        return step;
    }

    if (node.have_base && !SameSize(observed, node.applied)) {
        // The page's own numbers are not in the node any more, so it was rewritten - the
        // engine does that to a node as the character animates. Fall through and re-take.
        node.have_base = false;
    }

    if (!node.have_base) {
        const float want = Wanted(state);
        if (SameSize(observed, kNormalSize)) {
            node.base = now;                 // the game's own node: this is the base
            node.have_base = true;
            node.applied = kNormalSize;
            state.found = true;
        } else if (SameSize(observed, want) || SameSize(observed, node.applied)) {
            // Already at the size this page wrote, and that size is still what is wanted (or
            // the page's own last write): what is in the node is the page's scaling of the
            // game's node, so divide it back out to recover the game's own matrix.
            node.base = UnscaleXform(now, observed);
            node.have_base = true;
            node.applied = observed;
            state.found = true;
            if (SameSize(observed, want)) {
                step.result = FollowIdle;    // nothing to write: it is already right
                return step;
            }
        } else {
            // A size this page did not write - the engine's own scaled character, or a prop.
            // Scaling it would compound every frame, so it is left alone and said once.
            if (!node.warned_foreign) {
                node.warned_foreign = true;
                state.problem = "this model is already scaled - left alone";
            }
            state.found = false;
            step.result = FollowForeign;
            return step;
        }
    }

    state.found = true;
    const float want = Wanted(state);
    if (SameSize(observed, want)) {
        step.result = FollowIdle;
        return step;
    }
    step.write = ScaleXform(node.base, want);
    if (!XformSane(step.write)) {
        step.result = FollowIdle;
        return step;
    }
    node.applied = want;
    step.result = FollowWrite;
    return step;
}

void FollowMissing(SizeState& state, Node& node) {
    // The node went away (a cutscene, a car, the main menu before a game). The base goes
    // with it, but `applied` stays: a node that comes back showing the page's own numbers is
    // still the page's, and dividing the page's size back out recovers the game's node.
    state.found = false;
    node.have_base = false;
}

KeyPress PageKey(bool ctrl, bool shift, bool alt, char key) {
    if (ctrl || alt) return KeyNone;          // a shortcut with a modifier is not ours
    (void)shift;
    switch (key) {
    case 'B': case 'b': return KeyBig;
    case 'V': case 'v': return KeyMini;
    case 'N': case 'n': return KeyNormal;
    default: return KeyNone;
    }
}

KeyPress ApplyPageKey(SizeState& state, KeyPress press) {
    switch (press) {
    case KeyBig:    ChoosePreset(state, SizeIndex("Big")); return press;
    case KeyMini:   ChoosePreset(state, SizeIndex("Mini")); return press;
    case KeyNormal: ChoosePreset(state, SizeIndex("Normal")); return press;
    default: return KeyNone;
    }
}

}  // namespace size
}  // namespace tw
