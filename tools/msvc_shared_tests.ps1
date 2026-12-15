# Build and run the Shared/ unit tests with MSVC.
$ErrorActionPreference = 'Stop'

# vcvars64.bat finds the toolset through vswhere, which ships in this directory.
$installer = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer'
$env:PATH = "$installer;$env:PATH"

$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    Write-Error "vcvars64.bat not found: $vcvars"
}

$repo = Split-Path -Parent $PSScriptRoot
Push-Location $repo
try {
    New-Item -ItemType Directory -Force 'build\msvc' | Out-Null
    cmd /c "call `"$vcvars`" && cl /nologo /std:c++17 /EHsc /O2 /fp:precise /W4 /IShared tests\test_main.cpp tests\shared\*.cpp /Fo:build\msvc\ /Fe:build\msvc\shared_tests.exe"
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
    & '.\build\msvc\shared_tests.exe'
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
