# cedit

A text editor for C with the look of Turbo C++ from the 90s: blue screen, double-line
frames, IBM PC fonts. It's a real desktop app with its own window (SDL3), uses the normal
keys you already know (Ctrl+S, Ctrl+C, Ctrl+Z…), and runs on Windows, Linux and macOS.

![cedit, Classic theme, four cursors editing at once](docs/classic.png)

![cedit, Dark theme, two panes side by side](docs/dark.png)

![cedit, Visual C++ theme, white panes in gray 3D windows](docs/visual.png)

![cedit, Visual Studio theme, folded functions](docs/studio.png)

## Features

- **The look**: two bitmap fonts, the authentic **IBM** XGA one and the modern
  **Terminus** (F1 > *Font*), resizable with Ctrl+Plus/Minus or Ctrl+wheel. Four themes: **Classic** (navy blue),
  **Dark** (light gray on black, soft colors), **Visual C++** (white paper in gray 3D windows with
  title bars, like Microsoft's editors of the late 90s) and **Visual Studio** (modern: flat dark panels, a purple
  accent, functions, types and macros in their own colors, like Visual Studio 2022). DOS-style blinking
  underscore cursor, or an upright line in the last two.
- **No menus, no status bar**: just framed panes. Tabs sit in each pane's top border; line,
  column, file type and line endings in the bottom border.
- **Explorer** sidebar with a folder tree, **tabs**, and **split** panes (side by side or
  stacked), resizable with the mouse or Alt+Shift+arrows.
- **Editing**: undo/redo, selections, system clipboard, incremental find with match count,
  syntax highlighting (C, Python, Makefiles, Markdown, JSON, INI/TOML, shell), overwrite mode, Shift+wheel scrolls sideways.
- **C comfort**: auto-indent after `{`, `}` lines up with its `{`, matching bracket
  highlight and jump, toggle comment, indent/outdent selected lines, smart Home,
  Backspace removes a whole indent level, Tab follows the file's tabs-or-spaces style.
- **Python**: highlighting (docstrings, f-strings, decorators), indent after `:` and out
  after `return`/`pass`/`break`, `else:`/`elif`/`except`/`finally` line up with their block
  when you type the colon, keyword completion; F9 checks the syntax, Ctrl+F9 runs the file,
  and F8 walks the traceback.
