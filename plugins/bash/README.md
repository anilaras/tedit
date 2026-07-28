# TUICON Bash syntax plugin

This native ABI v1 plugin incrementally highlights Bash and POSIX-style shell
files. It covers shell keywords and builtins, assignments, variables, command
substitutions, operators, numbers, comments, quoted strings, ANSI-C strings,
backticks, and multiline heredocs. Heredoc delimiters are tracked in the
bounded tokenizer state; source text is never executed.

Build and load it explicitly:

```sh
make bash-plugin
./build/debug/tuicon \
  --syntax-plugin "$PWD/build/plugins/tuicon-bash-syntax.so" \
  script.sh
```

Install it under the configured plugin directory:

```sh
make install-bash-plugin PREFIX="$HOME/.local"
```

Installation does not enable automatic discovery. Select the exact shared
object through the CLI or Editor Settings and approve the native plugin
security prompt once. Choose `Always trust + auto-load exact file` to make it
available automatically on later TUICON starts. A rebuilt, moved, or replaced
shared object must be selected and approved again.
