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
explicit file chosen through Editor Settings on first approval; directories
are never scanned.
Before `dlopen(RTLD_NOW | RTLD_LOCAL)`, TUICON shows the canonical path and
exact device/inode/size/mtime identity and asks:

- Trust Once
- Always trust and auto-load this exact file
- Cancel

Trust Once lasts only for the current process. Always stores the exact approval
mode `0600` under
`$XDG_CONFIG_HOME/tuicon/trusted-plugins` or
`$HOME/.config/tuicon/trusted-plugins`, and stores the canonical auto-load path
in the private `enabled-plugins` file beside it. Both files are written through
a mode `0600` temporary file, `fsync`, and atomic rename; the containing TUICON
configuration directory must be private and owned by the current user.

At every startup, TUICON reads only those explicitly registered paths and
rechecks the complete current identity before `dlopen`. Missing, moved,
rebuilt, replaced, or otherwise changed plugins are skipped and require a new
manual approval. There is no plugin-directory discovery or wildcard loading.
Metadata, line size, ABI version, callback result, span count, style, and every
returned offset/length are validated.

## Terminal restoration

Signal handlers only set flags. Controlled cleanup happens in normal code and
restores saved termios state, mouse mode, bracketed paste mode, physical cursor,
and alternate-screen state. Cleanup functions are idempotent.

Do not run TUICON as root to bypass serial permissions. Grant the normal user
the minimum device access appropriate for the operating system.
