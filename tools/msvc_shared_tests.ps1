# Build and run the Shared/ unit tests with MSVC, check the Windows-include
# gate, and build/run the cross-compiler determinism digest.

$ErrorActionPreference = 'Stop'

# vcvars64.bat finds the toolset through vswhere, which ships in this directory.
$installer = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer'
$env:PATH = "$installer;$env:PATH"

$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    Write-Error "vcvars64.bat not found: $vcvars"
}

# Matches the client's Release|x64 options; /GL and /Oi do not change /fp:precise.
$clFlags = '/nologo /std:c++17 /EHsc /O2 /fp:precise /W4 /WX /IShared /sdl /permissive- /DNOMINMAX'

$repo = Split-Path -Parent $PSScriptRoot
Push-Location $repo
try {
    New-Item -ItemType Directory -Force 'build\msvc' | Out-Null

    cmd /c "call `"$vcvars`" && cl $clFlags tests\test_main.cpp tests\shared\*.cpp Shared\server\game_server.cpp /Fo:build\msvc\ /Fe:build\msvc\shared_tests.exe"
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    cmd /c "call `"$vcvars`" && cl $clFlags /c tests\msvc\windows_include.cpp /Fo:build\msvc\windows_include.obj"
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    cmd /c "call `"$vcvars`" && cl $clFlags Shared\tools\sim_digest.cpp /Fo:build\msvc\ /Fe:build\msvc\sim_digest.exe"
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    & '.\build\msvc\shared_tests.exe'
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    # Never let a failed run leave a stale digest for the cross-compiler diff.
    Remove-Item 'build\msvc\digest.txt' -Force -ErrorAction SilentlyContinue
    & '.\build\msvc\sim_digest.exe' yard.map --out build\msvc\digest.txt
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
