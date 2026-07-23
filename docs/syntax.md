# Syntax definitions, plugins, and lint

## Built-in syntax

C, C++, and Python lexers are built in. Selection is automatic from extension
or Python shebang and can be overridden with `syntax:c`, `syntax:cpp`,
`syntax:python`, `syntax:auto`, or `syntax:none` in the command palette.
The same choices are available from Editor Settings (`F10`) without entering a
command.

## Declarative definitions

Pass a definition explicitly with:

```sh
tuicon --syntax-definition ./rust.tuicon-syntax source.rs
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

Definitions can also be loaded while TUICON is running: open Editor Settings,
choose “Load declarative syntax definition”, and select a `.tuicon-syntax`
file in the internal browser. A valid definition becomes available to all text
tabs for the current process and is selected for the initiating tab.

## Native ABI v1

A native plugin exports:

```c
const TuiconSyntaxPluginDescriptorV1 *tuicon_syntax_plugin_v1(void);
```

Use `include/tuicon/syntax_plugin.h` as the ABI definition. The descriptor sets
`abi_version`, `struct_size`, ID/name/match metadata, `max_line_bytes`, and a
bounded line tokenizer. Tokenizer state is a `uint64_t`; spans use byte offsets
into the supplied line and `TuiconSyntaxStyle`.

Native plugins run arbitrary code. See [security](security.md) before enabling
one. ABI availability can be disabled at build time with `DLOPEN=0`.

The Editor Settings “Load native syntax plugin” entry opens the internal file
browser for an explicit `.so`. TUICON inspects the canonical regular file and
shows an in-application Trust Once / Always / Cancel warning before `dlopen`.
It never scans a plugin directory. A plugin already loaded from a path cannot
be replaced in the running process; restart TUICON before approving a changed
build at that same path.

## Lint

`F6` runs bounded built-in checks for trailing whitespace, mixed indentation,
Python indentation/dedent, mismatched delimiters, and unterminated strings or
comments. Delimiters inside recognized strings/comments are ignored.

If available, TUICON then executes Clang/cc/GCC for C/C++ or Ruff/Pyflakes for
Python against a mode-0600 snapshot. It never executes the source or invokes a
shell. Output is capped at 1 MiB and runtime at 10 seconds. Diagnostics carry
severity, line, and column and are keyboard/mouse navigable. Editing the buffer
cancels a running lint and removes stale results.
