# Builds Ghostlight on an ESP32 framework compiled to use less memory for secure
# connections ([env:lowmem] in platformio.ini). The result is
# .pio/build/lowmem/firmware.bin.
#
#   powershell -ExecutionPolicy Bypass -File tools\build_lowmem.ps1
#
# Compiling the framework replaces the installed one, so this keeps its own copy of
# the ESP32 tools (several GB) in \dbx on the same drive, and leaves the one your
# other projects use alone. The first build, and the first after a framework update,
# takes much longer than usual. To start again, delete that folder.
#
# -ToolsDir puts the tools somewhere else. Keep it short: one build step lists about
# 80 files by their full path, and Windows stops at 8191 characters. C:\dbx works;
# a folder in your user profile doesn't.
param([string]$ToolsDir)

$project = Split-Path -Parent $PSScriptRoot
if (-not $ToolsDir) { $ToolsDir = (Split-Path -Qualifier $project) + '\dbx' }
if ($ToolsDir.Length -gt 12) {
    Write-Warning "$ToolsDir may be too long a path. If the build stops with 'The command line is too long', use a shorter one."
}

$before = $env:PLATFORMIO_CORE_DIR, $env:MSYSTEM
# PlatformIO only replaces a framework that is inside a folder called .platformio.
$env:PLATFORMIO_CORE_DIR = Join-Path $ToolsDir '.platformio'
# Espressif's installer refuses to run if it looks like it was started from Git Bash.
$env:MSYSTEM = $null

Push-Location $project
try {
    # sdkconfig.lowmem is generated from custom_sdkconfig the first time the framework
    # is compiled, and after that it wins over custom_sdkconfig: a setting changed
    # there would quietly not apply. It's only read while the framework compiles,
    # so it's safe to drop whenever platformio.ini has changed since.
    $generated = Join-Path $project 'sdkconfig.lowmem'
    if ((Test-Path $generated) -and
        (Get-Item (Join-Path $project 'platformio.ini')).LastWriteTime -gt (Get-Item $generated).LastWriteTime) {
        Remove-Item $generated
    }
    if (Get-Command pio -ErrorAction SilentlyContinue) { pio run -e lowmem }
    else { python -m platformio run -e lowmem }
    $code = $LASTEXITCODE
} finally {
    Pop-Location
    $env:PLATFORMIO_CORE_DIR, $env:MSYSTEM = $before
}
exit $code
