# Architecture

`TeditApp` owns a bounded array of 32 `TeditTab` values. A tab has a
`TeditTabKind` discriminator and an anonymous union: serial tabs own
`TeditSerial` plus `TeditTerminalEmulator`; text and HEX tabs own
`TeditEditor`. Code checks the discriminator before accessing the union.

## Event loop

The single-process, single-threaded loop in `app.c` uses `poll()` for:

- local terminal input;
- every connected serial descriptor, including inactive tabs;
- active external linter output pipes;
- active system clipboard helper pipes.

Signals only set `sig_atomic_t` flags (one per event, so a signal arriving
while the flags are taken is never lost). `tedit_terminal_take_signals()`
returns the `TEDIT_TERMINAL_SIGNAL_*` bits from `terminal.h`, shared by the
POSIX and Windows backends:

| Bit | Name | Source | Main-loop action |
| --- | --- | --- | --- |
| 1 | `RESIZE` | SIGWINCH, console resize | refresh size, resize renderer |
| 2 | `TERMINATE` | SIGTERM, SIGHUP, SIGINT, console close/logoff/shutdown | non-interactive exit |
| 4 | `QUIT_REQUEST` | Windows Ctrl+Break | same path as Ctrl+Q (dirty prompts) |
| 8 | `RESUMED` | SIGCONT | re-enter raw mode/alternate screen, full redraw |
| 16 | `SUSPEND` | SIGTSTP (POSIX) | restore terminal, `raise(SIGSTOP)` |

SIGPIPE is ignored; helper children restore `SIG_DFL` before `exec`.

Non-interactive exits (TERMINATE, terminal hangup, `poll()`/input/render
failure) go through `tedit_app_request_exit()`. The interactive quit only
finishes after every dirty editor tab was saved or discarded, so any tab still
dirty at shutdown is written to a recovery copy (see `docs/security.md`). The
shutdown order is: recovery copies, terminal restore, serial ports closed
(`tcflush(TCOFLUSH)` first, so a port stalled by flow control cannot delay exit),
remaining cleanup, then the recovery report on stderr. Such exits return
status 1. Termios, mouse reporting, bracketed paste mode, cursor state, and the
alternate screen are restored on every controlled exit.

Input flows through:

```text
decoder -> context-specific UI mapping -> TeditAction -> app mutation
```

Serial and editor widgets never manipulate each other's state. Shared actions
cover keyboard, mouse, top-bar, help, and command-palette routes.

## Native Windows and serial history

Windows builds select `terminal_windows.c`, `serial_windows.c`,
`event_loop_windows.c`, and `system_clipboard_windows.c`. The small
`windows_compat.h`/`platform_windows.c` adapter provides the shared file
modules with UTF-8 paths, binary file descriptors, canonical identity and
safe replacement. POSIX continues to use poll, termios and its existing
helper processes.

Windows serial state is allocated separately from movable tabs, so overlapped
I/O buffers and events keep stable addresses. A bounded descriptor table is
owned by the single event-loop thread. The Windows wait adapter watches
console/completion events and periodically checks receive queues while sleeping
between checks. Native builds disable the optional POSIX plugin loader and
external lint tools; built-in lint still runs.

The VT model owns a bounded ring of rendered history rows (maximum 4096
rows/262144 cells). Only full-screen upward scrolling of the primary screen
adds history. A paused viewport advances its offset with incoming rows,
including when the ring is full. The same cell accessor renders and copies
history, preserving styles and avoiding partial escape-sequence replay.

## Documents and files

`TeditDocument` is a bounded piece table over immutable original and append
buffers. Edits store before/after data and state IDs for undo/redo and
save-point-aware dirty tracking. CRLF split across piece boundaries is counted
as one line ending.

Default limits are 512 MiB per document and 64 MiB per undo history. Checked
arithmetic guards capacities. When accumulated append storage reaches its
bounded compaction threshold, the table is rebased without changing content.

`TeditFileInfo` records canonical path, user-visible path, encoding, BOM,
mode, device, inode, size, and nanosecond mtime. Saving encodes into memory,
writes a same-directory temporary file completely, restores owner/group
(`fchown`) and mode, calls `fsync()`, atomically renames, then synchronizes
the directory. On POSIX, when a new inode would change the file's identity
(more than one hard link, owner/group cannot be kept, directory not writable,
rename refused), the save overwrites the file in place instead: the new bytes
are first written and `fsync()`ed to a private recovery copy, growth is
reserved with `posix_fallocate()`, then the file is rewritten from offset zero,
truncated, and `fsync()`ed; the recovery copy is removed on success and kept
(and named in the error) on failure. A changed identity is surfaced as a
conflict rather than overwritten silently.

## Text, HEX, and rendering

Text editing is byte-backed UTF-8, but cursor and selection movement use
bounded Unicode 17.0 extended grapheme clusters. Generated internal tables
cover UAX #29 grapheme properties, Indic conjunct rules, extended pictographs,
XID word characters, and East Asian width. Renderer cells hold up to 64 UTF-8
bytes and a 0/1/2-cell display model; abnormally longer clusters are split at
the documented bound.

The HEX editor uses the same document and undo machinery but exposes byte
offsets, nibble state, ASCII focus, and raw selections.

The renderer compares current and previous cell frames and writes changed
cells through bounded output batches. Selection is reverse+underline. The
physical terminal cursor stays hidden; block and underline cursors are drawn
once into the cell frame.

## Syntax, lint, and clipboard

Built-in and declarative lexers are incremental across lines. Per-line syntax
state is invalidated by document state ID. Native plugins receive bounded line
input and return validated spans through ABI v1.

Lint first runs built-in checks, then optionally starts an external tool using
`fork()`/`execvp()` without a shell. A mode-0600 snapshot is the only file
passed to the tool. Output, time, and diagnostic counts are bounded.

The application clipboard is global and binary-safe. Optional platform helper
processes run asynchronously; completion is associated with a stable tab ID so
closing or switching tabs cannot paste into the wrong document.

## File browser

`TeditFileBrowser` is a single application-owned modal overlay. It records the
stable ID of the editor tab and a purpose discriminator: document Open,
document Save As, declarative syntax definition, or native syntax plugin. The
selected path therefore returns only to the initiating operation and tab. The
browser uses `opendir()`, `readdir()`, and `fstatat()` directly without a shell
or external GUI. Entry count and aggregate filename memory are bounded;
directory changes are canonicalized before a listing replaces the current
one.
