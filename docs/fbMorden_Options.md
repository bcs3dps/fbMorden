# fbMorden -- every option, and what it looks like

Every command-line option fbMorden takes, grouped by what it does, with
pictures of the prompt as fbMorden draws it. The pictures are fbMorden's own
output at the Centauri 2's panel size (532x300), taken from its test renders;
they are in `images/` beside this document.

```
fbmorden [options] ["message"] ["button1"] ["button2"] ["button3"]
```

The message and one to three button labels are the positional words, after
the options (or after `--`, for a message that starts with `-`).

---

## 1. What it shows, and how many buttons

| Option | Meaning |
|---|---|
| `--buttons N` | active buttons / touch regions, 1 to 3. Default: the number of labels given; required when no labels are given (a pre-drawn form) |

The buttons are one row along the bottom, at positions fixed by the panel's
size and the button count, so a form image can be drawn to match them. An
unlabelled button in a prompt fbMorden draws shows its number.

## 2. Waiting, and the answer

| Option | Meaning |
|---|---|
| `--timeout SEC` | seconds to wait, 5 to 3600 (default 30) |
| `--default LABEL\|N` | on a timeout, answer as if this button had been tapped |
| `--countdown` | show the time left, `M:SS`, in the top right corner, counting down each second |
| `--label` | print the chosen button's label instead of its number |

| Exit | Meaning | stdout | stdout with `--label` |
|---|---|---|---|
| `0` | a button was chosen (a tap, or a timeout with `--default`) | its number, `1` to `3` | its label, or its number if it has none |
| `10` | the time ran out with no tap and no `--default`, or a signal ended the wait | `0` | empty |
| `2` | the panel or a PNG could not be used (or `--grab` was refused) | empty | empty |
| `1` | the command line was wrong; nothing was shown | empty | empty |

`--countdown`: the digits sit in the top right corner, and the message moves
down to clear their line.

![--countdown, 0:45 left](images/countdown.png)

## 3. The look: themes

| Option | Meaning |
|---|---|
| `--theme NAME` | `dark` (default), `light`, `contrast`, `slate`, `outline` or `lime` |

A theme sets the six colors, the button style and the corner radius at once.
Every option in sections 4 and 5 overrides its part of it, in whatever order
the command line gives them.

**`dark`** -- the default: blue rounded buttons on near-black.

![--theme dark](images/theme_dark.png)

**`light`** -- dark text on a pale page, for a bright room.

![--theme light](images/theme_light.png)

**`contrast`** -- white on black, square yellow buttons with black labels:
readable from across a room.

![--theme contrast](images/theme_contrast.png)

**`slate`** -- gray buttons on a dark gray page, in the style of GrumpyScreen.

![--theme slate](images/theme_slate.png)

**`outline`** -- dark buttons ringed in blue on near-black, in the style of
HelixScreen.

![--theme outline](images/theme_outline.png)

**`lime`** -- green, well-rounded buttons on black, in the style of the
printer's own screen.

![--theme lime](images/theme_lime.png)

## 4. The look: colors

Each takes six hex digits, `RRGGBB`; a leading `#` is accepted (quote it in a
shell).

| Option | Meaning |
|---|---|
| `--color-bg RRGGBB` | the fill under everything |
| `--color-text RRGGBB` | the message |
| `--color-button RRGGBB` | a button fbMorden draws itself |
| `--color-button-pressed RRGGBB` | such a button held down (default: the button color darkened to 3/5) |
| `--color-label RRGGBB` | button text |
| `--color-countdown RRGGBB` | the countdown |
| `--button-color N=RRGGBB` | button N's own color, held down darkened; repeat for each button |

`--button-color 1=2E7D32 --button-color 3=C62828` -- green to go ahead, red to
remove, the theme's blue between:

![per-button colors](images/button_colors.png)

## 5. The look: button shapes

| Option | Meaning |
|---|---|
| `--button-style STYLE` | `flat` (square corners), `rounded`, `shaded` or `outline` |
| `--button-radius PX` | the corner radius, 0 to 28 |

These shape the buttons fbMorden draws itself; corners are antialiased.

**`rounded`** -- the default style; here with the middle button held down,
in the pressed color:

![rounded, button 2 held](images/flat3_pressed2.png)

**`shaded`** -- lighter at the top, darker at the bottom, inside a darker
rim, so it stands proud; held down, the shading turns over:

![--button-style shaded](images/shaded.png)

**`outline`** -- a rim in the button color round a dark fill tinted toward
it; held down, it fills with the color:

![--button-style outline](images/outline.png)

## 6. Images and art

| Option | Meaning |
|---|---|
| `--background PNG` | a full-panel image drawn first. With labels, fbMorden draws the message and labels over it; with no labels it is a pre-drawn form |
| `--button-frame PNG` | 9-slice button art drawn under each label (a third of the image each way is the unscaled corner) |
| `--button-frame-pressed PNG` | 9-slice art for a button held down (without it, a pressed button is darkened) |
| `--draw-buttons` | draw fbMorden's own buttons - the theme's style, the colors of sections 4 and 5 - over a `--background` that has no buttons of its own |

`--background examples/bg-starfield.png --draw-buttons --button-color 1=2E7D32 --button-color 3=C62828`:

![drawn buttons over the starfield](images/example_starfield_drawn.png)

Three ways to draw a prompt:

- **Drawn:** a message and labels, buttons in the theme's style and colors.
- **Labels over art:** `--background` with labels; with `--button-frame` the
  frames are drawn too, else the background supplies the buttons and only
  the text is drawn.
- **Pre-drawn form:** `--background form.png --buttons N` and no labels;
  nothing is drawn over the image (but the countdown, with `--countdown`),
  and fbMorden only makes the touch regions and darkens a button while it is
  held.

The sample art in `examples/`:

`--background examples/bg-starfield.png --button-frame examples/frame-glass.png --button-frame-pressed examples/frame-glass-pressed.png`

![starfield and glass frames](images/example_starfield_glass.png)

`--background examples/bg-gradient.png --button-frame examples/frame-pill.png --button-frame-pressed examples/frame-pill-pressed.png`

![gradient and pill frames](images/example_gradient_pill.png)

`--background examples/bg-starfield.png --button-frame examples/frame-outline.png --button-frame-pressed examples/frame-outline-pressed.png --countdown`
-- the middle button held down:

![starfield and outline frames, a countdown, button 2 held](images/example_starfield_outline.png)

## 7. The panel and the touchscreen

| Option | Meaning |
|---|---|
| `--fb PATH` | framebuffer device (default `/dev/fb0`; Linux boards) |
| `--input PATH` | touchscreen event node (default: autodetect; Linux boards) |
| `--rotate 0\|90\|180\|270` | touch rotation for a panel mounted turned (Linux boards) |
| `--grab` | take the touchscreen exclusively while the prompt is up, so a program still running underneath does not also act on the taps; if another program already holds it, exit `2` at once (Linux boards) |
| `--window WxH` | the windows board's window size, 64 to 4096 each way (default `532x300`); ignored, with a warning, on a Linux board |

## 8. Everything else

| Option | Meaning |
|---|---|
| `--verbose` | diagnostic lines on stderr |
| `--version` | print the version and the board, and exit |
| `--help`, `-h` | print the usage summary and exit |
| `--` | end of options (for a message that starts with `-`) |

Everything fbMorden logs goes to stderr, so `choice=$(fbmorden ...)` captures
the answer alone.
