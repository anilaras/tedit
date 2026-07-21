#!/bin/sh
set -eu
if command -v socat >/dev/null 2>&1; then
    exec socat -d -d pty,raw,echo=0 pty,raw,echo=0
fi
printf '%s\n' 'socat is required by this optional developer helper.' >&2
exit 1
