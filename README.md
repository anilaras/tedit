# TUICON

TUICON is a small, dependency-free serial-terminal application for Linux and other POSIX systems. It provides a keyboard- and mouse-operable terminal user interface for connecting to serial Linux consoles, microcontrollers, and other UART devices—without `ncurses` or a shell subprocess.

It is designed for the practical serial-terminal workflow: choose a port, configure its line settings, type directly into the terminal, inspect received data, and optionally send buffered text or HEX payloads.

![TUICON running in a terminal: a colored top menu, a direct-input terminal panel, and a connection-status bar.](Screenshot.png)

## Highlights

- Direct interactive serial-terminal input for Linux console sessions
- ANSI/ECMA-48 colored TUI with mouse support and complete keyboard alternatives
- Port discovery for `/dev/ttyUSB*`, `/dev/ttyACM*`, and `/dev/ttyS*`
- Live serial settings: baud rate, data bits, parity, stop bits, flow control, DTR, and RTS
- Common baud rates from 50 to 921600 plus a custom baud-rate entry (1–4000000 on Linux)
- Independent Ports, Serial Settings, HEX, Batch Send, Capture Log, and Help panels
- Scrollable bounded receive history, live-follow mode, text wrapping, and a separate HEX dump view
- Buffered HEX and batch sending: content is validated/queued only after confirmation
- Optional capture logging in readable RX/TX HEX or length-framed raw-record format
- Up to eight independent terminal tabs, each with its own connection, settings, buffers, and capture log
- Safe VT/xterm-style emulation: serial escape sequences are interpreted only in TUICON's internal screen model

## Requirements

- A POSIX-like system; Linux is the primary target
- A C17 compiler such as GCC or Clang
- `make`
- A terminal with ANSI color support; UTF-8 box drawing improves the presentation
- Permission to access the target serial device

TUICON has no external runtime libraries and does not require `ncurses`.

## Build

Create a debug build:

```sh
make debug
./build/debug/tuicon
```

Create an optimized release binary:

```sh
make release
./build/release/tuicon
```

Install the optimized release binary (the default destination is `/usr/local/bin`):

```sh
make install
```

Choose a different prefix or a package staging directory when needed:

```sh
make install PREFIX="$HOME/.local"
make install DESTDIR=/path/to/package-root
```

Run the test suite and sanitizer build:

```sh
make test
make sanitize
```

## Command-line use

Open a serial device and apply its line settings immediately:

```sh
tuicon --device /dev/ttyUSB0 --baud 115200 --data-bits 8 --stop-bits 1 \
  --parity none --flow none --dtr off --rts off
```

The device may also be the final positional argument. `--cursor block` and `--cursor underline`
select the visible input-cursor style. Run `tuicon --help` for the complete option list.

## Quick start

1. Start TUICON from a terminal. The first tab is named `Terminal 1`.
2. Press `Ctrl+T` to create another independent terminal tab when needed.
3. Press `F2` to open **Ports** for the active tab.
4. Press `F5` to discover ports again if needed. The refresh item is shown only while Ports is open.
5. Select a device with `Up`/`Down` and press `Enter`, or click it, to connect.
6. Press `F3` to open **Serial Settings**. Select a row, then press `Enter` or click it to choose a value.
7. Click the Terminal panel or use `Tab` to focus it, then type directly to the connected device.

The lower status bar always reports connection state, active line configuration, RX/TX counts, and the latest status message. Connection state is written as text as well as indicated with color.

## Serial settings

The Serial Settings panel supports these options:

- Baud rate: 50, 75, 110, 134, 150, 200, 300, 600, 1200, 1800, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800, and 921600
- Custom baud rate: choose `Custom...`, type a decimal value, then press `Enter` or click **apply**
- Data bits: 5, 6, 7, or 8
- Parity: none, even, or odd
- Stop bits: 1 or 2
- Flow control: none, software (XON/XOFF), or hardware (RTS/CTS)
- Independent DTR and RTS combinations
- Text wrapping for the normal terminal view
- Input cursor: block or underline (select from **Serial Settings**)

On Linux, custom baud rates use the kernel `termios2` interface and accept values from 1 to 4000000. A device or driver can still reject an unsupported speed; TUICON reports that failure in the status bar. On non-Linux POSIX systems, only platform-supported standard rates are available.

## Keyboard and mouse controls

Every main mouse action has a keyboard path. Drag in the normal terminal panel to select text; selection is per tab and is copied when released. `Tab` and `Shift+Tab` move through visible top-bar controls and the terminal; `Enter` activates the focused item. In modal lists, use `Up`/`Down` and `Enter`; `Esc` cancels or closes the active panel.

