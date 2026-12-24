# Puts Trance and everything it needs to run into dist\trance, for a PC that
# has neither Qt nor Visual Studio, and zips it as
# dist\trance-<version>-windows-x64.zip. Run build.ps1 first.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\msvc.ps1"

$root = Split-Path -Parent $PSScriptRoot
Enter-Msvc
$qt = Split-Path (Find-Qmake)
$out = "$root\dist\trance"
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Force $out | Out-Null
Copy-Item "$root\build\trance.exe" $out

# Qt's libraries and the QML the window is made of. Not the software renderer
# Qt would add: it stops at OpenGL 3.0, and Trance needs 3.3.
# Nor the Direct3D shader compilers: Trance only draws with OpenGL.
& "$qt\windeployqt.exe" --release --qmldir "$root\src" --no-translations --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler "$out\trance.exe"
if ($LASTEXITCODE) { throw "windeployqt failed." }

# Microsoft's C++ runtime beside the program, so none has to be installed.
Copy-Item "$env:VCToolsRedistDir\x64\Microsoft.VC*.CRT\*.dll" $out
Copy-Item "$root\LICENSE" "$out\LICENSE.txt"

$zip = "$root\dist\trance-$(Get-TranceVersion)-windows-x64.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $out -DestinationPath $zip
Write-Output "Packaged $out and $zip"
