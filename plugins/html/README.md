# TUICON web syntax plugins

The shared web lexer builds HTML, JavaScript, CSS, PHP, and Twig native ABI v1
plugins. The HTML plugin highlights:

- opening, closing, custom-element, and namespaced tag names;
- attribute names and quoted or unquoted values;
- character and numeric references;
- multiline comments, CDATA, declarations, and processing instructions;
- multiline quoted attributes;
- `script`, `style`, `textarea`, and `title` raw/RCDATA boundaries;
- JavaScript inside `<script>` and CSS inside `<style>`, including mixed
  languages on one line and multiline strings/comments;
- inline CSS in `style` attributes and inline JavaScript in `on*` event
  attributes.

The tokenizer is incremental and bounded. It does not execute or interpret the
HTML, JavaScript, CSS, entities, URLs, or template expressions.

Build the HTML plugin and the standalone JavaScript/CSS variants:

```sh
make plugins
```

Load the HTML plugin explicitly:

```sh
./build/debug/tuicon \
  --syntax-plugin "$PWD/build/plugins/tuicon-html-syntax.so" \
  index.html
```

TUICON asks for approval before loading a native plugin because a shared
object executes code inside the TUICON process. Choose
`Always trust + auto-load exact file` once to use that plugin automatically on
future TUICON starts. `Trust Once` applies only to the current process.

Standalone `.js` and `.css` files use the sibling plugins:

```sh
./build/debug/tuicon \
  --syntax-plugin "$PWD/build/plugins/tuicon-javascript-syntax.so" \
  --syntax-plugin "$PWD/build/plugins/tuicon-css-syntax.so" \
  application.js styles.css
```

The PHP plugin preserves HTML/CSS/JavaScript context while entering and leaving
`<?php ... ?>`, `<?= ... ?>`, or supported short-tag regions. The Twig plugin
does the same for `{{ ... }}`, `{% ... %}`, and `{# ... #}`, including
template expressions embedded in attributes, `<style>`, and `<script>`.
PHP strings, comments, variables, types, operators, and multiline
heredoc/nowdoc bodies retain incremental state.

```sh
./build/debug/tuicon \
  --syntax-plugin "$PWD/build/plugins/tuicon-php-syntax.so" \
  --syntax-plugin "$PWD/build/plugins/tuicon-twig-syntax.so" \
  index.php page.html.twig
```

Optional installation of all bundled syntax plugins:

```sh
make install-plugins PREFIX="$HOME/.local"
tuicon \
  --syntax-plugin "$HOME/.local/lib/tuicon/plugins/tuicon-html-syntax.so" \
  index.html
```

Installation does not enable automatic discovery. The plugin path must remain
explicit for the first approval, or it can be selected with Editor Settings →
Load native syntax plugin. After an Always approval, TUICON remembers that
exact canonical path and auto-loads it. Rebuilding or replacing the shared
object changes its identity and requires approval again.
