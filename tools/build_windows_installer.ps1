<#
.SYNOPSIS
Build the optional Windows NSIS installer from a staged install tree.

.DESCRIPTION
The stage directory is the layout produced by cmake --install plus the bundled
runtime DLLs and release documents (the same tree packaged as the Windows zip).
NSIS 3 (makensis) must be installed and on PATH, passed with -Makensis, or
present in the default installation directory.

.EXAMPLE
./tools/build_windows_installer.ps1 `
    -StageDir dist/stage/MandelbrotExplorer-0.7.0-windows-x64 `
    -OutputFile dist/MandelbrotExplorer-0.7.0-windows-x64-setup.exe `
    -Version 0.7.0
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$StageDir,

    [Parameter(Mandatory = $true)]
    [string]$OutputFile,

    [Parameter(Mandatory = $true)]
    [string]$Version,

    [string]$Makensis = ""
)

$ErrorActionPreference = "Stop"

function Resolve-FullPath([string]$Path) {
    return [System.IO.Path]::GetFullPath($Path)
}

$stageFull = Resolve-FullPath $StageDir
if (-not (Test-Path -LiteralPath $stageFull -PathType Container)) {
    throw "Stage directory not found: $stageFull"
}

foreach ($required in @(
    "LICENSE",
    "README.md",
    "CHANGELOG.md",
    "THIRD_PARTY_NOTICES.txt",
    "RUNNING.txt",
    "bin\MandelbrotExplorer.exe",
    "bin\MandelbrotExplorerPreview.exe",
    "docs\preview.md",
    "include\mandelbrot_explorer\mandelbrot_explorer.h",
    "lib\cmake\MandelbrotExplorer\MandelbrotExplorerConfig.cmake"
)) {
    $candidate = Join-Path $stageFull $required
    if (-not (Test-Path -LiteralPath $candidate)) {
        throw "Staged package is missing required file: $candidate"
    }
}

if ($Version -notmatch '^(\d+)\.(\d+)\.(\d+)(?:[-+].*)?$') {
    throw "Version must start with major.minor.patch (got '$Version')"
}
$numericVersion = "$($Matches[1]).$($Matches[2]).$($Matches[3]).0"
$displayVersion = $Version

$stageBytes = (Get-ChildItem -LiteralPath $stageFull -Recurse -File |
    Measure-Object -Property Length -Sum).Sum
$stageSizeKb = [int][Math]::Ceiling($stageBytes / 1024.0)

$nsisCandidates = @()
if ($Makensis) {
    $nsisCandidates += $Makensis
}
$command = Get-Command makensis.exe -ErrorAction SilentlyContinue
if ($command) {
    $nsisCandidates += $command.Source
}
if ($env:MAKENSIS) {
    $nsisCandidates += $env:MAKENSIS
}
$nsisCandidates += @(
    "${env:ProgramFiles(x86)}\NSIS\makensis.exe",
    "$env:ProgramFiles\NSIS\makensis.exe"
)
$makensisPath = $nsisCandidates |
    Where-Object { $_ -and (Test-Path -LiteralPath $_) } |
    Select-Object -First 1
if (-not $makensisPath) {
    throw "makensis.exe not found. Install NSIS 3 (for example: choco install nsis -y or winget install NSIS.NSIS) or pass -Makensis <path>."
}

$outputFull = Resolve-FullPath $OutputFile
$outputDir = Split-Path -Parent $outputFull
if ($outputDir -and -not (Test-Path -LiteralPath $outputDir)) {
    New-Item -ItemType Directory -Path $outputDir -Force | Out-Null
}
if (Test-Path -LiteralPath $outputFull) {
    Remove-Item -LiteralPath $outputFull -Force
}

$scriptPath = Join-Path $PSScriptRoot "..\packaging\windows\installer.nsi"
$scriptPath = Resolve-FullPath $scriptPath
if (-not (Test-Path -LiteralPath $scriptPath)) {
    throw "NSIS script not found: $scriptPath"
}

Write-Host "Building Windows installer with $makensisPath"
Write-Host "  stage:   $stageFull ($stageSizeKb KiB)"
Write-Host "  version: $displayVersion ($numericVersion)"
Write-Host "  output:  $outputFull"

& $makensisPath /V3 /INPUTCHARSET UTF8 `
    "/DSTAGE_DIR=$stageFull" `
    "/DOUTFILE=$outputFull" `
    "/DVERSION=$displayVersion" `
    "/DVERSION_NUMERIC=$numericVersion" `
    "/DSTAGE_SIZE_KB=$stageSizeKb" `
    $scriptPath
if ($LASTEXITCODE -ne 0) {
    throw "makensis failed with exit code $LASTEXITCODE"
}

$installer = Get-Item -LiteralPath $outputFull -ErrorAction SilentlyContinue
if (-not $installer -or $installer.Length -le 0) {
    throw "NSIS did not produce the installer: $outputFull"
}
Write-Host "Created $($installer.FullName) ($($installer.Length) bytes)"
