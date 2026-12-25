# fbMorden

**A simple framebuffer utility that asks "What do you want?"**

fbMorden puts a question on a touchscreen - a message and one to three
buttons - waits for a tap or a timeout, tells the shell script that ran it
which button was chosen, and gets out of the way. Think `whiptail` or
`dialog`, for a touch panel with no keyboard, no desktop and no network: a
boot menu on a 3D printer, a "keep the new settings?" check after an update,
any yes / no / maybe a script needs to ask a person standing at the device.

Pure C99, no threads, no network, no external libraries: one small static
binary. It was made for the Allwinner sunxi (disp2) panel of the Elegoo
Centauri 2 - 532x300, ARMv7-A hard-float - but reads the panel's size and
pixel format from the driver, finds the touchscreen by itself, and takes the
touch rotation as an option, so it runs on other Linux framebuffer panels too.

**Using it** - copy the binary for your device onto it and call it from a
script; the quick start below, then the full command line, the answers it
gives and the looks it offers. Every option is shown with pictures in
[docs/fbMorden_Options.md](docs/fbMorden_Options.md). **Building it** - the Building section lists
every tool, compiler and setting, for Windows, WSL or a Linux machine.

## Quick start

```sh
choice=$(fbmorden --timeout 30 --default 2 --countdown \
                  "Start the new firmware?" "Yes" "No")
case "$choice" in
  1) start_new ;;           # Yes was tapped
  *) start_old ;;           # No, or 30 s went by (the default, 2), or no panel
esac
```

The prompt prints the number of the button chosen (`1` to `3`) and exits 0;
on a timeout with no `--default` it prints `0` and exits 10. The panel is left
blank when it is done.

## Which binary

Each binary is built for one **board**, and `fbmorden --version` names it:

| Board | Binary | For |
|---|---|---|
| `sunxi` | `fbmorden-sunxi` | the Elegoo Centauri 2's panel (static ARMv7-A; also its cache and backlight handling) |
| `generic` | `fbmorden-native` | any plain Linux framebuffer and evdev touchscreen, built for the machine at hand |
| `windows` | `fbmorden-windows.exe` | a test window on Windows, any size, the mouse as the finger: try a prompt or a form without a panel |

Ready-built `sunxi` and `windows` binaries are attached to each release, with
the licenses that go with them. The `generic` one is built on the machine it
is for (see Building).

## Command line

```
fbmorden [options] ["message"] ["button1"] ["button2"] ["button3"]
```

| Option | Meaning |
|---|---|
| `--buttons N` | active buttons / touch regions, 1 to 3. Default: the number of labels given; required when no labels are given (a pre-drawn form) |
| `--background PNG` | a full-panel image drawn first. With labels, the labels are drawn over it; with no labels it is a pre-drawn form holding its own buttons |
| `--button-frame PNG` | 9-slice button art drawn under each label |
| `--button-frame-pressed PNG` | 9-slice art for a button held down (without it, a pressed button is darkened) |
| `--timeout SEC` | seconds to wait, 5 to 3600 (default 30) |
| `--default LABEL\|N` | on a timeout, answer as if this button had been tapped |
| `--countdown` | show the time left, as `M:SS`, in the top right corner, counting down each second |
| `--theme NAME` | the look: `dark` (default), `light`, `contrast`, `slate`, `outline` or `lime` (see Themes); the options below override it |
| `--color-bg RRGGBB` | the fill under everything (six hex digits; a leading `#` is accepted) |
| `--color-text RRGGBB` | the message |
| `--color-button RRGGBB` | a button fbMorden draws itself |
| `--color-button-pressed RRGGBB` | such a button held down (default: the button color darkened) |
| `--color-label RRGGBB` | button text |
| `--color-countdown RRGGBB` | the countdown |
| `--button-color N=RRGGBB` | button N's own color, held down darkened; repeat for each button |
| `--button-style STYLE` | `flat` (square), `rounded`, `shaded` (lit from above, with a rim) or `outline` (a dark fill ringed in the color) |
| `--button-radius PX` | the corner radius, 0 to 28 |
| `--draw-buttons` | draw fbMorden's own buttons (style, colors, labels) over a `--background` that has none of its own, e.g. `--background examples/bg-starfield.png --draw-buttons --button-color 1=2E7D32 --button-color 3=C62828` |
| `--label` | print the chosen button's label instead of its number (see below) |
| `--fb PATH` | framebuffer device (default `/dev/fb0`) |
| `--input PATH` | touchscreen event node (default: autodetect) |
| `--rotate 0\|90\|180\|270` | touch rotation for a panel mounted turned |
| `--grab` | take the touchscreen exclusively while the prompt is up, so a program still running underneath does not also act on the taps; if another program already holds it, exit `2` at once |
| `--window WxH` | the windows board's window size, 64 to 4096 each way (default `532x300`); ignored, with a warning, on a Linux board |
| `--verbose` | diagnostic lines on stderr |
| `--version` | print the version and exit |
| `--help`, `-h` | print the usage summary and exit |
| `--` | end of options (for a message that starts with `-`) |

