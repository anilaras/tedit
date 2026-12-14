# TEDIT

TEDIT is a dependency-light, single-process terminal workspace for Linux/POSIX and native Windows. One
TEDIT process can keep serial consoles running while other tabs edit text or
binary files. It uses `poll()`, `termios`, an internal VT/xterm screen model,
and its own cell renderer on POSIX; Windows uses native console and COM APIs.
`ncurses` and a shell are not required at runtime.

![TEDIT serial terminal view](Screenshot.png)

## Features

- `SERIAL`, `TEXT_EDITOR`, and `HEX_EDITOR` tabs in one 32-tab workspace
- Starts in a text editor when no file, text, or serial operand is supplied
- Built-in Open/Save As file browser with keyboard and mouse navigation,
  directory traversal, hidden-file toggle, and bounded listings
- Serial scrollback by rendered row, with colors and an anchored reading position
- Background serial I/O for inactive tabs, with independent settings,
  emulator state, RX/TX buffers, and capture logs
- Piece-table documents with 512 MiB file and 64 MiB undo-history limits
- Text editing with grapheme-safe movement, selection, cut/copy/paste,
  undo/redo, find/replace, go-to-line, indentation, bracket matching,
  horizontal/vertical scrolling, and insert/overwrite modes
- Mouse drag, double-click word, triple-click line selection, and autoscroll
- Per-tab line numbers, enabled by default and resized with the line count
- Per-tab brace folding with mouse gutter controls, `Ctrl+-`, and an Editor
  Settings toggle
- Visual text wrapping, enabled by default and independently switchable per
  text-editor tab in Editor Settings
- Binary editing with offset, HEX and ASCII columns, nibble/ASCII editing,
  insert/overwrite/delete, raw selection, search, and go-to-offset
- Atomic save with owner, group and mode preservation, file-change detection,
  symlink target preservation, `fsync()`, rename, and directory `fsync()`; files
  with several hard links or in a directory you cannot write are saved in place
  after a safety copy is written
- Recovery copies of unsaved buffers when TEDIT is ended by a signal, a closed
  terminal or an I/O failure, written to `~/.local/state/tedit/recovery`
  (`$XDG_STATE_HOME/tedit/recovery`); such exits print the copies' paths and
  return status 1. Suspending with `SIGTSTP` restores the terminal, and TEDIT
  redraws when resumed
- A bracketed paste is inserted without auto-indent and undone in one step
- UTF-8, UTF-8 BOM, UTF-16 LE/BE, original line-ending preservation, and
  optional `iconv` legacy encodings
- Built-in C, C++, Python, and Markdown syntax highlighting; C/C++/Python lint checks
- Optional bundled HTML syntax plugin with incremental tag, attribute,
  entity, comment, CDATA, and raw-text highlighting
- Bounded declarative syntax definitions and explicitly approved native syntax
  plugins
- Internal, binary-safe 64 MiB clipboard shared by all tab types, with optional
  Wayland/X11/macOS clipboard helpers
- Unicode 17.0 grapheme and width tables embedded in the executable
- Block and underline software cursors that remain visible without relying on
  the host terminal cursor

## Requirements and build

The primary target is Linux/POSIX with an ISO C17 compiler and `make`.

```sh
make debug
make test
./build/debug/tedit
```

For an optimized binary and installation:

```sh
make release
make install
```

`PREFIX` defaults to `/usr/local`; packaging can use `DESTDIR`.

```sh
make install PREFIX="$HOME/.local"
make install DESTDIR=/path/to/package-root
```

Native syntax plugins and legacy encodings are optional build capabilities:

```sh
make DLOPEN=0 ICONV=0 release
```

The serial terminal, UTF-8/UTF-16 editors, declarative syntax definitions, and
built-in syntax support continue to work in that build. On platforms where
`iconv` needs a separate library, pass it explicitly:

```sh
make ICONV_LIBS=-liconv release
```

The complete verification gate is:

```sh
make clean
make debug
make test
make sanitize
make lint
make format-check
```

## Windows (standalone EXE)

On Windows 10/11, build with a native MinGW-w64 GCC compiler:

```powershell
.\tools\build-windows.cmd
.\tedit.cmd
.\tedit.cmd --device COM3 --baud 115200
```

The executable is `build/windows-native/release/tedit.exe`. Copy that EXE
to another Windows computer and run it directly; MSYS2, WSL, a compiler,
and additional runtime DLLs are not needed there. A compiler on PATH is used
first; the build script also recognizes the usual MSYS2 UCRT64 compiler
location. Set `TEDIT_CC` to another native MinGW-w64 `gcc.exe` if needed.

