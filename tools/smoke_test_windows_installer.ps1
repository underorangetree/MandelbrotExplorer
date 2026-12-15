<#
.SYNOPSIS
Silently install, smoke-test and uninstall the Windows NSIS installer.

.DESCRIPTION
Installs into an isolated temporary directory, runs the installed CLI and the
headless preview selftest, then runs the uninstaller silently and verifies the
install directory, Start Menu shortcut and uninstall registry entries are
removed. Intended for local checks and CI packaging jobs.

.EXAMPLE
./tools/smoke_test_windows_installer.ps1 `
    -Installer dist/MandelbrotExplorer-0.7.0-windows-x64-setup.exe
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Installer,

    [string]$InstallDir = ""
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path -LiteralPath $Installer -PathType Leaf)) {
    throw "Installer not found: $Installer"
}
$installerFull = (Resolve-Path -LiteralPath $Installer).Path

if (-not $InstallDir) {
    $InstallDir = Join-Path ([System.IO.Path]::GetTempPath()) (
        "MandelbrotExplorer-installer-smoke-" + [System.Guid]::NewGuid().ToString("N"))
}
$installFull = [System.IO.Path]::GetFullPath($InstallDir)
if (Test-Path -LiteralPath $installFull) {
    throw "Refusing to smoke-test into an existing directory: $installFull"
}

$runDir = [System.IO.Path]::GetFullPath((Join-Path ([System.IO.Path]::GetTempPath()) (
    "MandelbrotExplorer-installer-run-" + [System.Guid]::NewGuid().ToString("N"))))
New-Item -ItemType Directory -Path $runDir -Force | Out-Null

$uninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\MandelbrotExplorer"
$appKey = "HKCU:\Software\MandelbrotExplorer"
$startMenuDir = Join-Path ([Environment]::GetFolderPath("Programs")) "Mandelbrot Explorer"

$installed = $false
try {
    $install = Start-Process -FilePath $installerFull `
        -ArgumentList "/S", "/D=$installFull" -PassThru -Wait
    if ($install.ExitCode -ne 0) {
        throw "Installer exited with code $($install.ExitCode)"
    }
    $installed = $true

    foreach ($required in @(
        "bin\MandelbrotExplorer.exe",
        "bin\MandelbrotExplorerPreview.exe",
        "docs\preview.md",
        "Uninstall.exe"
    )) {
        if (-not (Test-Path -LiteralPath (Join-Path $installFull $required))) {
            throw "Installed tree is missing: $required"
        }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $startMenuDir "Mandelbrot Explorer Preview.lnk"))) {
        throw "Start Menu shortcut was not created: $startMenuDir"
    }
    if (-not (Test-Path -LiteralPath $uninstallKey)) {
        throw "Uninstall registry entry was not created"
    }

    Push-Location $runDir
    try {
        & (Join-Path $installFull "bin\MandelbrotExplorer.exe") --version
        if ($LASTEXITCODE -ne 0) {
            throw "Installed CLI failed: exit $LASTEXITCODE"
        }
        & (Join-Path $installFull "bin\MandelbrotExplorerPreview.exe") --selftest
        if ($LASTEXITCODE -ne 0) {
            throw "Installed preview selftest failed: exit $LASTEXITCODE"
        }
    } finally {
        Pop-Location
    }

    $uninstall = Start-Process -FilePath (Join-Path $installFull "Uninstall.exe") `
        -ArgumentList "/S" -PassThru -Wait
    if ($uninstall.ExitCode -ne 0) {
        throw "Uninstaller exited with code $($uninstall.ExitCode)"
    }
    $installed = $false

    $deadline = (Get-Date).AddSeconds(5)
    while ((Test-Path -LiteralPath $installFull) -and ((Get-Date) -lt $deadline)) {
        Start-Sleep -Milliseconds 100
    }
    if (Test-Path -LiteralPath $installFull) {
        $leftover = (Get-ChildItem -LiteralPath $installFull -Recurse -Force |
            Select-Object -First 5 -ExpandProperty FullName) -join ", "
        throw "Uninstaller left files behind: $leftover"
    }
    if (Test-Path -LiteralPath $startMenuDir) {
        throw "Uninstaller left the Start Menu folder behind: $startMenuDir"
    }
    if (Test-Path -LiteralPath $uninstallKey) {
        throw "Uninstaller left the uninstall registry key behind"
    }
    if (Test-Path -LiteralPath $appKey) {
        throw "Uninstaller left the application registry key behind"
    }
    Write-Host "Windows installer smoke test passed: $installerFull"
} finally {
    if ($installed -and (Test-Path -LiteralPath (Join-Path $installFull "Uninstall.exe"))) {
        Start-Process -FilePath (Join-Path $installFull "Uninstall.exe") `
            -ArgumentList "/S" -Wait -ErrorAction SilentlyContinue | Out-Null
    }
    if (Test-Path -LiteralPath $installFull) {
        Remove-Item -LiteralPath $installFull -Recurse -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath $runDir -Recurse -Force -ErrorAction SilentlyContinue
}
