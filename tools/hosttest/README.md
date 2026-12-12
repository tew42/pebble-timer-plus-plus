# Host test harness

There is no ARM toolchain or watch in most working environments, and the Pebble SDK build only
tells you that something compiled. This harness compiles the app's real code — `timer.c`,
`settings.c`, `text_render.c`, `rotary_kit.c`, `main.c`, `drawing.c` — against a stub `pebble.h`
and runs it on the host, so it can be exercised rather than just type-checked. A test includes
the `.c` file it covers, which also reaches its `static` functions and data. `main.c` and
`drawing.c` take the rest of the API, declared in `stub/syntax` and given bodies in `stub/app.c`:
app timers that run against the test's clock and fire when it asks, a wakeup service that refuses
what the real one refuses, and a record of the window pop and the last text drawn.

```sh
bash tools/hosttest/run.sh          # from anywhere; the repo root is found from the script
bash tools/hosttest/run.sh /path/to/checkout   # or point it at one
```

Everything it builds is gitignored. A green run is every test plus a syntax pass over `main.c`,
`drawing.c` and `animation.c` for all seven platforms.

## What each test covers

| test | covers |
| --- | --- |
| `timertest` | the timer's value arithmetic, rounding, splits, persistence |
| `controltest` | `main.c`'s handlers on the real `timer.c`, `settings.c` and `drawing.c`: the control grammar, the alert, the header, instant start, the click wheel, the refresh loop's buzz cadence, the auto-close and wakeup scheduling, with its timers fired from a fake clock and a finger it can put down |
| `settingstest` | the settings module, its validation and its persist versioning, and each palette's move of every stored color, with coarse mode's bands |
| `rotarytest` | `rotary_kit.c`: telling a swipe from a turn, the wheel, the dead zone |
| `clocktest` | `drawing.c`'s footer: the projected finish time, less the instant start credit |
| `ringtest` | `drawing.c`'s progress ring: its arc and band against the digits, where an animated move starts, and which accent is in force through a run and its reset |
| `shadetest` | the surfaces each palette draws, from `settings.c`'s accents and bands |
| `convention` | `settings.c`'s refresh schedule against the labels it holds, the elapse flip and the thresholds, and against where `drawing.c`'s ring band starts |
| `flicker` | `settings.c`'s refresh schedule: no frame after the first is held for under a second, under every cadence the page offers |
| `glyphtest`, `layouttest` | `text_render.c`'s glyphs and layout |
| `jstest` | the Clay configuration page: its options against `settings.h`'s bounds, the pickers' layout against the SDK color map, the hexagons they are drawn as, each palette's colors, and the moves it makes |
| `syntax.sh` | `main.c`, `drawing.c` and `animation.c` compiled for every platform, both sides of `PBL_TOUCH` |

`palettes.json` lists coarse mode's 24 accents with their bands, and the accent each of the 64
colors becomes in coarse mode. `gen_palette.js` works it out (nearest by hue first and lightness
second, in OKLCH) and prints the tables `settings.c` and `index.js` carry; `jstest` runs it again to
hold the file to the rule and holds the configuration page to the file, and `settingstest` holds
the watch to it by way of `configopts.h`, so the two can only disagree by both being wrong the
same way. After changing a pair, run `node gen_palette.js` and paste the tables it prints.

## Three things it cannot do

The animations are not tested at all. `animation.c` is now a thin layer over the firmware's
animation service, and there is no service to run on the host: `anitest` used to assert on the
hand-rolled framework's node lifetimes, and went with it. The syntax pass type-checks every call
it makes; what those calls then do is only visible on a watch.

The stub is **not** the SDK. It models the API surface the app uses, so it catches wrong
arithmetic and wrong control flow, but it cannot catch a call that the real SDK would reject — a
`pebble build` is still the only thing that proves that.

For `rotary_kit.c` in particular, the stub models the touch *service* -- touchdown, position
updates and liftoff -- and nothing above it. That is the right level, because the gesture
recognition under test is the library's own: `rotarytest` feeds it synthetic paths and asks what
it made of them. There is no platform recognizer in the picture to model, which is part of why
this is testable on the host at all.
