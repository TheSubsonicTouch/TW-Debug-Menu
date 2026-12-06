# Weather - making it snow in Triad Wars

**WEATHER** is a page in the in-game debug menu that makes it snow over Los Santos: flakes
falling in front of the camera, a wind that slants them, a haze where the sun should be, and
the game's own weather turned to rain and dark so the street agrees with the sky.

```
Insert                    open the menu
WEATHER > Weather         < Off | Flurries | Snow | Blizzard >   Enter walks the presets
WEATHER > Amount          < 60% >       Enter: type a number
WEATHER > Wind            < 35% >
WEATHER > Flake size      < 1.00 px >
WEATHER > Sun             < 25% >       how far the sun is turned down
WEATHER > Motion blur     < OFF >       a trail behind each flake
```

The page is eleven rows, built with the rest of the menu. It starts on **Off**, which is the
game's own weather - nothing to undo, nothing changed until you pick something.

## What it is, and what it is not

The game has no snow. Its weather is **one number** - a 0..2 amount that the DLL already
writes at the weather singleton's `+0x34..+0x3c`, the same three floats the game's own
`weather_set_amount` (RVA `0x5766a0`) writes - and what that number does is the game's
business: a wetter street, more rain, less light. Its presets are Sunny, Cloudy, Light rain
and Heavy rain, and the authoring tools it shipped with have no snowfall layer to ask for.
There is no switch that turns snow on, and this page does not pretend there is.

So the page does what the menu's sky colour does (**build 31** in the menu's own reference:
the sky's colours are inside a `.perm.bin` resource, so the colour is *painted* by the menu
rather than written into the game):

* **the snow is drawn** - a few thousand flakes in the camera's frame, by the menu's own
  renderer, behind the menu's window. That needs nothing installed alongside the game, and
  it cannot corrupt anything;
* **the game's weather is set** to match, so the light and the wet street go with the snow -
  the same write the menu's `Weather` row already makes;
* **the sun is turned down** with a haze drawn over the picture, because the game's sky
  cannot be told to dim (see above).

What it is not: snow lying on the ground, footprints, or a frozen city. Those are textures
and shaders this build cannot reach, and a page that claimed them would be lying. It is a
snowfall over a wet, dark Los Santos - which is what a sky mod does, drawn.

## The presets

| | amount | sun | flakes | wind |
| --- | --- | --- | --- | --- |
| Off | the game's own | 100% | 0 | - |
| Flurries | 0.55 | 55% | 220 | 18% |
| Snow | 1.10 | 25% | 600 | 35% |
| Blizzard | 1.90 | 8% | 1000 | 90% |

Every preset's `amount` is inside the 0..2 the game's own setter clamps to, so a preset is a
weather the game can actually be put in.

## The fall

Each flake is a point in the frame's own fractions (0..1 across and down), with its own
speed, size, opacity and wander, seeded so **the same seed is the same fall** - which is why
a screenshot is reproducible.

Its position is a **closed form**, not an integration:

```
y(t) = wrap(y0 + speed * (0.75 + 0.5*wind) * t)
x(t) = wrap(x0 + sin(phase + t*(0.4+0.6*wander)) * wander + wind-drift * t)
```

so 300 small frames and one big one land in exactly the same place - a 144 Hz machine and a
30 Hz machine see the same fall - and asking twice about a moment gives the same answer.

A frame that took longer than a quarter second (a window drag, a loading pause) is **capped**
to a quarter second, so the fall picks up where it stopped instead of jumping a whole screen
across when the game comes back.

**It is cheap.** A thousand flakes of fall arithmetic is about 13 µs a frame on this
machine - under a tenth of a percent of a 60 fps frame - and the drawing is one ImGui call
per flake into a list the menu's renderer was going to submit anyway. A blizzard does not
cost a frame rate.

**It keeps falling with the menu closed.** The clock and the drawing run in the present hook,
not in the menu's `renderFrame` (which returns as soon as the menu is shut), so a snow set
going is a snow that stays. The row says so rather than offering a switch that would be
broken by the next frame.

## Setup

Nothing. No shader file to install, no texture pack, no game file to replace: the DLL draws
it. It is in `dinput8.dll` like everything else in this repository.

## What the tests check

```sh
python3 camera/tools/run_tests.py        # == weather page: 72 check(s), 0 failure(s)
```

`camera/patch/test_weather.cpp` builds the real `weather_core.cpp` on any machine (no game,
no Windows, no window) and checks the things that go wrong quietly:

* every preset writes what it says, and Off hands the game's own weather back;
* the fall is the same at any frame rate, a flake falls exactly as far as the clock says,
  the wrap keeps every flake in the frame for a forty-second fall, and the wind slants more
  the higher it is;
* the rows show what the state is - "60%" is 600 flakes and a Status line that says so - and
  a refused number ("abc", "", "-5") leaves the weather **exactly** as it was;
* the shader's text: both entry points, every uniform the C++ side uploads declared, and its
  braces balanced. A truncated paste is caught here rather than at startup.

The menu half (the rows, the keys, the drawing) is compiled out of that test and built only
where there is a menu and a renderer - the same split the Session page uses.

## Where it lives

| | |
| --- | --- |
| `camera/patch/weather_core.h/.cpp` | the presets, the flakes, the shader - no window |
| `camera/patch/weather_menu.cpp` | the page, its typing keys, the snow over the frame |
| `camera/patch/test_weather.cpp` | the suite above |
| `camera/patch/apply_weather_patch.py` | applies it to a menu checkout, and says what it did |

The patch inserts four things into the menu's own sources: the page after its `Weather` row
(`menu_core.cpp`), the clock and the drawing and the page's typed keys (`win_menu.cpp`), the
amount write beside the existing `SetWeather` (`game_hooks.cpp`), and its declaration. A
weather write is a write into the game's memory, so it goes through the menu's **job queue**
- the page asks, the game thread writes - the same rule every other game-memory action in
this build follows.
