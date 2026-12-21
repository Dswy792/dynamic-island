<#
.SYNOPSIS
    Build Dynamic Island with the Microsoft C++ toolchain.

.DESCRIPTION
    Locates Visual Studio with vswhere, compiles the resources, the sources and
    links DynamicIsland.exe. Intermediate files go to builds\obj, the resource
    file to builds\res.

.PARAMETER Clean
    Remove the intermediate build directories before compiling.

.PARAMETER KillRunning
    Stop the running copy in this directory if it blocks installation.

.PARAMETER SideBySide
    Write a versioned executable next to the original without stopping it.

.PARAMETER Test
    Build and run the Win32 regression tests after linking.

.EXAMPLE
    .\build.ps1
    .\build.ps1 -Clean
    .\build.ps1 -KillRunning
#>
param(
    [switch]$Clean,
    [switch]$KillRunning,
    [switch]$SideBySide,
    [switch]$Test
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "  Build Dynamic Island" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
Write-Host ""

$buildDir = "builds"
$objDir = Join-Path $buildDir "obj"
$resDir = Join-Path $buildDir "res"

if ($Clean -and (Test-Path $buildDir)) {
    Write-Host "Cleaning $buildDir..." -ForegroundColor Yellow
    Remove-Item -Path $buildDir -Recurse -Force -ErrorAction SilentlyContinue
}

New-Item -ItemType Directory -Force -Path $objDir | Out-Null
New-Item -ItemType Directory -Force -Path $resDir | Out-Null

# ---------------------------------------------------------------------------
# Locate Visual Studio and import its environment
# ---------------------------------------------------------------------------
$vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vsWhere)) {
    Write-Host "ERROR: vswhere.exe not found. Install Visual Studio with the" -ForegroundColor Red
    Write-Host "       'Desktop development with C++' workload." -ForegroundColor Red
    exit 1
}

$vsPath = & $vsWhere -latest -requires Microsoft.Component.MSBuild -property installationPath
if (-not $vsPath) {
    Write-Host "ERROR: No Visual Studio installation found." -ForegroundColor Red
    exit 1
}

$vcVarsAll = Join-Path $vsPath "VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcVarsAll)) {
    Write-Host "ERROR: vcvarsall.bat not found under: $vsPath" -ForegroundColor Red
    exit 1
}

Write-Host "Visual Studio: $vsPath" -ForegroundColor Green
$envOutput = cmd /c "call `"$vcVarsAll`" x64 >nul && set"
foreach ($line in $envOutput) {
    if ($line -match '^([^=]+)=(.*)$') {
        Set-Item -Path "Env:\$($matches[1])" -Value $matches[2] -Force
    }
}
Write-Host "MSVC environment ready." -ForegroundColor Green
Write-Host ""

# ---------------------------------------------------------------------------
# Compile resources
# ---------------------------------------------------------------------------
Write-Host "Compiling resources..." -ForegroundColor Green
$resFile = Join-Path $resDir "DynamicIsland.res"
& rc.exe /nologo /fo $resFile resources\DynamicIsland.rc
if ($LASTEXITCODE -ne 0) {
    Write-Host "Resource compilation failed." -ForegroundColor Red
    exit 1
}

# ---------------------------------------------------------------------------
# Compile sources
# ---------------------------------------------------------------------------
Write-Host "Compiling sources..." -ForegroundColor Green
# C++/WinRT headers shipped with the Windows SDK (notification listener).
$cppwinrtInclude = Join-Path $env:WindowsSdkDir ("Include\" + $env:WindowsSDKVersion + "cppwinrt")
if (-not (Test-Path $cppwinrtInclude)) {
    Write-Host "WARNING: C++/WinRT headers not found at $cppwinrtInclude" -ForegroundColor Yellow
}
$commonFlags = @(
    "/c", "/nologo", "/O2", "/GL", "/EHsc", "/std:c++17", "/W4", "/utf-8",
    "/DNOMINMAX", "/DUNICODE", "/D_UNICODE",
    "/Iinclude", "/Iresources", "/external:I$cppwinrtInclude", "/external:W0"
)
$sources = Get-ChildItem -Path "src" -Filter "*.cpp" | Sort-Object Name
foreach ($source in $sources) {
    $objectFile = Join-Path $objDir ($source.BaseName + ".obj")
    Write-Host ("  " + $source.Name) -ForegroundColor DarkGray
    & cl.exe @commonFlags "/Fo:$objectFile" $source.FullName
    if ($LASTEXITCODE -ne 0) {
        Write-Host "Compilation failed: $($source.Name)" -ForegroundColor Red
        exit 1
    }
}
Write-Host "Compilation successful." -ForegroundColor Green
Write-Host ""

# ---------------------------------------------------------------------------
# Link
# ---------------------------------------------------------------------------
$stagedExe = Join-Path $buildDir "DynamicIsland.exe"
$targetExe = "DynamicIsland.exe"
Write-Host "Linking..." -ForegroundColor Green
$objects = $sources | ForEach-Object { Join-Path $objDir ($_.BaseName + ".obj") }
$libraries = @(
    "shell32.lib", "user32.lib", "gdi32.lib", "gdiplus.lib", "ole32.lib",
    "comctl32.lib", "dwmapi.lib", "advapi32.lib", "windowsapp.lib", "runtimeobject.lib"
)
& link.exe /nologo "/OUT:$stagedExe" /SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup `
    /OPT:REF /OPT:ICF /LTCG $objects $resFile $libraries
if ($LASTEXITCODE -ne 0) { throw "Linking failed." }

if ($Test) {
    $testObject = Join-Path $buildDir "regression.obj"
    $testExe = Join-Path $buildDir "regression.exe"
    & cl.exe @commonFlags "/Fo:$testObject" tests\regression.cpp
    if ($LASTEXITCODE -ne 0) { throw "Test compilation failed." }
    & link.exe /nologo "/OUT:$testExe" /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup `
        /OPT:REF /OPT:ICF /LTCG $testObject $objects $resFile $libraries
    if ($LASTEXITCODE -ne 0) { throw "Test linking failed." }
    & $testExe
    if ($LASTEXITCODE -ne 0) { throw "Regression tests failed." }
}

if ($SideBySide) {
    $version = [version](Get-Item -LiteralPath $stagedExe).VersionInfo.FileVersion
    $targetExe = "DynamicIsland-$($version.ToString(3)).exe"
}

# Keep the installed copy intact until linking and optional tests succeed.
try {
    Copy-Item -LiteralPath $stagedExe -Destination $targetExe -Force
} catch {
    if (!$KillRunning -or $SideBySide -or !(Test-Path -LiteralPath $targetExe)) {
        Write-Host "Built $stagedExe. If the app is running, try .\build.ps1 -SideBySide." -ForegroundColor Yellow
        throw
    }
    $targetPath = (Resolve-Path -LiteralPath $targetExe).Path
    Get-Process -Name DynamicIsland -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $targetPath } | Stop-Process -Force
    Start-Sleep -Milliseconds 400
    Copy-Item -LiteralPath $stagedExe -Destination $targetExe -Force
}

$exeSize = [math]::Round((Get-Item -LiteralPath $targetExe).Length / 1KB, 1)
Write-Host "SUCCESS! Created $targetExe ($exeSize KB)" -ForegroundColor Green
Write-Host "Location: $(Join-Path (Get-Location) $targetExe)" -ForegroundColor Yellow
Write-Host "Run     : .\$targetExe        (settings: .\$targetExe --settings)" -ForegroundColor White