## What it tells the caller

| Exit | Meaning | stdout | stdout with `--label` |
|---|---|---|---|
| `0` | a button was chosen (a tap, or a timeout with `--default`) | its number, `1` to `3` | its label, or its number if it has no label |
| `10` | the time ran out with no tap and no `--default`, or a signal ended the wait (on the windows board: the window closed, or Ctrl+C) | `0` | empty |
| `2` | the panel (framebuffer, touchscreen or window) or a PNG could not be used | empty | empty |
| `1` | the command line was wrong; nothing was shown | empty | empty |

A choice is a **tap**: a press and a release inside the same button. A
finger that slides off before lifting chooses nothing, and a button is shown
pressed only while the finger is still on it. A finger already on the panel
when the prompt appears is ignored until it lifts. Everything the program logs
goes to stderr, so `choice=$(fbmorden ...)` never captures a log line.

```sh
choice=$(fbmorden --timeout 30 --default 1 "Start the service?" "Yes" "No" "Remove")
case "$choice" in
  1) start_it ;;              # Yes - also the 30 s default
  2) leave_it ;;              # No
  3) remove_it ;;             # Remove
  *) leave_it ;;              # 0 (stopped) or empty (no panel): nothing chosen
esac
```

With `--label` the same script would match `Yes`, `No` and `Remove` instead.

Stopping whatever else draws on the panel before the prompt runs, and
starting what comes after it, is the caller's job. The panel is left blank
(opaque black) and lit, showing the same framebuffer page it showed when the
prompt started, so a program that follows and never pans draws where it
expects to. To show a prompt over a program that keeps running, use
`--grab`.

## Layout

The buttons sit in one row along the bottom, at positions that depend only
on the panel size and the button count, so a form can be drawn to match
them. With `W`x`H` the panel size and `N` the button count:

```
row_y  = H - 16 - 56
usable = W - 2*16 - (N-1)*12
width  = usable / N              (the last button also takes the remainder)
x(i)   = 16 + i * (width + 12)   for button i = 0 .. N-1;  height 56
```

On a 532x300 panel:

| N | Button rectangles (x, y, w, h) |
|---|---|
| 1 | (16, 228, 500, 56) |
| 2 | (16, 228, 244, 56); (272, 228, 244, 56) |
| 3 | (16, 228, 158, 56); (186, 228, 158, 56); (356, 228, 160, 56) |

Text is drawn in the Montserrat typeface, anti-aliased, at one of four sizes
built into the program (16, 24, 32 and 40 pixels). The message fills the area
above the row, word-wrapped, centered, at the largest size that fits; a message
too long even at the smallest size is cut, with a warning. Button labels share
one size, the largest at which every label fits its button. Only printable
ASCII can be shown; any other character is drawn as `?`.

With `--countdown` the time left is drawn right-aligned in the top right
corner, in the 24-pixel size, and redrawn each second (the last second shows
`0:01`); the message area then starts below the countdown's line, so the
message never runs under it. On a pre-drawn form the countdown is drawn over
the image's own top right corner, so leave that corner plain.

Three ways to draw a prompt:

