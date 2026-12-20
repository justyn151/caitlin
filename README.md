# cedit

A text editor for C with the look of Turbo C++ from the 90s: blue screen, double-line
frames, IBM PC fonts. It's a real desktop app with its own window (SDL3), uses the normal
keys you already know (Ctrl+S, Ctrl+C, Ctrl+Z…), and runs on Windows, Linux and macOS.

![cedit, Classic theme, four cursors editing at once](docs/classic.png)

![cedit, Phosphor theme, two panes side by side](docs/phosphor.png)

## Features

- **The look**: authentic IBM EGA/VGA/XGA bitmap fonts, crisp at every size (12 size
  steps, Ctrl+Plus/Minus or Ctrl+wheel). Two themes: **Classic** (navy blue) and
  **Phosphor** (green on black). DOS-style blinking underscore cursor.
- **No menus, no status bar**: just framed panes. Tabs sit in each pane's top border; line,
  column, file type and line endings in the bottom border.
- **Explorer** sidebar with a folder tree, **tabs**, and **split** panes (side by side or
  stacked), resizable with the mouse or Alt+Shift+arrows.
- **Editing**: undo/redo, selections, system clipboard, incremental find with match count,
  C syntax highlighting, overwrite mode.
- **C comfort**: auto-indent after `{`, `}` lines up with its `{`, matching bracket
  highlight and jump, toggle comment, indent/outdent selected lines, smart Home,
  Backspace removes a whole indent level, Tab follows the file's tabs-or-spaces style.
- **Command palette** (Ctrl+Shift+P or F1) with every command, **quick open** (Ctrl+P),
  Go to Line, Save As, Replace, and new/rename/delete in the explorer, in Turbo-style
  dialogs with drop shadows.
- **Word completion**: suggests words from your open files (plus C keywords and common
  library names) as you type; Tab or Enter accepts.
- **Multiple cursors**: Ctrl+D (next occurrence), Alt+click, Ctrl+Alt+Up/Down.
- **Safe with your files**: saves are crash-safe (written to a temp file, flushed to disk,
  then swapped in), and CRLF/LF line endings and BOMs are kept as they were.
- Remembers window position, size, font size and theme. Uses no CPU while idle.

## Building

All you need is `gcc` and `make`. SDL3 is included in `vendor/SDL3` for all three
platforms, so there is nothing else to install.

| Platform | Requirements |
|---|---|
| Windows | [w64devkit](https://github.com/skeeto/w64devkit) (or any MinGW-w64 gcc + make) |
| Linux | gcc, make, cmake, pkg-config, X11/Wayland development headers (SDL3 is built from source on the first build) |
| macOS | Xcode command line tools (SDL3 is unpacked from the included `.dmg` on the first build) |

```sh
make                # debug build   -> build/debug/cedit
make release        # optimized     -> build/release/cedit
make run            # build and start
make test           # unit tests (gap buffer, undo/redo, find)
make clean          # remove builds (keeps the prepared SDL3)
```

On Windows, `SDL3.dll` is copied next to `cedit.exe`; keep them together.

## Usage

```sh
cedit                    # explorer shows the current folder
cedit path/to/project    # explorer shows that folder
cedit main.c util.h      # open files (a file that doesn't exist is created on save)
```

You can also drop files onto the window.

## Keys

| Key | Action |
|---|---|
| Ctrl+S / Ctrl+W | Save / close tab |
| Ctrl+Shift+S | Save As |
| Ctrl+P (or Ctrl+O) | Open a file by name |
| Ctrl+Shift+P (or F1) | Command palette: every command, searchable |
| Ctrl+N / Ctrl+Shift+N | New file / new folder |
| Ctrl+G | Go to line |
| Ctrl+Z / Ctrl+Y | Undo / redo |
| Ctrl+X / C / V / A | Cut / copy / paste / select all (no selection: whole line) |
| Shift + movement keys | Select |
| Ctrl+F, F3 / Shift+F3 | Find, next / previous match |
| Ctrl+H | Replace (Enter: one, Ctrl+Enter: all) |
| Ctrl+D | Select word, then add the next occurrence as a new cursor |
| Ctrl+Alt+Up / Down, Alt+click | Add a cursor |
| Esc | Close find / back to one cursor / clear selection |
| Ctrl+Left / Right, Ctrl+Backspace / Delete | Move / delete by word |
| Ctrl+Up / Down | Jump to the previous / next blank line (block by block) |
| Alt+Up / Down | Scroll without moving the cursor |
| Ctrl+Space | Word completion |
| Ctrl+/ | Comment / uncomment lines |
| Tab / Shift+Tab (lines selected) | Indent / outdent |
| Ctrl+Shift+\ | Jump to the matching bracket |
| Ctrl+E | Explorer ↔ editor |
| Ctrl+B | Show / hide explorer |
| Ctrl+\ | Split: side by side → stacked → single |
| Ctrl+1 / Ctrl+2, Ctrl+Tab | Switch pane, switch tab |
| Alt+Shift+arrows | Resize the focused panel |
| Ctrl+Plus / Minus / 0 | Font size bigger / smaller / default |
| Ctrl+T | Switch theme |
| Ctrl+Shift+L | Line numbers on / off |
| Insert | Overwrite mode |
| Alt+Enter | Fullscreen |

In the explorer: arrows to move, Enter or Right to open, Left to close a folder or go to
its parent, F2 to rename, Delete to delete, F5 to refresh. One click opens a folder, a
double-click opens a file. Files changed by other programs reload when you switch back to
cedit.

## Status

Working and used daily, still growing. Next up: build integration (F9 runs `make` and jumps to errors). See [PLAN.md](PLAN.md) for the full
plan.

## Third-party

- [SDL3](https://libsdl.org) — zlib license (`vendor/SDL3`)
- [The Ultimate Oldschool PC Font Pack](https://int10h.org/oldschool-pc-fonts/) by
  VileR — CC BY-SA 4.0 (`fonts/`, baked into `src/font_data.c`)
- [stb_truetype](https://github.com/nothings/stb) — public domain / MIT, used only by the
  font baking tool (`tools/fontbake.c`)