| Control | Action |
| --- | --- |
| `F1` | Open/close Help (Terminal panel focused değilken) |
| `F2` | Open/close Ports |
| `F3` | Open/close Serial Settings |
| `F4` | Open/close buffered HEX mode |
| `F5` | Refresh the port list while Ports is open |
| `F6` | Open/close Capture Log |
| `F7` | Rename the active terminal tab |
| `F8` / `F9` | Previous / next terminal tab |
| `Ctrl+T` | Create a new terminal tab (maximum 8) |
| `Ctrl+W` | Close the active tab; asks for confirmation when connected |
| `Ctrl+O` | Connect or disconnect the selected port |
| `Ctrl+K` / `Ctrl+L` | Clear received terminal data in the active tab |
| `Ctrl+C` | Copy the active tab's selected terminal text |
| `Ctrl+V` | Send the active tab's copied selection to its serial port |
| `Ctrl+S` | Open/close Batch Send |
| `Ctrl+R` | Force a full redraw |
| `Ctrl+Q` | Quit and restore the local terminal |
| `PageUp` / `PageDown` / mouse wheel | Scroll received data |
| `End` | Return to live-follow mode |

When the normal Terminal panel has focus, TUICON forwards printable input and terminal keys to the serial peer:

- `Enter` sends carriage return (`CR`)
- `Backspace` sends `DEL`
- `Delete` sends `CSI 3 ~`
- Arrow keys, `Home`, and `End` follow the peer's normal or application-cursor mode
- `Insert`, `Delete`, `PageUp`, `PageDown`, and `F1`–`F12` are encoded as xterm-compatible sequences
- Shift, Alt, and Ctrl modifiers on cursor, navigation, and function keys use xterm CSI modifier encoding
- `Escape`, `Tab`, control keys, and pasted bytes are forwarded safely

Terminal panel focused iken `F1`–`F12` de seri cihaza iletilir. Yardım, port, ayar ve diğer
arayüz işlevleri için önce başka bir panele odaklanın veya fareyi kullanın.

## Sending data

### Direct terminal input

Use the main Terminal panel for interactive shells and serial consoles. Typed characters are queued immediately for the connected serial port.

### Batch Send

Press `Ctrl+S` to open Batch Send. Paste or type a command block, then press `Enter` to queue the complete block. Nothing is sent while composing it.

### HEX mode

Press `F4` to switch to a 16-byte-per-row offset/HEX/ASCII dump and a buffered HEX input field. Enter values such as `48 65 6c 6c 6f`, then press `Enter` to validate and queue them. Whitespace, commas, line breaks, and `0x` prefixes are accepted; invalid characters and odd digit counts are rejected.

## Capture logging

Press `F6` to configure capture logging for the active terminal tab. `Enter` starts or stops recording to `./tuicon-capture-tab-<id>.log`, created with mode `0600` when possible.

Two formats are available:

- **Text HEX records:** readable `RX` and `TX` records
- **Raw records:** `R` or `T`, a 32-bit big-endian length, then the exact bytes

Logging is opt-in. Treat capture files as sensitive because serial sessions can contain credentials or proprietary data.

## Device permissions

Do not run TUICON as root merely to open a serial device. Configure normal user access using your distribution’s documented device-permission mechanism (commonly a serial-device group), then reconnect or sign in again if required. The exact group name and rules differ between distributions.

## Safety and design notes

- TUICON does not spawn a shell, change device permissions, or require elevated privileges.
- Serial data is held in bounded buffers. VT/xterm control sequences are parsed in a bounded internal screen model and can never control the local terminal or its clipboard.
- The application uses non-blocking serial I/O and restores the local terminal, mouse mode, cursor, and alternate screen on exit.
- The receive history is bounded. It is intended for live sessions and recent scrollback, not long-term archival; use Capture Log when a full record is needed.

## Current limitations

- Port discovery is limited to `/dev/ttyUSB*`, `/dev/ttyACM*`, and `/dev/ttyS*`; manual path entry is not yet available.
- Configuration is not persisted between launches and automatic reconnect is not implemented.
- Unicode combining-character and full grapheme-cluster width handling are not complete yet; unsupported terminal protocols remain safely ignored rather than forwarded to the local terminal.
- Hardware flow control and modem-line support depend on the OS, USB/serial driver, and device.

## License

See [LICENSE](LICENSE).