- **Text:** a message and labels; buttons drawn in the theme's style and
  colors, or `--button-frame` art.
  `fbmorden "Continue?" "Yes" "No"`
- **Labels over a background:** `--background` with labels; the image
  supplies the buttons and fbMorden draws only the text on them.
- **Pre-drawn form:** `--background form.png --buttons 3` and no labels; the
  image already holds the message and the buttons, fbMorden makes the three
  touch regions and prints the number tapped.

## Themes

A theme sets the six colors, the button style and the corner radius at once;
any `--color-` or `--button-` option then overrides its part, whatever order
they come in.

| Theme | Look |
|---|---|
| `dark` | the default: blue rounded buttons on near-black |
| `light` | dark text on a pale page, for a bright room |
| `contrast` | white on black, square yellow buttons with black labels |
| `slate` | gray rounded buttons on a dark gray page, in the style of GrumpyScreen |
| `outline` | dark buttons ringed in blue on near-black, in the style of HelixScreen |
| `lime` | green, well-rounded buttons on black, in the style of the printer's own screen |

```sh
# Green to go ahead, red to remove, the theme's blue between:
fbmorden --button-color 1=2E7D32 --button-color 3=C62828 "Start?" "Ours" "Stock" "Uninstall"
# The printer's own look, a gray Back beside a green Confirm:
fbmorden --theme lime --button-color 1=3A3A3A "Start our stack?" "Back" "Confirm"
```

The colors and shapes apply to the buttons fbMorden draws itself: with no
background, or over a background given `--draw-buttons`. Button art given
with `--button-frame` is drawn as it is, and so is a background image.

## Example art

`examples/` holds sample images, made by a script so they are the same every
time: two backgrounds sized for a 532x300 panel (`bg-gradient.png`,
`bg-starfield.png`) and three pairs of 9-slice button frames with their
pressed looks (`frame-glass`, a shaded blue button; `frame-outline`, a dark
button ringed in blue; `frame-pill`, a well-rounded green one).

```sh
fbmorden --background examples/bg-starfield.png \
         --button-frame examples/frame-glass.png \
         --button-frame-pressed examples/frame-glass-pressed.png \
         --countdown "Start the printer stack?" "Ours" "Stock" "Uninstall"
```

## Images

The PNG decoder is built in and reads the whole PNG specification:
bit depths 1, 2, 4, 8 and 16; grayscale, RGB, palette, gray + alpha and
RGBA; transparency (`tRNS`) in both of its forms; Adam7 interlacing. A
damaged or illegal file is refused with a line on stderr naming what is
wrong (exit 2), never guessed at. Images are alpha-blended over what lies
beneath them; a 9-slice keeps a third of the frame image's width and height
at each corner unscaled.

## Building

