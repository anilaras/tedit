# Native Windows

TEDIT targets Windows 10/11 consoles with VT output, including Windows
Terminal. The executable is an ISO C17 program built by MinGW-w64 GCC. It
uses Windows system APIs and system DLLs; it does not load an MSYS/Cygwin
runtime, start WSL, or require a shell.

## Build and run

From PowerShell or cmd in the repository:

```powershell
.\tools\build-windows.cmd
.\tedit.cmd --device COM3 --baud 115200
```

The output is `build/windows-native/release/tedit.exe`. The launcher runs
this exact output without changing the caller's current directory or PATH.
You can copy the EXE elsewhere and invoke it directly.

The build needs a native MinGW-w64 GCC toolchain. The script uses
`TEDIT_CC`, then a compiler on PATH, then
`C:\msys64\ucrt64\bin\gcc.exe` if available. MSYS2 is one way to obtain a
compiler, and is only a build-time option. The POSIX/MSYS compiler is rejected.

```powershell
$env:TEDIT_CC = 'C:\toolchains\mingw64\bin\gcc.exe'
.\tools\build-windows.cmd -Configuration debug
.\tools\build-windows.cmd -Configuration test
```

`make windows` and `make windows-test` are convenience entry points for
Windows environments with make and PowerShell. Release output is optimized
and stripped. The build inspects imported DLLs when the toolchain includes
objdump and rejects non-system runtime dependencies.

## Serial and console behavior

Ports are enumerated from Windows' SERIALCOMM device mapping. Use names such
as `COM3` or `COM12`, including as positional operands. Opening a port is
exclusive; an application already using it must release it first. Settings
are applied through a DCB, including baud, data/stop bits, parity, software
or hardware flow control, and DTR/RTS. Drivers may reject unsupported settings.
The configured DTR and RTS levels are applied on every open and settings
change, as on POSIX; with hardware flow control the driver controls RTS for
handshaking. Framing, parity and overrun errors do not close the port: the
received bytes are passed through unchanged, as on POSIX. Only a failing
driver call, such as after device removal, disconnects the tab. Quitting
discards output still queued for the port, so a transmit held back by flow
control cannot delay exit.

Each port owns its overlapped operations, completion events and fixed
read/write buffers. Partial writes remain queued until completion; cancellation
completes before buffers are freed. The event loop sleeps between readiness
checks.

Console input uses VT input mode when the console supports it (Windows 10
conhost, Windows Terminal and other ConPTY hosts), so keys, mouse reports and
bracketed paste reach the same input decoder and actions as on POSIX. Where the
host brackets pastes (Windows Terminal does), pasted text is inserted as a
paste, without auto-indent. Consoles without VT
input deliver key records, which are translated to the same sequences.
Alt+numpad characters are accepted. Every read drains all queued console
records up to the caller's buffer, so typed or pasted bursts are processed in
batches rather than one key per screen update. Window size changes arrive as
console buffer-size events.

Ctrl+C and Ctrl+Break request a normal quit, including the unsaved-changes
prompt. Closing the console window, logoff and shutdown request emergency
cleanup: the main thread writes recovery copies of modified buffers and exits
while the control handler waits up to 3 seconds. The saved console modes, code
pages, output translation, cursor visibility and alternate screen are restored
on controlled exit. The clipboard is retried briefly when another application
holds it.

Scrollback stores rendered rows, preserves colors and keeps the viewport
anchored while new output arrives. PageUp/PageDown or wheel move three rows;
End returns to live output and Home selects the oldest available row while
browsing history. History is capped at 4096 rows and 262144 cells per serial
tab, whichever is smaller. Narrowing the terminal crops historical columns;
history does not reflow. Alternate-screen and partial scroll-region operations
do not enter normal terminal history. HEX browsing uses the bounded RX byte ring.

## Files and feature scope

Paths and command-line arguments are converted through UTF-16 Windows APIs.
Paths longer than `MAX_PATH` are converted to the `\\?\` form internally, so
they work even when the system long-path policy is off; displayed paths do not
carry the prefix. Data files use binary streams, so CRLF, NUL and Ctrl+Z bytes
are not changed by the C runtime. File identity uses the volume/file ID, size
and 100 ns modification timestamp. Directory entries whose names are not valid
UTF-16 are skipped.

Saving writes and flushes a same-directory temporary file, then replaces the
destination with `ReplaceFileW`. This keeps the destination's DACL, hidden and
system attributes, creation time and alternate data streams. The original
stays under a temporary backup name until the replacement succeeds, so a
failed save never removes it. Volumes without `ReplaceFileW` use a rename; on
volumes with ACLs, the destination DACL is copied first, and saving fails
rather than publishing a file with weaker permissions. New files inherit the
target directory's ACL. As with POSIX mode bits, a file with the read-only
attribute can be saved and stays read-only; the READ-ONLY indicator reflects
effective write access (attribute, ACLs, read-only volumes and shares).
Concurrent changes still raise the existing save conflict prompt.

Normal loading resolves symlink targets. No-follow opens reject symlinks,
junctions and other name-surrogate reparse points; files stored as reparse
points, such as deduplicated files, cloud placeholders and container overlays,
open normally.

UTF-8, UTF-16, binary editing, built-in/declarative syntax, built-in lint and
native text/binary clipboard operations are available. Optional POSIX native
syntax plugins, persistent plugin trust stores, external lint processes and
iconv encodings are disabled in this Windows build.

## Verification

The native test target runs shared buffer, document, editor, decoder,
emulator and renderer tests, plus Windows checks for Unicode/binary file
round trips, overwrite conflict detection, saving over read-only and hidden
files (attributes, alternate streams, creation time, no leftover temporary
files), effective write access, paths beyond MAX_PATH, unconvertible directory
names, reparse-point classification, COM-name validation, DCB modem-line and
flow-control mapping, console control events and TX limits. A hidden child
console tests VT and record key/mouse decoding, batched reads, split repeats
and surrogate pairs, Alt+numpad, Ctrl+Break and restoration. ConPTY sessions
start the actual application: one creates a serial tab, resizes and exits;
one sends a bracketed paste and a 2000-character typed burst, saves and checks
the file.

The normal Linux test and sanitizer targets remain available. Hardware
baud accuracy, device removal and electrical flow control require a physical
COM device or a virtual COM pair; software tests do not establish those.
