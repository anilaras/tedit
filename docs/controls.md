# Controls

## Workspace

- With no operands, TEDIT starts with a new text editor
- `Ctrl+T`: new serial tab
- `Ctrl+N`: new text tab
- `+`: choose a new Serial, Text, or HEX tab
- `F7`: rename active tab
- `F8` / `F9`: previous / next tab
- Wheel over the tab bar: previous / next tab (not while a dialog is open)
- `Ctrl+W`: close active tab
- `Ctrl+Q`: quit
- `Ctrl+R`: force complete redraw

The maximum is 32 tabs across all types. Inactive serial tabs continue to
receive and transmit data. Tab labels grow with their titles up to a bounded
width; longer titles are shortened with `...` while the close `x` remains
visible.

## Serial tabs

- `F1`: help
- `F2`: Ports
- `F3`: Serial Settings
- `F4`: HEX Send dialog
- `F5`: refresh while Ports is open
- `F6`: Capture Log
- `Ctrl+O`: connect/disconnect
- `Ctrl+S`: Batch Send
- `Ctrl+C` / `Ctrl+V`: copy selection / send clipboard
- `Ctrl+K` or `Ctrl+L`: clear RX view
- `PageUp`, `PageDown`, wheel: scroll
- `End` while in scrollback: live follow
- `Home` while in scrollback: oldest retained row

`F1`-`F9` are always application actions. Other terminal keys are encoded for
the peer, including xterm modifier sequences, CSI-u, modifyOtherKeys, cursor
application mode, bracketed paste content, and `F10`-`F12`.

When scrolling RX history, the terminal enters a `scrollback` view and keeps
receiving data in the background. Scrolling moves rendered rows, including short
lines, and preserves their colors. The reading position stays anchored as new
rows arrive until the bounded history evicts them. `End` returns to the live
emulated terminal; at the live position Home/End are sent to the peer. Copying
a selection uses the displayed cells, including when browsing history.

The Ports, Serial Settings, HEX Send, Capture Log, Help, Rename, and Batch
Send dialogs expose the keyboard operations as mouse buttons and include a
clickable `Cancel` button.

## Text editor

- Left/Right: move by grapheme
- Up/Down: move by displayed row when text wrap is on (by line when it is off),
  keeping the column
- `Ctrl+Left` / `Ctrl+Right`: move by word
- `Home` / `End`: line start/end
- `Ctrl+Home` / `Ctrl+End`: document start/end
- `PageUp` / `PageDown`: move one screen of displayed rows
- Add `Shift` to movement: extend selection
- Drag: select; double-click: word; triple-click: line
- `Ctrl+A/X/C/V`: select all, cut, copy, paste
- `Ctrl+Z` / `Ctrl+Y`: undo/redo
- `Ctrl+S`: save
- `Ctrl+Shift+S`: Save As on terminals that report the modifier
- `Ctrl+O`: open
- `Ctrl+F`: find; `Ctrl+H`: find/replace
- `Ctrl+G`: go to one-based line
- `Tab` / `Shift+Tab`: indent/unindent
- `Insert`: insert/overwrite
- `Ctrl+-`: collapse/expand the brace block on the current line
- `F5`: line numbers
- `F6`: lint; `Shift+F6` / `Alt+F6`: next/previous diagnostic
- `F10`: editor settings, syntax choice, and syntax extension loaders
- `Ctrl+P`: command palette
- `F1`: editor help; `F7`: rename tab; `F8` / `F9`: previous / next tab
- `Ctrl+N` / `Ctrl+T` / `Ctrl+W`: new text tab, new serial tab, close tab
- `Ctrl+Q`: quit; `Ctrl+R`: force complete redraw

The mouse wheel scrolls the document viewport independently from the editing
cursor, so text away from the cursor can be inspected without moving it.
Typing or using a cursor-movement key returns the viewport to the cursor.

The command palette accepts `open`, `save`, `save-as`, `lines`, `lint`, `find`,
`goto`, `settings`, `load-syntax-definition`, `load-syntax-plugin`, and
`syntax:<id|auto|none>`.

Editor Settings uses Up/Down, Home/End, wheel, or click to select an item and
Enter/click to apply it. It controls line numbers, auto-indent,
insert/overwrite mode, text wrap, text folding, syntax selection, and loading
declarative or native syntax extensions. Text wrap is on by default and is
visual only: it does not add newline bytes. Native loading always stops at an explicit trust warning
before the shared object is executed.

## HEX editor

The same save, selection, clipboard, undo, find, and tab controls apply.
`Tab`/`Shift+Tab` switches HEX nibble and ASCII focus. Go-to accepts decimal or
`0x` offsets. Search accepts ASCII text or raw bytes prefixed with `hex:`, for
example `hex: DE AD BE EF`. Reopening Find shows the previous byte query in the
same `hex:` form.

## Modals and mouse

`Esc` cancels a modal, and every modal also has a clickable `Cancel` button.
Dirty-close uses Save/Discard/Cancel (`S`/`Enter`, `D`, `Esc`). File conflicts use
Overwrite/Reload/Save As/Cancel (`O`, `R`, `A`, `Esc`); `Enter` chooses Save As,
which keeps both the edits and the file on disk. Encoding failures use Convert
to UTF-8/Save As/Cancel. Cancelling any of these dialogs, or the file browser
they open, also cancels the tab close or quit that started them. The tab bar
wheel does not switch tabs while a dialog is open.

The Open/Save As/Load browser supports arrows, Home/End, PageUp/PageDown,
wheel, click selection, and type-to-select by filename prefix. Enter or Right
opens a selected directory. Backspace, Left, `Alt+Up`, `Ctrl+U`, or
`[.. Parent]` opens the parent directory. `F5` toggles hidden files. Save As
uses `Tab`/`Shift+Tab` to switch between the list and filename field.

Mouse actions cover tabs, top-bar commands, text/byte selection, fold toggles,
drag autoscroll, scrolling, diagnostic navigation, and every modal choice.
Every primary mouse action also has a keyboard route.

OSC52 clipboard publication is off by default. Start TEDIT with `--osc52 on`
only when the host terminal and its trust boundary are understood.