There is no configure step, no makefile and nothing generated at build time
(the font's tables, `src/fontdata.c`, are part of the source). Two scripts,
each run from anywhere - it works from its own folder:

- **`build.sh`** builds every board. It runs in WSL on Windows, or on any
  Linux machine; it cross-compiles the windows board with mingw-w64.
- **`build.bat`** is the Windows front door: it builds the windows board
  itself, with a Windows `gcc`, and the Linux boards by running `build.sh`
  through WSL.

| Board | Output | Built by | Compiler | C library |
|---|---|---|---|---|
| `sunxi` | `build/fbmorden-sunxi` (static ARMv7-A hard-float ELF) | `bash build.sh` or `bash build.sh sunxi`; `build.bat sunxi` | `arm-linux-gnueabihf-gcc` | the armhf glibc, linked statically |
| `native` | `build/fbmorden-native` (the generic board, for the build machine) | `bash build.sh native`; `build.bat native` | the host `gcc` | the host glibc, linked dynamically |
| `windows` | `build\fbmorden-windows.exe` (the test window) | `build.bat windows` on Windows; `bash build.sh windows` on Linux | MinGW-w64 `gcc` (x86_64) on Windows; `x86_64-w64-mingw32-gcc` on Linux | the Windows C runtime (UCRT from WinLibs, `msvcrt.dll` from Linux's mingw-w64), MinGW's own libraries linked statically |

`build.bat` with no argument (or `all`) builds all three, the windows board
first; the first failure stops the rest. Every source file is named in the
scripts, and a build prints no warnings.

### In WSL or on a Linux machine: every board

Tested on Ubuntu 24.04 LTS (here under WSL 1; WSL 2 and a real Linux machine
are the same). On Debian or Ubuntu, install:

```sh
sudo apt-get install gcc libc6-dev binutils \
    gcc-arm-linux-gnueabihf libc6-dev-armhf-cross binutils-arm-linux-gnueabihf \
    gcc-mingw-w64-x86-64 binutils-mingw-w64-x86-64 mingw-w64-x86-64-dev \
    file
```

The three mingw-w64 packages are needed only for the windows board.

| Package | What it provides | Version tested |
|---|---|---|
| `gcc`, `libc6-dev`, `binutils` | the host compiler, C library and `readelf` (the native board) | gcc 13.3.0, glibc 2.39, binutils 2.42 |
| `gcc-arm-linux-gnueabihf` | `arm-linux-gnueabihf-gcc`, the ARM 32-bit hard-float cross compiler (sunxi); it pulls in `gcc-13-arm-linux-gnueabihf` | gcc 13.3.0 |
| `libc6-dev-armhf-cross` | the armhf glibc, including the static `libc.a` the sunxi board links | glibc 2.39 |
| `binutils-arm-linux-gnueabihf` | the cross linker and `arm-linux-gnueabihf-readelf` | binutils 2.42 |
| `gcc-mingw-w64-x86-64` | `x86_64-w64-mingw32-gcc`, the 64-bit Windows cross compiler (windows); it pulls in the win32- and posix-threads variants, the win32 one the default | gcc 13.2.0 (Ubuntu `13.2.0-6ubuntu1+26.1`) |
| `binutils-mingw-w64-x86-64` | the Windows cross linker and `x86_64-w64-mingw32-objdump` | binutils 2.41.90 |
| `mingw-w64-x86-64-dev` | the Windows headers and the import libraries for GDI32, USER32 and KERNEL32 | mingw-w64 11.0.1 |
| `file` | names what was built, in the post-build report | 5.45 |

`libc6-dev-armhf-cross` is only *recommended* by the compiler package, so a
minimal install can leave it out - and without its `libc.a` the static sunxi
link fails. Install it by name. On another distribution, any
`arm-linux-gnueabihf` cross gcc with a static armhf glibc will do; only the
package names differ.

Then, from the fbMorden folder (or from anywhere, by path):

```sh
bash build.sh            # sunxi
bash build.sh native     # the generic board
bash build.sh windows    # the windows test window, cross-compiled
```

After building, `build.sh` prints `file`'s description of the binary; for
sunxi, its CPU architecture tags and any `NEEDED` (shared library) entries -
there should be none; for windows, the DLLs it imports - Windows' own only
(GDI32, USER32, KERNEL32 and `msvcrt.dll`). It exits 0 when built, 2 for an unknown board, 3 when
the compiler is missing, 4 when its folder or `build/` cannot be used, and the
compiler's own code when the compile fails.

### On Windows: the windows board natively, the others through WSL

- **A MinGW-w64 `gcc` for x86_64 on `PATH`.** Tested with WinLibs GCC 15.2.0
  (POSIX threads, UCRT runtime, release r7), installed with
  `winget install BrechtSanders.WinLibs.POSIX.UCRT`; its `mingw64\bin` folder
  must be on `PATH`. The program it builds runs on Windows 10 and later (the
  UCRT runtime is part of Windows from 10 on).
- **WSL, set up as above, as the default distribution**, for the sunxi and
  native boards: `build.bat` runs `wsl bash build.sh <board>` in its own
  folder. (The mingw-w64 packages are not needed in WSL for this:
  `build.bat` builds the windows board with the Windows `gcc`.)

```bat
build.bat              :: all three boards
build.bat windows      :: the windows board only (needs no WSL)
build.bat sunxi        :: through WSL
build.bat native       :: through WSL
```

`build.bat` stops a running `fbmorden-windows.exe` first, so the link can
replace it. It exits 0 when every board asked for built, 1 when one failed or
a tool it needs (`gcc` on `PATH`, or `wsl`) is missing, and 2 for an unknown
board.

### The compiler settings

Nothing is configured outside the scripts: no environment variable, no
options file. The board named on the command line chooses everything.

| Setting | sunxi | native | windows |
|---|---|---|---|
| Language and warnings (all boards) | `-std=c99 -pedantic -O2 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wdeclaration-after-statement -Wvla -Wpointer-arith` | the same | the same |
| `-D_GNU_SOURCE` (the POSIX and Linux calls under strict C99) | yes | yes | no |
| Board define | `-DFBM_BOARD_SUNXI` | `-DFBM_BOARD_GENERIC` | `-DFBM_BOARD_WINDOWS` |
| Compiler | `arm-linux-gnueabihf-gcc` | `gcc` | `gcc` (WinLibs) from `build.bat`; `x86_64-w64-mingw32-gcc` from `build.sh` |
| CPU | `-march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard` | the host's default | the compiler's default (x86_64) |
| Linking | `-static` | dynamic | `-static`, with `-lgdi32 -luser32 -lkernel32` |
| Sources | `main.c log.c pixfmt.c panel.c board.c framebuffer.c input.c font.c fontdata.c png.c form.c` | the same | the same less `board.c`, `framebuffer.c` and `input.c` (Linux devices) |

The sunxi binary carries its whole C library, so it needs nothing on the panel
but an ARMv7-A CPU with NEON (a Cortex-A7, as on the Allwinner R528) and a
Linux kernel of 3.2 or later, which is what the glibc above requires.

## Files

| Path | What it is |
|---|---|
| `src/main.c` | the command line, the wait for a tap, the answer |
| `src/form.c`, `form.h` | the layout, the drawing, the hit test |
| `src/png.c`, `png.h` | the PNG decoder |
| `src/font.c`, `font.h` | measuring and drawing text, anti-aliased |
| `src/fontdata.c`, `fontdata.h` | the typeface's glyphs at the four sizes, generated from LVGL's Montserrat (`fontdata.c` is under the SIL Open Font License) |
| `src/panel.c`, `panel.h` | the program's one interface to the display, touch and waiting: the Linux framebuffer and touchscreen, or the Windows test window |
| `src/board.c`, `board.h` | what differs between Linux boards (on sunxi: the framebuffer's cache mode and the backlight) |
| `src/framebuffer.c`, `framebuffer.h` | the Linux framebuffer |
| `src/input.c`, `input.h` | the evdev touchscreen |
| `src/pixfmt.c`, `pixfmt.h` | pixel formats and conversion |
| `src/log.c`, `log.h` | error-only logging to stderr |
| `src/fbmorden.h` | shared definitions: exit codes, limits, the configuration |
| `build.bat` | the build, on Windows: every board |
| `build.sh` | the build on Linux or in WSL: every board |
| `LICENSE`, `GPL-2.0.txt` | the license |
| `OFL.txt` | the typeface's license |
| `docs/fbMorden_Options.md` | every option, with pictures (`fbMorden_Options.html` is the same document) |
| `examples/` | sample backgrounds and button frames |

## License

GPL-2.0-or-later. Copyright (c) 2026 B. C. Services. See `LICENSE` and
`GPL-2.0.txt`.

The typeface is not: `src/fontdata.c` holds the Montserrat Medium typeface,
Copyright 2011 The Montserrat Project Authors
(https://github.com/JulietaUla/Montserrat), licensed under the SIL Open Font
License, Version 1.1 - see `OFL.txt`. A copy of fbMorden, source or binary,
carries `OFL.txt` with it. `LICENSE` gives the permission, as a font
exception, to build the typeface into the GPL program.

The PNG decoder's pixel code derives from
[stb_image](https://github.com/nothings/stb) by Sean Barrett and its
contributors (MIT or public domain), by way of our own
[GraphicsEncDec library](https://github.com/bcs3dps/C-Sharp-Graphics-EncDec-Library);
the notice is in `LICENSE`. The static `sunxi` binary contains the GNU C
Library, under the LGPL, version 2.1 or later.
