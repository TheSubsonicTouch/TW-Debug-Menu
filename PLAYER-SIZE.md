# Player size - big player and mini player in Triad Wars

**PLAYER SIZE** is a page in the in-game debug menu that makes the player big or small: 3x
for a giant, 0.4x for a mini player, or any size in between typed by hand. It is the same
feature sneakyevil's Sleeping Dogs menu carries as **"Model Scale"** - both games run UFG's
engine, and both do it the same way: by writing the scale into the player's own transform.

```
Insert                          open the menu
PLAYER SIZE > Player size       < the game's own | 3.0x >   what the node shows now
PLAYER SIZE > Size              < 1.0x >      Enter: type a size - "2.5", "250%" or "2.5x"
PLAYER SIZE > Big player        < 3.0x >      once
PLAYER SIZE > Mini player       < 0.4x >      once
PLAYER SIZE > Normal size       < 1.0x >      back to the game's own
PLAYER SIZE > Keys while playing < B / V / N >  whether the keys answer with the menu closed
PLAYER SIZE > Status            < on - the player and their clothes, at 3.00x >
```

While playing, with the menu closed:

```
B    big player (3x)
V    mini player (0.4x)
N    normal size
```

The keys only answer while the **menu is closed**, and never with Ctrl or Alt held, so the
game's own shortcuts are not stolen. With the menu open, the arrow keys and Enter are the
menu's, and a row is chosen instead.

## What it does, and why it is done this way

A Triad Wars character is a transform node: a 4x4 matrix at `node + 0x80`, in four rows of
four floats. This is not a guess - the game's own matrix copy (`0x445290`) fills `+0x80`,
`+0x90`, `+0xa0` and `+0xb0` from the source's `+0`, `+0x10`, `+0x20` and `+0x30`, and a
function at `0x7a971` (the same one `SetTransform` at `0x5f5ab0` funnels into) reads the node
out of the parent object's `+0x58` and copies `+0x80..+0xbf` as that object's world matrix.

The first three rows are the node's axes; the fourth is its position. So the page multiplies
**the twelve entries of the first three rows and the three of the position** by the size, and
leaves the fourth column alone. That is a uniform scale however the player is facing - and
this matters, because a turned matrix's *diagonal* says nothing about its size: a player
facing north-east has a diagonal of `(0.7, 0.7, 1)` at size 1. Scaling only the diagonal
(the obvious way, and the way a first attempt went) shears the player and reads back the
wrong size. `test_size.cpp` keeps a 90-degree-turned player in the tests for exactly this.

The node the page reads is the one the menu already trusts for the player: the pointer at the
local player's `+0x58`, whose matrix is at `+0x80` - the same node `game_hooks.cpp` reads to
teleport. No new address is invented, and the page adds no code patch of its own.

## What it does in game

  - The model, the clothes and the collision shape the engine derives from the node are all
    drawn at the size, because they are all drawn *from* that node.
  - The player's feet stay on the ground: the position is scaled too, and the node's origin
    is at the feet.
  - **It stays put.** The page keeps one thing - the node as the game made it - and re-takes
    it whenever the game hands the player a new node (a car, a cutscene, a reload) or the
    engine rewrites the matrix as the character animates. That is what makes getting in and
    out of a car not lose the size, and what makes 3x then normal come back to *the game's*
    matrix rather than 3x of 3x.
  - A node at a size the page did not write - an already-scaled character, a squashed prop -
    is **left alone** rather than scaled on top of itself, and the Status row says so. Size
    is absolute: 0.4 is 0.4 whatever came before it.
  - Nothing else in the game is touched: no field is flagged, no AI, no other component, and
    no code is patched. Normal size restores the matrix entry for entry.

## When it does not do what you expect

| What you see | What it means |
| --- | --- |
| `no player yet - start a game, then pick a size` | The node is not there yet: the main menu, a loading screen. Pick a size anyway; it applies the moment the player is. |
| `this model is already scaled - left alone` | The node was already scaled by something that is not this page. The page will not scale it again (that compounds); press **Normal size** if you want it back to 1x. |
| The size comes back after a cutscene | Working as intended: the node was replaced and the page wrote the size it still wants. |
| `B` does nothing | The menu is open, or a text field has the keyboard. Close the menu (Insert) and press it again. |
| The player is big but their shadow is not | Shadows are drawn by the engine from its own data. Nothing this page writes reaches them. |

## What was checked, and what was not

`python3 camera/tools/run_tests.py` builds `test_size.cpp`: 93 checks, no game and no window.
They cover the sizes the rows ask for, the numbers a player types (`2.5`, `250%`, `2.5x`,
spaces) and the ones that are refused (`0`, `-2`, `nan`, `1e5`, `1.2.3` - refused, not read as
zero), the clamping that keeps a typo from writing a NaN where the renderer reads its world
matrix, and a node followed **frame by frame** through every case that breaks a one-shot
version: a car handing over a new node, the engine rewriting the matrix, a page started on a
player who is already big, and big -> mini -> big landing on the same absolute size each time.

What could not be checked here is the game itself: there is no way to run Triad Wars in this
build environment. The offsets are read from the shipped executable rather than guessed, but
"the model is drawn 3x" is a thing only a running game can say. If the player is *not* bigger
in game, the log lines to look at are the node and the size the page wrote - and the first
thing to check is whether `Player size` reads `no player` (the node pointer is not what the
build expects) or a size (the write reached it, and the renderer is drawing something else).

## The files

| File | What it is |
| --- | --- |
| `camera/patch/size_core.h/.cpp` | The page's model: the sizes, the typed numbers, the matrix arithmetic, and following the node. No Windows, no game. |
| `camera/patch/size_menu.cpp` | The rows, the typed keys, and the one read and one write a frame. Behind `TW_HAVE_MENU`. |
| `camera/patch/test_size.cpp` | The 93 checks, including the frame-by-frame cases. |
| `camera/patch/apply_size_patch.py` | Puts the three files into a `TW_FreeCamera` checkout and wires the four insertions. Safe to run twice. |
| `camera/tools/build_dll.sh` | Applies the patch, adds the sources to `build_menu.sh`, and checks the rows are in the shipped DLL. |
