@echo off
setlocal
if not exist "%~dp0build\windows-native\release\tuicon.exe" (
    echo Build TUICON first: tools\build-windows.cmd 1>&2
    exit /b 1
)
"%~dp0build\windows-native\release\tuicon.exe" %*
exit /b %ERRORLEVEL%
