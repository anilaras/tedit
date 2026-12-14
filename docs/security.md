# Security

## Trust boundaries

Serial data, local terminal input, file contents, filenames, syntax
definitions, clipboard bytes, plugin metadata/spans, and linter output are
untrusted. All corresponding buffers, parsers, counts, paths, and timeouts are
bounded.

Serial OSC, DCS, APC, and PM strings are consumed only by the internal
emulator. Raw serial escapes are never written to the host terminal. Incoming
OSC52 is never honored. Outgoing OSC52 clipboard publication is disabled by
default; `--osc52 on` enables a bounded 4 KiB copy-only path. Platform
clipboard helpers are used only when available, and the internal clipboard
always remains the fallback.

## Files

File saves use a temporary file in the target directory, complete writes,
owner/group (`fchown`) and mode preservation, `fsync()`, atomic `rename()`,
and directory `fsync()`. TEDIT records device/inode/mtime/size and requires an
explicit decision if the file changed. Symlink paths are resolved to their
canonical regular-file target before opening and the symlink itself is not
replaced.

If replacing the inode would change the file's identity (hard links, an owner
or group the user cannot assign, e.g. editing another user's file via `sudo`
without root, a non-writable directory, a refused rename), TEDIT saves in
place: the target is reopened with `O_NOFOLLOW|O_NONBLOCK` and must still be
the same regular file, the complete new content is first made durable in a
recovery copy, space is reserved, and only then is the file overwritten and
truncated. In-place saves keep ACLs and extended attributes; the replacement
path keeps owner, group, and mode but not ACLs or extended attributes.

## Recovery copies

On a non-interactive exit (SIGTERM/SIGHUP/SIGINT, terminal hangup, terminal
I/O or `poll()` failure, Windows console close/logoff/shutdown) every dirty
editor tab is written before the terminal is restored, and the written paths
are printed to stderr afterwards. The directory is
`$XDG_STATE_HOME/tedit/recovery` (fallback `$HOME/.local/state/tedit/recovery`;
`%LOCALAPPDATA%\tedit\recovery` on Windows). Missing components are created
`0700`; the final directory is opened with `O_DIRECTORY|O_NOFOLLOW`, must be
owned by the effective user, and is tightened to `0700` if wider. Files are
created with `openat(O_CREAT|O_EXCL|O_NOFOLLOW)`, mode `0600`, named
`<sanitized basename>.<UTC timestamp>.<pid>[-n].tedit-recovery` (basename
restricted to `[A-Za-z0-9._-]`, never hidden), and `fsync()`ed. Only bounded
local file I/O is done and no memory is allocated for the copy.

## Capture logs and serial ports

Capture logs are opened with `O_NOFOLLOW|O_NONBLOCK|O_NOCTTY|O_CLOEXEC`, so a
symlink or FIFO planted under the log name is refused without blocking; the
result must be a regular file owned by the user, and new logs are `0600`.
HEX text records are split into 512-byte lines so no received bytes are lost.

The configured DTR/RTS state (default: deasserted) is applied on every open
and reconfigure, because Linux asserts both lines on `open()`. Command-line
operands are classified without opening devices (`S_ISCHR` plus the resolved
`tty*`/`cu.*`/`rfcomm*`/`/dev/pts/` name), so classification cannot pulse
modem lines or trigger device side effects.

The built-in file browser used for documents and syntax extensions does not
invoke a shell. It canonicalizes directory changes and bounds both the entry
count and aggregate filename storage, so an unexpectedly large directory
cannot grow memory without a fixed limit.

Temporary linter snapshots are created with mode `0600` and removed after the
child completes, fails, or times out. Source files are never executed.

## Windows backend

Native Windows file handles are non-inheritable and use binary I/O.
No-follow opens reject reparse points. File identity uses volume/file IDs,
size and high-resolution modification time. Saved bytes are flushed before
same-volume replacement; existing destination DACLs are copied to the temporary
file before publication. New files inherit their directory's Windows ACL.

COM paths are restricted to bounded, validated port names before creating
the device path. Read/write buffers outlive pending overlapped I/O and are
freed only after cancellation has completed. Console-control callbacks only
request shutdown; the main flow restores the saved console modes and code
pages. The Windows clipboard validates format sizes and Unicode input before
allocating within the existing clipboard bound.

The native build has no MSYS runtime and disables the optional POSIX plugin
loader, persistent plugin trust store, and external process helpers.
[Windows details](windows.md) describe the supported features and tests.

## Child processes

TEDIT does not call `system()`, `popen()`, or a command shell. Optional
clipboard helpers and linters are launched with `fork()` plus `execvp()` and
fixed argument arrays. Pipes are nonblocking, close-on-exec on both ends
before `fork()`, and handled by the main `poll()` loop. A helper's stdin,
stdout, and stderr are its data pipe or `/dev/null`, never the TUI terminal;
children restore the default SIGPIPE disposition and an empty signal mask.
TEDIT itself ignores SIGPIPE, does not write to a helper pipe after `poll()`
reported POLLERR/POLLHUP, and treats a copy helper that exits before reading
all bytes as a failed copy.

