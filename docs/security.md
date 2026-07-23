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
`fsync()`, mode preservation, atomic `rename()`, and directory `fsync()`.
TUICON records device/inode/mtime/size and requires an explicit decision if the
file changed. Symlink paths are resolved to their canonical regular-file target
before opening and the symlink itself is not replaced.

The built-in file browser used for documents and syntax extensions does not
invoke a shell. It canonicalizes directory changes and bounds both the entry
count and aggregate filename storage, so an unexpectedly large directory
cannot grow memory without a fixed limit.

Temporary linter snapshots are created with mode `0600` and removed after the
child completes, fails, or times out. Source files are never executed.

## Child processes

TUICON does not call `system()`, `popen()`, or a command shell. Optional
clipboard helpers and linters are launched with `fork()` plus `execvp()` and
fixed argument arrays. Pipes are nonblocking and handled by the main `poll()`
loop.

External lint is capped at 10 seconds and 1 MiB of output. Candidate tools are
Clang/cc/GCC for C/C++ and Ruff/Pyflakes for Python. Built-in lint remains
available without them.

## Native syntax plugins

Native `.so` plugins execute arbitrary code with the user's privileges inside
TUICON. They are loaded only from an explicit `--syntax-plugin` path or an
explicit file chosen through Editor Settings; directories are never scanned.
Before `dlopen(RTLD_NOW | RTLD_LOCAL)`, TUICON shows the canonical path and
exact device/inode/size/mtime identity and asks:

- Trust Once
- Always trust this exact identity
- Cancel

Persistent approvals are stored mode `0600` under
`$XDG_CONFIG_HOME/tuicon/trusted-plugins` or
`$HOME/.config/tuicon/trusted-plugins`. Any identity change requires approval
again. Metadata, line size, ABI version, callback result, span count, style,
and every returned offset/length are validated.

## Terminal restoration

Signal handlers only set flags. Controlled cleanup happens in normal code and
restores saved termios state, mouse mode, bracketed paste mode, physical cursor,
and alternate-screen state. Cleanup functions are idempotent.

Do not run TUICON as root to bypass serial permissions. Grant the normal user
the minimum device access appropriate for the operating system.
