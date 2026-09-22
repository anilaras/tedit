#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
# Convenience entry point for Git Bash; the compiler targets native Windows.
exec powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/build-windows.ps1 "$@"