```powershell
.\tools\build-windows.cmd -Configuration debug
.\tools\build-windows.cmd -Configuration test
```

Windows supports COM discovery, `COM1`/`COM12` operands, serial settings,
asynchronous RX/TX, mouse/keyboard input, Unicode paths, UTF-8/UTF-16 and
binary editing, and the native clipboard. The Windows build uses built-in
lint checks; optional external linters, native `.so` plugins and `iconv`
legacy encodings remain POSIX build capabilities. Declarative syntax
definitions and built-in highlighting work on both platforms.

The console runs in VT input mode, so bracketed paste from Windows Terminal is
inserted without auto-indent. Ctrl+C and Ctrl+Break ask to quit (with the
unsaved-changes prompt); closing the console window writes recovery copies.
Saving replaces files with `ReplaceFileW`, keeping ACLs, hidden/system
attributes, creation time and alternate data streams; read-only files save
like 0444 files on POSIX, and paths longer than 260 characters work. Serial
line errors (framing, parity, overrun) no longer close the port.

See [Windows build and verification](docs/windows.md) for details.

## Command-line use

Running `tedit` without operands opens a new text editor. Create a serial
terminal with `Ctrl+T`, or use the `+` menu and choose Serial.

Open a serial connection:

```sh
tedit --device /dev/ttyUSB0 --baud 115200 --data-bits 8 \
  --stop-bits 1 --parity none --flow none --dtr on --rts on
```

Open several files and direct text:

```sh
tedit --file main.c --file firmware.bin --text "temporary notes"
```

Load syntax extensions:

```sh
tedit --syntax-definition ./rust.tedit-syntax main.rs
tedit --syntax-plugin /absolute/path/to/company-language.so source.company
```

Build the bundled web syntax plugins. The HTML plugin highlights JavaScript
inside `<script>` and CSS inside `<style>` while preserving multiline lexer
state across mixed HTML documents:

```sh
make plugins
tedit --syntax-plugin "$PWD/build/plugins/tedit-html-syntax.so" index.html
```

The same lexer core is also available for standalone `.js` and `.css` files:

```sh
tedit \
  --syntax-plugin "$PWD/build/plugins/tedit-javascript-syntax.so" \
  --syntax-plugin "$PWD/build/plugins/tedit-css-syntax.so" \
  application.js styles.css
```

Separate Bash, PHP, and Twig plugins are also built. PHP preserves HTML/CSS/JS
highlighting around PHP tags; Twig preserves those contexts around
`{{ ... }}`, `{% ... %}`, and `{# ... #}`:

```sh
tedit \
  --syntax-plugin "$PWD/build/plugins/tedit-bash-syntax.so" \
  --syntax-plugin "$PWD/build/plugins/tedit-php-syntax.so" \
  --syntax-plugin "$PWD/build/plugins/tedit-twig-syntax.so" \
  build.sh index.php page.html.twig
```

Choose `Always trust + auto-load exact file` the first time each native plugin
is loaded. TEDIT then records its canonical path and automatically loads it on
later starts, so `--syntax-plugin` is no longer required. `Trust Once` remains
limited to the current process. If the shared object is rebuilt, replaced, or
moved, TEDIT does not run it silently; select the file again and approve its
new identity.

Options `--file`, `--text`, `--device` (`-d`), `--syntax-definition`, and
`--syntax-plugin` are repeatable. `-b`/`--baud` sets the serial baud rate,
`-h`/`--help` prints usage, and `--version` prints the version. `--encoding NAME` supplies the encoding for
ambiguous text. `--cursor block|underline` selects the input cursor style.
OSC52 publication is disabled by default and can be explicitly enabled with
`--osc52 on`.

Positional operands are classified as follows:

- an existing regular file opens as text or binary after content detection;
- a TTY character device opens as serial;
- a path-like missing operand becomes a new file target;
- remaining operands are joined with spaces into one unsaved text tab.

Use `--file`, `--text`, or `--device` when an operand is intentionally
ambiguous. Run `tedit --help` for all serial options.

## Tabs and controls

`Ctrl+T` creates a serial tab, `Ctrl+N` creates a text tab, and the `+` button
opens a Serial/Text/HEX chooser. `F8`/`F9` switch tabs, `F7` renames the active
tab, and `Ctrl+W` closes it. Scrolling the mouse wheel over the tab bar switches
to the previous or next tab; the active tab remains visible when the bar
overflows. Tab labels use variable widths and shorten long names with `...`
without hiding the close button. Dirty editor tabs prompt for Save, Discard,
or Cancel; quitting processes dirty tabs one at a time.

Serial tabs retain the established controls:

