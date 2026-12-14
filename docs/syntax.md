# Syntax definitions, plugins, and lint

## Built-in syntax

C, C++, Python, and Markdown lexers are built in. Selection is automatic from
extension or Python shebang and can be overridden with `syntax:c`,
`syntax:cpp`, `syntax:python`, `syntax:markdown` (or `syntax:md`),
`syntax:auto`, or `syntax:none` in the command palette. Markdown detection
covers `.md` and `.markdown`; its incremental lexer highlights headings,
lists, task markers, block quotes, thematic breaks, emphasis, links, entities,
inline code, HTML comments, and fenced code blocks.
The same choices are available from Editor Settings (`F10`) without entering a
command.

## Declarative definitions

Pass a definition explicitly with:

```sh
tedit --syntax-definition ./rust.tedit-syntax source.rs
```

The format is UTF-8 key/value data:

```ini
[syntax]
id=rust
name=Rust
extensions=rs
filenames=
shebang=
keywords=as async await break const continue crate else enum extern false fn
types=bool char i8 i16 i32 i64 isize str u8 u16 u32 u64 usize
builtins=Self self Some None Ok Err
line_comment=//
block_comment_start=/*
block_comment_end=*/
case_sensitive=true
single_quote_strings=true
double_quote_strings=true
```

Lists are comma- or whitespace-separated. Files are capped at 256 KiB; IDs,
metadata, delimiters, list sizes, UTF-8 validity, unknown fields, and paired
block-comment delimiters are validated.

Definitions can also be loaded while TEDIT is running: open Editor Settings,
choose “Load declarative syntax definition”, and select a `.tedit-syntax`
file in the internal browser. A valid definition becomes available to all text
tabs for the current process and is selected for the initiating tab.

## Native ABI v1

A native plugin exports:

```c
const TeditSyntaxPluginDescriptorV1 *tedit_syntax_plugin_v1(void);
```

Use `include/tedit/syntax_plugin.h` as the ABI definition. The descriptor sets
`abi_version`, `struct_size`, ID/name/match metadata, `max_line_bytes`, and a
bounded line tokenizer. Tokenizer state is a `uint64_t`; spans use byte offsets
into the supplied line and `TeditSyntaxStyle`.

Native plugins run arbitrary code. See [security](security.md) before enabling
one. ABI availability can be disabled at build time with `DLOPEN=0`.

The Editor Settings “Load native syntax plugin” entry opens the internal file
browser for an explicit `.so`. TEDIT inspects the canonical regular file and
shows an in-application Trust Once / Always / Cancel warning before `dlopen`.
Trust Once applies only to the current process. Always stores both the exact
file identity and its canonical path; TEDIT automatically loads that plugin
on later starts before opening startup documents. The CLI option is not needed
again.

Persistent plugin paths are stored in
`$XDG_CONFIG_HOME/tedit/enabled-plugins`, falling back to
`$HOME/.config/tedit/enabled-plugins`. TEDIT still never scans a plugin
directory. Every automatic load rechecks the separately stored device, inode,
size, modification time, and canonical path. A missing, moved, rebuilt, or
replaced plugin is skipped and must be selected and approved again. A plugin
already loaded from a path cannot be replaced in the running process; restart
TEDIT before approving a changed build at that same path.

Every load checks the approved identity on the opened file before `dlopen`
runs any plugin code. The plugin must be owned by the current user or root;
symlinks are not followed. On Linux, a plugin file that other users can write
is loaded from a private in-memory copy; on other systems such a file, or a
plugin in a directory other users can write, is refused. See
[security](security.md#native-syntax-plugins) for details.

### Bundled syntax plugins

TEDIT includes optional HTML, JavaScript, and CSS ABI v1 plugins. The HTML
plugin incrementally switches lexer state at `<script>` and `<style>`
boundaries, so JavaScript and CSS are highlighted even when both languages are
mixed with HTML on the same line or continue across multiple lines. The same
embedded lexers handle `on*` event attributes and `style` attributes,
including multiline attribute values. The HTML layer also highlights tags,
attributes, values, entities, comments, CDATA, declarations, processing
instructions, and raw/RCDATA element boundaries.

```sh
make plugins
./build/debug/tedit \
  --syntax-plugin "$PWD/build/plugins/tedit-html-syntax.so" \
  index.html
```

For standalone JavaScript and CSS files, load
`tedit-javascript-syntax.so` and `tedit-css-syntax.so`.
`tedit-php-syntax.so` highlights PHP embedded in HTML, attributes, CSS, and
JavaScript regions. `tedit-twig-syntax.so` highlights Twig expressions,
statements, and comments while retaining the surrounding HTML/CSS/JavaScript
lexer state. `tedit-bash-syntax.so` provides incremental shell highlighting,
including multiline quoted strings and heredocs.

Use `make install-plugins` to install all bundled plugins under
`$PREFIX/lib/tedit/plugins`; the individual `install-html-plugin`,
`install-javascript-plugin`, `install-css-plugin`, `install-bash-plugin`,
`install-php-plugin`, and `install-twig-plugin` targets are also available.
Installation does not make a plugin trusted or enable directory scanning; each
exact `.so` path must be supplied or chosen in Editor Settings once. Select
Always in the approval prompt to enable verified automatic loading on
subsequent starts.

## Lint

`F6` runs bounded built-in checks for trailing whitespace, mixed indentation,
Python indentation/dedent, mismatched delimiters, and unterminated strings or
comments. Delimiters inside recognized strings/comments are ignored. Markdown
skips these code-oriented checks because its punctuation and trailing spaces
can be meaningful; TEDIT does not currently invoke an external Markdown
linter.

If available, TEDIT then executes Clang/cc/GCC for C/C++ or Ruff/Pyflakes for
Python against a mode-0600 snapshot. It never executes the source or invokes a
shell. Output is capped at 1 MiB and runtime at 10 seconds. Diagnostics carry
severity, line, and column and are keyboard/mouse navigable. Editing the buffer
cancels a running lint and removes stale results.
