# Native Windows

TUICON targets Windows 10/11 consoles with VT output, including Windows
Terminal. The executable is an ISO C17 program built by MinGW-w64 GCC. It
uses Windows system APIs and system DLLs; it does not load an MSYS/Cygwin
runtime, start WSL, or require a shell.

## Build and run

From PowerShell or cmd in the repository:

```powershell
.\tools\build-windows.cmd
.\tuicon.cmd --device COM3 --baud 115200
```

The output is `build/windows-native/release/tuicon.exe`. The launcher runs
this exact output without changing the caller's current directory or PATH.
You can copy the EXE elsewhere and invoke it directly.

The build needs a native MinGW-w64 GCC toolchain. The script uses
`TUICON_CC`, then a compiler on PATH, then
`C:\msys64\ucrt64\bin\gcc.exe` if available. MSYS2 is one way to obtain a
compiler, and is only a build-time option. The POSIX/MSYS compiler is rejected.

```powershell
$env:TUICON_CC = 'C:\toolchains\mingw64\bin\gcc.exe'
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
With hardware flow control, the driver controls RTS for handshaking.

Each port owns its overlapped operations, completion events and fixed
read/write buffers. Partial writes remain queued until completion; cancellation
completes before buffers are freed. The event loop sleeps between readiness
checks. Console control events request cleanup on the main thread.

Keyboard and mouse records feed the same input decoder and actions used on
POSIX. This includes function keys, modified navigation keys, Unicode
characters, and mouse-wheel reports with partial wheel-delta accumulation.
The saved console modes, code pages, output translation, cursor visibility
and alternate screen are restored on controlled exit.

Scrollback stores rendered rows, preserves colors and keeps the viewport
anchored while new output arrives. PageUp/PageDown or wheel move three rows;
End returns to live output and Home selects the oldest available row while
browsing history. History is capped at 4096 rows and 262144 cells per serial
tab, whichever is smaller. Narrowing the terminal crops historical columns;
history does not reflow. Alternate-screen and partial scroll-region operations
do not enter normal terminal history. HEX browsing uses the bounded RX byte ring.

## Files and feature scope

Paths and command-line arguments are converted through UTF-16 Windows APIs.
Data files use binary streams, so CRLF, NUL and Ctrl+Z bytes are not changed
by the C runtime. File identity uses the volume/file ID, size and 100 ns
modification timestamp.

Saving writes and flushes a same-directory temporary file, preserves the
destination DACL, then publishes it with a same-volume Windows rename.
Windows permissions follow ACLs rather than POSIX mode bits; new files
inherit the target directory's ACL. Concurrent changes still raise the
existing save conflict prompt. Normal loading resolves symlink targets;
no-follow opens reject reparse points.

UTF-8, UTF-16, binary editing, built-in/declarative syntax, built-in lint and
native text/binary clipboard operations are available. Optional POSIX native
syntax plugins, persistent plugin trust stores, external lint processes and
iconv encodings are disabled in this Windows build.

## Verification

The native test target runs shared buffer, document, editor, decoder,
emulator and renderer tests, plus Windows checks for Unicode/binary file
round trips, overwrite conflict detection, COM-name validation and TX limits.
A hidden child console tests key/mouse decoding and restoration. A ConPTY
session starts the actual application, creates a serial tab, resizes and exits.

The normal Linux test and sanitizer targets remain available. Hardware
baud accuracy, device removal and electrical flow control require a physical
COM device or a virtual COM pair; software tests do not establish those.