| Control | Serial action |
| --- | --- |
| `F1` | Help |
| `F2` | Ports |
| `F3` | Serial settings |
| `F4` | HEX Send dialog |
| `F5` | Refresh ports while Ports is open |
| `F6` | Capture log |
| `Ctrl+S` | Batch send |
| `Ctrl+O` | Connect/disconnect |
| `Ctrl+C` / `Ctrl+V` | Copy selection / send clipboard |
| `PageUp` / `PageDown` / wheel | Scroll RX history |
| `End` while in scrollback | Resume live follow |

`F1` through `F9` remain TEDIT actions even when the serial terminal has
input focus; they are never accidentally transmitted. `F10` through `F12`,
navigation keys, control keys, bracketed paste, xterm modifiers, CSI-u, and
modifyOtherKeys input are encoded for the serial peer.

Text and HEX editor controls:

| Control | Editor action |
| --- | --- |
| `Ctrl+S` / `Ctrl+Shift+S` | Save / Save As |
| `Ctrl+O` | Open |
| `Ctrl+F` / `Ctrl+H` | Find / replace |
| `Ctrl+G` | Go to line or byte offset |
| `Ctrl+Z` / `Ctrl+Y` | Undo / redo |
| `Ctrl+X/C/V/A` | Cut / copy / paste / select all |
| `F2` / `F3` / `F4` | Open / Save As / Find |
| `F5` | Toggle line numbers |
| `Ctrl+-` | Collapse/expand the current brace block |
| `F6` | Run lint |
| `F10` | Editor settings and syntax extension loader |
| `Shift+F6` / `Alt+F6` | Next / previous diagnostic |
| `Insert` | Insert/overwrite |
| `Tab` / `Shift+Tab` | Indent/unindent, or switch HEX/ASCII column |
| Arrows / `PageUp` / `PageDown` | Move; Up/Down and pages follow displayed rows when wrap is on |
| `Ctrl+P` | Command palette |
| `F1` | Editor help |
| `F7` / `F8` / `F9` | Rename tab / previous tab / next tab |
| `Ctrl+N` / `Ctrl+T` / `Ctrl+W` | New text tab / new serial tab / close tab |
| `Ctrl+Q` | Quit (prompts for each dirty tab) |
| `Ctrl+R` | Force a complete redraw |

See [editor behavior](docs/editor.md), [syntax and plugins](docs/syntax.md),
[controls](docs/controls.md), [architecture](docs/architecture.md), and
[security](docs/security.md) for details.

All function-key dialogs use clickable action buttons and a visible `Cancel`
button; their mouse actions mirror the corresponding keyboard choices.

## File and clipboard behavior

Open, Save As, and syntax extension loading use TEDIT's built-in file browser.
Arrow keys, Home/End, PageUp/PageDown, and the mouse select entries. Typing
selects the next filename with that prefix. Enter or Right opens a directory;
Enter or the Open/Save/Load button accepts a file. Backspace, Left, `Alt+Up`,
`Ctrl+U`, or the `[.. Parent]` button opens the parent directory. `F5` toggles
hidden entries. In Save As, `Tab` switches between the file list and the
filename field. Listings are bounded to prevent hostile or unexpectedly large
directories from exhausting memory.

Text files preserve their original BOM, encoding, and line endings. If a new
character cannot be represented in the original legacy encoding, saving stops
and offers UTF-8 conversion, Save As, or Cancel. If the file changed outside
TEDIT, saving offers Overwrite, Reload, Save As (the `Enter` default), or
Cancel. Opening the same
canonical file twice selects its existing tab.

Copy/paste always works through TEDIT's internal clipboard. When installed,
`wl-copy`/`wl-paste`, `xclip`, `xsel`, or `pbcopy`/`pbpaste` are executed
directly without a shell and integrated into the `poll()` loop. If none is
available or a helper fails, the internal clipboard remains usable.
`--osc52 on` additionally publishes copies up to 4 KiB through OSC52; TEDIT
does not query or accept clipboard data over OSC52. Text pasted into a
text tab takes the document's line-ending style; HEX tabs paste exact bytes.

## Safety notes

Serial bytes, files, syntax definitions, plugin output, linter output, and
clipboard data are treated as untrusted and bounded. Native syntax plugins are
the explicit exception: loading a `.so` runs arbitrary native code in the
TEDIT process. TEDIT never scans plugin directories and asks for Trust Once,
Always trust and auto-load this exact file, or Cancel. Persistent auto-loading
still verifies the complete stored file identity before every load.

Do not run TEDIT as root merely to open a serial device. Configure normal user
device access using the mechanism documented by your operating system.

## License

See [LICENSE](LICENSE). Embedded Unicode data is generated from the Unicode
Character Database under the Unicode data license noted in the generated
table.
