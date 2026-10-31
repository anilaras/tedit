@echo off
setlocal
if not exist "%~dp0build\windows-native\release\tedit.exe" (
    echo Build TEDIT first: tools\build-windows.cmd 1>&2
    exit /b 1
)
"%~dp0build\windows-native\release\tedit.exe" %*
exit /b %ERRORLEVEL%