External lint is capped at 10 seconds and 1 MiB of output. Candidate tools are
Clang/cc/GCC for C/C++ and Ruff/Pyflakes for Python. Built-in lint remains
available without them.

## Native syntax plugins

Native `.so` plugins execute arbitrary code with the user's privileges inside
TEDIT. They are loaded only from an explicit `--syntax-plugin` path or an
explicit file chosen through Editor Settings on first approval; directories
are never scanned.
Before `dlopen(RTLD_NOW | RTLD_LOCAL)`, TEDIT shows the canonical path and
exact device/inode/size/mtime identity and asks:

- Trust Once
- Always trust and auto-load this exact file
- Cancel

Trust Once lasts only for the current process. Always stores the exact approval
mode `0600` under
`$XDG_CONFIG_HOME/tedit/trusted-plugins` or
`$HOME/.config/tedit/trusted-plugins`, and stores the canonical auto-load path
in the private `enabled-plugins` file beside it. Both files are written through
a mode `0600` temporary file, `fsync`, and atomic rename; the containing TEDIT
configuration directory must be private and owned by the current user.

At every startup, TEDIT reads only those explicitly registered paths and
rechecks the complete current identity before `dlopen`. Missing, moved,
rebuilt, replaced, or otherwise changed plugins are skipped and require a new
manual approval. There is no plugin-directory discovery or wildcard loading.
Metadata, line size, ABI version, callback result, span count, style, and every
returned offset/length are validated.

Every load (Trust Once, Always, and auto-load) verifies the approved identity
on an open descriptor before any plugin code can run. TEDIT opens the plugin's
directory, opens the file inside it with `O_RDONLY | O_NOFOLLOW | O_CLOEXEC`,
and compares the descriptor's `fstat()` device/inode/size/mtime with the
approved identity. The file must be a regular file owned by the current user or
root. A symlink, a replaced or rebuilt file, or any other change is rejected
before `dlopen`, so ELF constructors of an unapproved file never run.

- **Linux** (`/proc/self/fd` available): TEDIT loads the verified descriptor
  itself through `/proc/self/fd/N`, so the file that was checked is the file
  that is mapped; renaming or replacing the path afterwards has no effect. If
  the file is writable by its group or by other users, TEDIT first copies the
  verified descriptor into a private `memfd_create()` file, confirms that the
  original's identity did not change during the copy (a write by anyone other
  than the owner or root updates mtime), and loads the private copy. Where a
  private copy cannot be made, such a file is refused. The descriptor stays
  open while the plugin is loaded so its `/proc/self/fd` name cannot be reused
  for a different file.
- **Other POSIX systems**: `dlopen` must use the canonical path. TEDIT then
  additionally requires that neither the file nor its directory is writable by
  group or other users and that the directory is owned by the current user or
  root, and re-verifies both the open descriptor and the path immediately after
  `dlopen`, unloading the plugin on any mismatch. The owner of the file or
  directory (the user or root) is trusted not to swap the file during that
  window.
- **Windows**: the native plugin loader is disabled.

After `dlopen`, the open file and the canonical path are checked again and the
plugin descriptor (ABI version and metadata) is validated before the plugin is
accepted.

## Terminal input

Local terminal input is decoded by a bounded parser. CSI and SS3 sequences
always end at their final byte, so unknown keys and terminal replies (device
attributes, cursor reports, focus events) are discarded as one unknown event
and never consume or reinterpret later keystrokes. Sequences longer than the
128-byte buffer are discarded at their final byte. Mouse coordinates are parsed
with overflow checks and limited to 10000. Input is never dropped: the main
loop reads only as many bytes as the event queue is guaranteed to hold, and a
bracketed-paste end marker is recognized wherever read boundaries split it. A
pending Esc becomes a standalone Escape key once no byte has extended it for
the 50 ms poll interval, measured with the monotonic clock even while serial
ports are busy.

## Serial terminal emulation

The serial emulator clamps every CSI parameter to the current grid before
moving the cursor or editing cells, and clamps saved cursors and scroll regions
when the grid is resized. CAN and SUB abort a sequence, ESC inside a sequence
or an unterminated OSC/DCS/APC/PM string starts a new escape, and CSI sequences
with unsupported private markers, sub-parameters or intermediate bytes are
ignored rather than executed as their plain form.

## Terminal restoration

Signal handlers only set flags. Controlled cleanup happens in normal code and
restores saved termios state, mouse mode, bracketed paste mode, physical cursor,
and alternate-screen state. Cleanup functions are idempotent. SIGTSTP restores
the terminal before the process stops; SIGCONT re-enters raw mode and redraws.
The terminal is restored before serial ports are closed, and ports discard
stalled output first, so shutdown cannot hang on hardware flow control.

Do not run TEDIT as root to bypass serial permissions. Grant the normal user
the minimum device access appropriate for the operating system.
