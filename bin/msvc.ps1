# Puts the compiler and Qt within reach, for build.ps1 and test.ps1, and
# says which version of Trance this is, for package.ps1 and installer.ps1.
#
# The compiler is Visual Studio 2022's (the free Build Tools will do) and is
# found on its own, as are the CMake and Ninja that come with it. Qt is the
# MSVC 2022 64-bit kit: found through QTDIR (as in C:\Qt\6.8.3\msvc2022_64),
# through qmake on the PATH, or under C:\Qt.

function Enter-Msvc {
    if (Get-Command cl -ErrorAction SilentlyContinue) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = if (Test-Path $vswhere) {
        & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    }
    if (-not $vs) { throw "Visual Studio's C++ build tools were not found." }
    # vcvars is a batch file, so it is run in cmd and what it sets is taken over.
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
    }
}

function Find-Qmake {
    if ($env:QTDIR) { return Join-Path $env:QTDIR 'bin\qmake.exe' }
    $onPath = Get-Command qmake6, qmake -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($onPath) { return $onPath.Source }
    $kit = Get-ChildItem 'C:\Qt\6.*\msvc2022_64\bin\qmake.exe' -ErrorAction SilentlyContinue |
        Sort-Object { [version]$_.Directory.Parent.Parent.Name } | Select-Object -Last 1
    if ($kit) { return $kit.FullName }
    throw "Qt's MSVC 2022 64-bit kit was not found. Set QTDIR to it, as in C:\Qt\6.8.3\msvc2022_64."
}

# Builds the target given (trance or trance_tests) into build\, with CMake.
function Invoke-Build([string]$target) {
    Enter-Msvc
    $qtBin = Split-Path (Find-Qmake)
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
        throw "CMake was not found. Visual Studio's C++ CMake tools bring it, as does Qt's installer."
    }
    $root = Split-Path -Parent $PSScriptRoot
    # Ninja builds on every core; NMake, which is always there, on one.
    $generator = if (Get-Command ninja -ErrorAction SilentlyContinue) { 'Ninja' } else { 'NMake Makefiles' }
    $configured = Test-Path "$root\build\CMakeCache.txt"
    if ($configured) {
        & cmake -S $root -B "$root\build"
    } else {
        & cmake -S $root -B "$root\build" -G $generator -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$(Split-Path $qtBin)"
    }
    if ($LASTEXITCODE) { throw "CMake could not set up the build." }
    & cmake --build "$root\build" --target $target
    if ($LASTEXITCODE) { throw "The build failed." }
    # Where Qt's own libraries are, for running what was built.
    $env:PATH = $qtBin + ';' + $env:PATH
}

# The version CMakeLists.txt gives, as in 0.1.0.
function Get-TranceVersion {
    $root = Split-Path -Parent $PSScriptRoot
    $line = Select-String -Path "$root\CMakeLists.txt" -Pattern '^project\(trance VERSION ([0-9.]+)' | Select-Object -First 1
    if (-not $line) { throw "CMakeLists.txt gives no VERSION." }
    return $line.Matches[0].Groups[1].Value
}