- **Errors as you type**: a second after you stop typing, cedit runs the compiler's syntax
  check (`gcc -fsyntax-only`, or Python's parser) in the background and shows each message at
  the end of its line. Errors from F9 show there too. See [Inline errors](#inline-errors).
- **Git change marks** in the left border: lines added, changed and deleted since the last
  commit. F7 / Shift+F7 jump between them.
- **Go to symbol** (Ctrl+Shift+G): the functions, types and globals of the file, C and Python.
- **Vim keys**, if you want them (off by default; F1 > *Toggle Vim Mode* or `vim_mode=1`).
  See [Vim mode](#vim-mode).
- **Command palette** (Ctrl+Shift+P or F1) with every command, **quick open** (Ctrl+P),
  Go to Line, Save As, Replace, and new/rename/delete in the explorer, in Turbo-style
  dialogs with drop shadows.
- **C code sense, no clangd**: a small built-in C parser indexes the folder (and the headers
  it includes, wherever they are, plus the C library). After `.` or `->` it lists the
  struct's members with their types; completion shows each function's prototype and each
  variable's type; inside a call, a line above the cursor shows the parameters with the
  current one highlighted (Esc hides it, Ctrl+Shift+Space brings it back). It parses about
  120 MB of C a second and gets 95-98% of member lists right in cedit and SDL (none wrong;
  the rest it leaves out, e.g. inside macros). **F12 goes to the definition** of the name at
  the cursor (a function's body, a struct member, a local, a macro...); F12 again goes to the
  prototype, and Alt+Left / Alt+Right go back and forward.
- **Find in files** (Ctrl+Shift+F): every matching line in the folder, listed in the bottom
  panel; Enter or F8 opens each one.
- **Replace in files** (Ctrl+Shift+H) lists every place first. Space leaves one out, F a whole file,
  Ctrl+Enter replaces the rest. A file that changed in the meantime is left alone, and F1 >
  *Undo Replace in Files* puts everything back.
- **Rename symbol** (F2, C): a local is renamed right away; a function, global, type, macro or
  struct member first shows the list of its uses in the whole folder. Other things with the same
  name are left out, and doubtful places (comments, members of an unknown type) are listed unticked.
- **Folding** (Ctrl+Shift+[ and ], or a click next to the line number): `{ }` blocks, Python and
  other indented blocks, Markdown and INI sections, long comments.
- **Line editing**: move lines up/down, duplicate, delete, with any number of cursors.
- **Tidy saves**: trailing spaces are removed and a final line break is added when saving
  (both can be turned off in the settings; Undo brings the spaces back).
- **CRT effect** (off by default): scanlines, a soft glow and dark corners. F1 > *View:
  Toggle CRT Effect*, or `crt_effect=1` in the settings.
- **Multiple cursors**: Ctrl+D (next occurrence), Alt+click, Ctrl+Alt+Up/Down.
- **Build and run** with F9 / Ctrl+F9; errors are listed in a panel and F8 jumps to them.
- **Never lose work**: crash-safe saves, and if cedit or the computer crashes, unsaved
  changes are offered back the next time it starts.
- **Picks up where you left off**: reopens the files and splits you had in each folder;
  recent files (Ctrl+R) and folders (Ctrl+Shift+O).
- **Settings file** you can edit inside cedit (F1 > *Open Settings*); it applies on save.
- **Big files** are fine: a 50 MB, 600,000-line file opens, searches and edits without lag.
- **Build and run**: F9 builds, Ctrl+F9 builds and runs, with the output in a panel at the
  bottom. Compiler errors are highlighted; F8 (or Enter, or a double-click) opens the file
  at the error. See [Building your code](#building-your-code).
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
make test           # unit tests (gap buffer, undo/redo, find, C code sense)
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
| Ctrl+P (or Ctrl+O) | Open a file by name (recent files first) |
| Ctrl+R | Open a recent file |
| Ctrl+Shift+O | Open a folder (with the files you had open there) |
| Ctrl+Shift+P (or F1) | Command palette: every command, searchable |
| Ctrl+N / Ctrl+Shift+N | New file / new folder |
| Ctrl+G | Go to line |
| Ctrl+Shift+G | Go to symbol: a function, type or global in this file |
| Ctrl+Z / Ctrl+Y | Undo / redo |
| Ctrl+X / C / V / A | Cut / copy / paste / select all (no selection: whole line) |
| Shift + movement keys | Select |
| Ctrl+F, F3 / Shift+F3 | Find, next / previous match |
| Ctrl+H | Replace (Enter: one, Ctrl+Enter: all) |
| Ctrl+Shift+F | Find in files (results in the bottom panel, F8 / Enter open them) |
| Ctrl+Shift+H | Replace in files (Space: leave one out, Ctrl+Enter: replace) |
| F2 | Rename the C name at the cursor everywhere |
| Ctrl+Shift+[ / ] | Fold / unfold the block at the cursor (all: F1 > Fold All) |
| F12 | Go to definition (again: the prototype); on an `#include` line, open the header |
| F7 / Shift+F7 | Next / previous change since the last git commit |
| Alt+Left / Alt+Right | Back / forward (after F12, F8, Go to Line) |
| Ctrl+Alt+Shift+Up / Down | Move lines up / down |
| Ctrl+Shift+D / Ctrl+Shift+K | Duplicate lines / delete lines |
| F9 / Ctrl+F9 | Build / build and run (press again to stop) |
| F8 / Shift+F8 | Next / previous error (from the build, else the inline errors) |
| Ctrl+J or Ctrl+` | Output panel: go to it, press again to hide it |
| Ctrl+D | Select word, then add the next occurrence as a new cursor |
| Ctrl+Alt+Up / Down, Alt+click | Add a cursor |
| Esc | Close find / back to one cursor / clear selection |
| Ctrl+Left / Right, Ctrl+Backspace / Delete | Move / delete by word |
| Ctrl+Up / Down | Jump to the previous / next blank line (block by block) |
| Alt+Up / Down | Scroll without moving the cursor |
| Shift+wheel | Scroll sideways (a tilting wheel or a touchpad swipe works too) |
| Ctrl+Space | Completion (opens by itself while typing, and after `.` `->` in C) |
| Ctrl+Shift+Space | Show the parameter hint again |
| Ctrl+/ | Comment / uncomment lines |
| Tab / Shift+Tab (lines selected) | Indent / outdent |
| Ctrl+Shift+\ | Jump to the matching bracket |
| Ctrl+E | Explorer ↔ editor |
| Ctrl+B | Show / hide explorer |
| Ctrl+\ | Split: side by side → stacked → single |
| Ctrl+1 / Ctrl+2, Ctrl+Tab | Switch pane, switch tab |
| Alt+Shift+arrows | Resize the focused panel |
| Ctrl+Plus / Minus / 0 | Font size bigger / smaller / default |
| Ctrl+T | Next theme |
| Ctrl+Shift+L | Line numbers on / off |
| Insert | Overwrite mode |
| Alt+Enter | Fullscreen |

In the explorer: arrows to move, Enter or Right to open, Left to close a folder or go to
its parent, F2 to rename, Delete to delete, F5 to refresh. One click opens a folder, a
double-click opens a file. Files changed by other programs reload when you switch back to
cedit.

## Building your code

F9 saves your files and runs the build command in the explorer's folder; Ctrl+F9 also runs
the program afterwards. Without any setup:

| Current file | Build (F9) | Run (Ctrl+F9) |
|---|---|---|
| Python (`.py`) | `python -m py_compile $file` (a syntax check) | `python -u $file` (`python3` off Windows) |
| Other, folder has a `Makefile` | `make` | `make run` if the Makefile has a `run` target |
| Other, no Makefile | `gcc -Wall -g -o $dir/$name $file` (g++ for C++ files) | the program just built |

To use your own command, open the palette (F1) and choose **Build: Set Build Command** (or
**Set Run Command**), e.g. `gcc -o main main.c`. Each project folder remembers its own
commands. In a command, `$file` is the current file, `$name` its name without the
extension and `$dir` its folder; leave it empty to go back to the default. Commands run
through the system shell, so `&&` and pipes work.

The program's output shows in the panel. It can't read keyboard input there (`scanf` gets
end-of-file; Python's `input()` too), so run interactive programs from a terminal.

## Inline errors

For C, C++ and Python files, if `gcc` / `g++` / `python` is on the PATH. The check runs on a copy
of the text, so nothing has to be saved. cedit finds the project's header folders by itself,
but it doesn't know the flags in your Makefile: if a header can't be found it says so, and
only F9's errors are shown. Code that needs `-D` flags may show errors a real build doesn't
have. Headers themselves aren't checked. A message that doesn't fit next to the code shows in
the bottom border when the cursor is on its line.

Turn it off with F1 > **View: Toggle Inline Errors** (`inline_errors=0`), and the change marks
with F1 > **View: Toggle Git Change Marks** (`git_marks=0`).

## Vim mode

Off by default. Turn it on with F1 > **Edit: Toggle Vim Mode**, or `vim_mode=1` in the
settings. The pane's bottom border shows the mode (NORMAL, INSERT, VISUAL, V-LINE) and
the keys of a command being typed.

- **Modes**: `i a I A o O` (with auto-indent), `v V`, Esc or Ctrl+[ back to normal.
- **Motions**, with counts: `h j k l w b e ge W B E 0 ^ $ g_ gg G { } % f t F T ; , H M L`,
  Enter, `+ -`, Ctrl+D / Ctrl+U, Ctrl+E / Ctrl+Y.
- **Operators** with any motion or text object: `d c y > < g~ gu gU`, doubled for lines
  (`dd`, `cc`, `>>`...). Text objects: `iw aw iW aW i" a" i' a' i( a( i[ i{ i< ip ap`
  (`b` and `B` too).
- **Edits**: `x X s S D C Y p P J r ~ u` Ctrl+R, and `.` repeats the last change (with
  what you typed after it). A change plus its typing is one undo step.
- **Jumps**: `]c [c` next / previous git change, `]d [d` next / previous inline error.
- **Folds**: `zc zo za zM zR`.
- **Search**: `/ ? n N * #` (plain text, smart case, wraps around).
- **Commands**: `:w :q :q! :wq :x ZZ ZQ :wa :qa :e file :e! :123 :s/old/new/g` (plain
  text; with `%`, `'<,'>` or a line range) `:sp :vs :only :bn :bp gt gT :set nu :make`.
- Yanks go to the system clipboard too, and `p` pastes what another program copied.
- In normal mode cedit's Ctrl shortcuts still work (Ctrl+S, Ctrl+P, F1...), except
  Ctrl+R, D, U, E and Y, which are vim's. Insert mode is cedit's own editing, completion
  included.

Not there: regular expressions, named registers, marks, macros, `:g`, block visual mode.

## Settings

F1 > **Open Settings** opens `settings.ini` in the editor; saving it applies the changes
right away. It holds the theme, font, font size, tab width, line numbers, autocomplete, trimming
trailing whitespace and adding a final line break on save, inline errors, git marks, CRT effect, cursor blink, whether
to reopen the last session, and the window size. It lives in
`%APPDATA%\cedit` on Windows, `~/.local/share/cedit` on Linux and `~/Library/Application
Support/cedit` on macOS, next to the recent files lists and `projects.ini` (per-folder build
commands and sessions).

Unsaved changes are copied to `swap/` in that folder every couple of seconds. After a
crash, cedit asks whether to recover them; Undo then brings back the version on disk.

## Status

All planned milestones are done and it is used daily. See [PLAN.md](PLAN.md) for the plan
and what might come later.

## Third-party

- [SDL3](https://libsdl.org) — zlib license (`vendor/SDL3`)
- [The Ultimate Oldschool PC Font Pack](https://int10h.org/oldschool-pc-fonts/) by
  VileR — CC BY-SA 4.0 (IBM XGA 12x20 in `fonts/`, baked into `src/font_data.c`)
- [Terminus Font](https://terminus-font.sourceforge.net) by Dimitar Toshkov Zhekov — SIL
  Open Font License 1.1 (`fonts/terminus/`, baked into `src/font_data.c`)
- [stb_truetype](https://github.com/nothings/stb) — public domain / MIT, used only by the
  font baking tool (`tools/fontbake.c`)
