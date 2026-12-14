# Editor and file behavior

Text and HEX tabs share `TeditDocument`, undo/redo, dirty tracking, clipboard,
search, and atomic saving.

## Text

Text is represented internally as valid UTF-8. Cursor movement and selection
use bounded extended grapheme clusters, so combining sequences, emoji ZWJ
sequences, Indic conjuncts, and regional-indicator flags are not split by
normal navigation. The status bar reports both grapheme and byte counts for a
selection.

Line numbers are on by default and local to each tab. `F5`, the top bar, mouse,
or the `lines` palette command toggles them. The gutter grows with line count.

Text wrap is enabled by default. Long logical lines continue on the next visible
screen row without inserting newline bytes or moving the document cursor
horizontally. Turn **Text wrap** off in Editor Settings to use horizontal
scrolling instead; the setting is local to the editor tab. When a horizontally scrolled
line starts in the middle of a tab or a wide character, only its visible
columns are drawn (spaces for a tab, `<` for a cut wide character), so the rest
of the line and mouse clicks keep their columns.

File text never reaches the terminal unescaped. C0 control characters and DEL
are shown in caret notation (`^[` for ESC, `^G` for BEL, `^?` for DEL) and C1
controls U+0080-U+009F as `<9b>`-style hex, in red; each placeholder occupies
as many columns as it shows, and cursor movement, selection, and clicks treat
it as one character.

Newline insertion preserves the document's detected LF, CRLF, or CR style and
copies indentation. Pasted text (`Ctrl+V` or a bracketed terminal paste) is
converted to the same line-ending style, so CRLF, CR, and LF in the clipboard
never produce mixed endings; a document without line breaks uses LF. HEX tabs
paste bytes unchanged. Auto-indent adds one level after a line ending in `{`,
and after a trailing `:` only in Python or YAML (where a colon opens a block).
Shift-Tab removes one leading tab or up to one indentation width of spaces from
the current line, or from every selected line. Multi-line Tab/Shift-Tab is one
undoable edit. Overwrite mode replaces the grapheme under the cursor but never a
line break: typing at the end of a line inserts, and Enter always splits the
line.

Text folding is enabled by default for text tabs. A line whose opening brace
has its balanced closing brace within 1 MiB shows `-` in the line-number
gutter; click it or press `Ctrl+-` to collapse the block, then use `+` or the
same shortcut to expand it. (The bound keeps drawing fast in large files.)
Turning **Text folding** off in Editor Settings expands all local folds. Fold
state is intentionally cleared after an edit so changed line numbers cannot
hide unrelated content.

`Ctrl+F` opens the Find field in every text tab. Enter searches forward from
the cursor (or after the current match) and wraps around; opening Find again
restores the previous query, including a HEX `hex:` byte search, for the next
match. Undo and redo move the cursor to the edited text (after restored text)
and clear the selection.
`Ctrl+H` opens Find/Replace. Search text is kept per tab and may contain UTF-8.

`F1` opens the editor-specific help page. It documents file operations, search
and replace, selection, cursor movement, editing, tabs, lint, settings, and the
native-extension trust boundary. `Esc`, `F1`, or Enter closes help.

Large files stay responsive up to the 512 MiB limit. The document's pieces are
at most 16 KiB and indexed by offset and line, so moving, drawing, and editing
near the end of a file costs about the same as near the top. Syntax
highlighting keeps the lexer state every 64 lines and, after an edit, re-reads
only from the edited line; the first jump to the end of a large highlighted
file reads it once.

## Editor settings and extensions

`F10` or the `settings` command-palette entry opens Editor Settings. Up/Down,
Home/End, the wheel, and the mouse move through the settings; Enter or a click
applies the selected item. Settings expose per-tab line numbers, auto-indent,
insert/overwrite mode, text wrap, text folding, syntax selection, declarative
syntax loading, and native syntax plugin loading.

Every editor modal has a visible `Cancel` button. Mouse buttons mirror the
keyboard choices, including Replace/Replace All, save-conflict choices, and
native-plugin trust choices; text-entry fields still accept normal keyboard or
paste input.

The syntax selector offers automatic detection, disabled highlighting, the
built-in C/C++/Python/Markdown lexers, and any declarative or native definition
loaded for the process. Declarative `.tedit-syntax` files are parsed as bounded data.
Selecting a native `.so` first shows its canonical path and file identity in a
security warning. Loading occurs only after Trust Once or Always trust and
auto-load this exact file; Cancel or `Esc` does not execute it. Trust Once is
limited to the current process. Always records the path and verified identity,
so the plugin is loaded automatically on later starts. A changed or replaced
file is skipped until it is selected and approved again.

## HEX

HEX mode renders an eight-digit offset, sixteen two-digit bytes, and ASCII.
Printable ASCII and nibble editing are both supported. Insert/overwrite,
delete, selection, raw clipboard, undo/redo, byte search, and go-to-offset act
on exact bytes without text conversion. Up/Down and PageUp/PageDown move by
displayed 16-byte rows while preserving the byte column.

## Opening and encoding

`Ctrl+O` or `F2` opens TEDIT's internal file browser. It starts in the current
document's directory when possible, otherwise in the process working
directory. Directories are entered with `Enter` or Right. Backspace, Left,
`Alt+Up`, `Ctrl+U`, or the `[.. Parent]` button returns to the parent. Typing
while the list is focused selects the next entry with that filename prefix.
`F5` toggles hidden entries. Keyboard and mouse routes use the same actions.

Content detection selects text or HEX. ASCII and valid UTF-8 open as UTF-8;
BOM-marked UTF-8 and UTF-16 LE/BE are decoded explicitly. Other plausible text
requires an encoding choice; there is no silent locale guess. With `ICONV=1`,
an explicit iconv encoding such as `ISO-8859-1` can be used.

The original encoding, BOM, and existing line-ending bytes are preserved. If
legacy encoding cannot represent new text, saving stops before writing and
offers UTF-8 conversion, Save As, or Cancel.

`Ctrl+Shift+S` or `F3` opens the same browser in Save As mode. `Tab` switches
between the directory list and filename field. Selecting an existing file
continues through the normal conflict confirmation; it is never silently
overwritten.

## Closing and conflicts

Closing a dirty tab or quitting offers Save, Discard, and Cancel. A failed save
never closes the tab. If device, inode, size, or mtime changed since load/save,
TEDIT offers Overwrite, Reload, Save As, or Cancel. `Enter` chooses Save As, the
only choice that discards neither the edits nor the disk version. Cancelling
any of these dialogs, or the Save As browser opened from them, cancels the
pending tab close or quit; a later save or discard does not resume it. The
same canonical file cannot be opened in two editor tabs.
