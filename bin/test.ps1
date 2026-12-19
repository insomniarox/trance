# Builds and runs the tests on Windows. See msvc.ps1 for what it needs.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\msvc.ps1"

$root = Split-Path -Parent $PSScriptRoot
Invoke-Build trance_tests
& "$root\build\tests\trance_tests.exe" @args
exit $LASTEXITCODE
