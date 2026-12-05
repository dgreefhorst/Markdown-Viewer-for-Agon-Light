# mdview — Markdown viewer for the Agon Light

A terminal markdown viewer for the Agon Light (and Agon Light 2 / Console8), built with the
[agondev](https://github.com/AgonPlatform/agondev) toolchain (eZ80-clang).

You read `.md` files from the SD card and scroll through them with the arrow keys.
Formatting is converted into colour and structure that the VDP text screen can handle.

## What it does

| Markdown | Display on the Agon |
|---|---|
| `#` through `######` headings | colour per level (yellow, cyan, green, magenta, white) |
| `**bold**`, `*italic*` | bold becomes bright yellow, italic cyan (pretty mode: italic glyphs and double-height headings) |
| `` `code` `` | green |
| code blocks (``` / ~~~) | green, indented |
| `[text](url)` | blue (link text, url omitted) |
| `![alt](img)` | magenta |
| lists `-`, `*`, `+`, `1.` | yellow bullets/numbers, indented |
| `>` quotes | cyan, indented |
| `---` / `***` | horizontal line across the width |
| tables | box-drawn grid with aligned columns (`:--`, `:-:`, `--:` set left/centre/right) |

Text word-wraps automatically to the screen width (80 columns on MOS, wider in the emulator).

### Character set

The default Agon font is Latin-1. UTF-8 files are converted on load, so
Dutch and European accents (`é ë ï ö ü ß à ç ñ °`), and typographic characters
(`– — " " ' ' • …`) are displayed correctly.

## Controls

| Key | Action |
|---|---|
| ↑ / ↓ | scroll one line |
| Page Up / Page Down | scroll one page |
| Home / End | to top / bottom |
| space | page down |
| **F1** | next screen mode (more/less text on screen) |
| **F2** / Shift+F1 | previous screen mode |
| **F3** or `i` | toggle inverse: black text on a white background |
| `m` | next screen mode |
| `q` or Esc | quit |

The title is shown in the top bar; the position (`1-21/21`), the scroll keys (`PgUp/PgDn`)
and the function keys (`F1 <mode>`, `F2 prev`, `F3 inv`, `q`) in the status bar. On a
narrow screen the bar falls back to a shorter form.

### Inverse mode

`F3` (or `i`) turns the whole page white and switches to dark ink, which reads better in
bright light. Formatting keeps its colour, mapped onto the dark half of the palette so it
stays legible on white: headings and bold become dark red, quotes and links dark blue,
code dark green, images dark magenta. Body text becomes black. Bright yellow, bright green
and bright cyan are not used — they only reach about 1.1–1.4:1 contrast against white.

## Screen modes

With F1 the viewer cycles through a series of text modes. On each switch the text is
re-wrapped to the new width and the viewport is rebuilt.

| Mode | Grid | Colours | Suitable for |
|---|---|---|---|
| pretty (default) | 80×30 | 16 | larger, rounded lettering with italic glyphs and taller headings |
| 0 | 80×60 | 16 | lots of text, full colours |
| 3 | 80×30 | 64 | lots of text, most colours |

### Pretty mode

The third mode, which is the default, draws the document with a custom 8×16 bitmap font
instead of the built-in 8×8 one, so the body text is roughly twice as tall. On top of that:

- `**bold**` is shown in bright yellow and `*italic*` uses a slanted cyan glyph set;
- every heading is rendered at double height by stacking the top and bottom halves of a
  doubled glyph, so `#` headings stand out clearly;
- tables keep their box-drawing borders (the glyphs are part of the font).

Pretty mode needs the VDP **font management API** (`VDU 23,0,&95`), available from
Console8 / Platform VDP 2.8.0 and later. On firmware without it (for example the Quark VDP
shipped on some Agon Light boards) the viewer detects this and falls back to the normal
8×8 layout. The font is based on [Spleen](https://www.cambus.net/spleen-monospaced-bitmap-fonts/)
by Frederic Cambus (BSD-2-Clause).

## Building

Requires the agondev toolchain and `agondev-config` to be in your `PATH` (by default
`$HOME/agondev/bin` is in your `PATH`):

```sh
make            # -> bin/mdview.bin
make clean
```

Options for the emulator (set `FAE_HOME` to the emulator directory):

```sh
make emu        # copies mdview.bin to sdcard/bin and starts the emulator
```

By default it links at `0x040000` with 512 KiB RAM; that fits comfortably (the buffers use ~250 KiB bss).

## Installing and using

Copy `bin/mdview.bin` to the SD card, for example into `/bin`. Then start it from the MOS prompt:

```
mdview /path/to/file.md
```

Without an argument it shows the usage instructions.

## Limitations

- Text screen only; images are not loaded.
- No horizontal scrolling; long lines are wrapped to the screen width.
- Files up to ~100 KiB; larger ones are truncated (the app keeps working).

## Project structure

```
Makefile          builds with $(agondev-config --makefile)
src/main.c        screen, status bar, key handling, reading the file, font setup
src/markdown.c    markdown parser: lines, formatting runs, word-wrap, UTF-8 -> Latin-1
src/markdown.h    types and constants
src/font_pretty.h generated bitmap fonts for pretty mode (see tools/gen_font.py)
tools/gen_font.py regenerates src/font_pretty.h from a Spleen BDF file
```
