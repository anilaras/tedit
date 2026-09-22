param(
    [ValidateSet('release', 'debug', 'test')][string]$Configuration = 'release',
    [string]$Compiler = $env:TUICON_CC,
    [switch]$ApplicationOnly
)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $Compiler) {
    $candidate = Get-Command gcc.exe -ErrorAction SilentlyContinue
    if ($candidate) { $Compiler = $candidate.Source }
    elseif (Test-Path 'C:\msys64\ucrt64\bin\gcc.exe') { $Compiler = 'C:\msys64\ucrt64\bin\gcc.exe' }
    else { throw 'Install a native MinGW-w64 C17 compiler and set TUICON_CC to gcc.exe. No MSYS runtime is needed.' }
}
$Compiler = (Get-Command $Compiler -ErrorAction Stop).Source
$machine = & $Compiler -dumpmachine
if ($LASTEXITCODE -ne 0 -or $machine -notmatch 'mingw32') {
    throw 'Use a native MinGW-w64 compiler (UCRT64), not the MSYS POSIX compiler.'
}
$originalPath = $env:PATH
$env:PATH = (Split-Path -Parent $Compiler) + ';' + $env:PATH
Push-Location $repo
try {
    $build = Join-Path $repo ('build\windows-native\' + $Configuration)
    New-Item -ItemType Directory -Force -Path $build | Out-Null
    $common = @('action','app','buffer','cli','document','editor','editor_ui','file','file_browser',
                'input_decoder','lint','renderer','syntax','syntax_plugin','terminal_emulator','ui_layout',
                'ui_widgets','unicode','util','platform_windows','serial_windows','terminal_windows',
                'event_loop_windows','system_clipboard_windows','plugin_trust_disabled')
    $flags = @('-std=c17','-Wall','-Wextra','-Wpedantic','-Wconversion','-Wsign-conversion','-Wshadow',
               '-Wformat=2','-Wundef','-Wstrict-prototypes','-Wmissing-prototypes','-Wwrite-strings',
               '-Wcast-qual','-Wcast-align','-Wswitch-enum','-Wdouble-promotion','-Wnull-dereference',
               '-Werror=implicit-function-declaration','-fno-common','-Iinclude','-D_WIN32_WINNT=0x0a00',
               '-DTUICON_HAVE_DLOPEN=0','-DTUICON_HAVE_ICONV=0',
               '-include','tuicon/windows_compat.h')
    if ($Configuration -eq 'release') { $flags += @('-O2','-DNDEBUG','-s') }
    else { $flags += @('-O0','-g3') }
    $sources = @($common | ForEach-Object { 'src/' + $_ + '.c' })
    if ($Configuration -eq 'test' -and -not $ApplicationOnly) {
        & $PSCommandPath -Configuration test -Compiler $Compiler -ApplicationOnly
        $sources += @('tests/test_windows.c','tests/test_windows_pty.c','tests/test_buffer.c','tests/test_document.c',
                      'tests/test_editor.c','tests/test_editor_ui.c','tests/test_input_decoder.c',
                      'tests/test_terminal_emulator.c','tests/test_ui_layout.c')
        $output = Join-Path $build 'tests.exe'
    } else {
        $sources += 'src/main.c'
        $flags += '-municode'
        $output = Join-Path $build 'tuicon.exe'
    }
    & $Compiler @flags @sources '-static' '-static-libgcc' '-o' $output '-lbcrypt' '-ladvapi32' '-luser32'
    if ($LASTEXITCODE -ne 0) { throw 'Windows compilation failed.' }
    $objdump = Join-Path (Split-Path -Parent $Compiler) 'objdump.exe'
    if (Test-Path $objdump) {
        $imports = & $objdump -p $output | Select-String 'DLL Name:'
        if ($LASTEXITCODE -ne 0) { throw 'Cannot inspect executable imports.' }
        foreach ($line in $imports) {
            $dll = ($line.Line -replace '^.*DLL Name:\s*', '').Trim()
            if ($dll -notmatch '^(KERNEL32|USER32|ADVAPI32|bcrypt|msvcrt|ucrtbase)\.dll$' -and
                $dll -notmatch '^api-ms-win-crt-[a-z0-9-]+\.dll$') {
                throw ('Unexpected runtime dependency: ' + $dll)
            }
        }
    }
    if ($Configuration -eq 'test' -and -not $ApplicationOnly) {
        & $output
        if ($LASTEXITCODE -ne 0) { throw 'Windows tests failed.' }
    } else {
        Write-Output ('Built ' + $output)
    }
} finally { Pop-Location; $env:PATH = $originalPath }
