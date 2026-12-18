param(
    [string]$Emsdk = $env:EMSDK,
    [string]$BuildDir = "",
    [string]$OutDir = ""
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $BuildDir) { $BuildDir = Join-Path $repo "build\wasm-emscripten-web" }
if (-not $OutDir) { $OutDir = Join-Path $repo "web\dist" }

$emcc = Get-Command emcc -ErrorAction SilentlyContinue
if (-not $Emsdk -and $emcc) {
    $Emsdk = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $emcc.Source))
}
if (-not $Emsdk) {
    throw "Set EMSDK to the emsdk root (after 'emsdk install latest' and 'emsdk activate latest') or run from an Emscripten environment."
}
$toolchain = Join-Path $Emsdk "upstream\emscripten\cmake\Modules\Platform\Emscripten.cmake"
if (-not (Test-Path $toolchain)) {
    $toolchain = Join-Path $Emsdk "emscripten\cmake\Modules\Platform\Emscripten.cmake"
}
if (-not (Test-Path $toolchain)) {
    throw "Could not find the Emscripten CMake toolchain under '$Emsdk'."
}

New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$generatorArgs = @()
if (Get-Command ninja -ErrorAction SilentlyContinue) {
    $generatorArgs = @("-G", "Ninja")
}
& cmake -S (Join-Path $repo "wasm") -B $BuildDir @generatorArgs `
    -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_TOOLCHAIN_FILE="$toolchain"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$moduleJs = Join-Path $BuildDir "mandelbrot_core.js"
$moduleWasm = Join-Path $BuildDir "mandelbrot_core.wasm"
if (-not (Test-Path $moduleJs) -or -not (Test-Path $moduleWasm)) {
    throw "WASM build did not produce mandelbrot_core.js/.wasm in $BuildDir"
}

if (Test-Path $OutDir) { Remove-Item -Recurse -Force $OutDir }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $OutDir "wasm") | Out-Null
Copy-Item (Join-Path $repo "web\index.html") $OutDir
Copy-Item (Join-Path $repo "web\styles.css") $OutDir
Copy-Item (Join-Path $repo "web\manifest.webmanifest") $OutDir
Copy-Item (Join-Path $repo "web\sw.js") $OutDir
Copy-Item (Join-Path $repo "web\src") (Join-Path $OutDir "src") -Recurse
Copy-Item (Join-Path $repo "web\vendor") (Join-Path $OutDir "vendor") -Recurse
Copy-Item (Join-Path $repo "web\icons") (Join-Path $OutDir "icons") -Recurse
Copy-Item $moduleJs (Join-Path $OutDir "wasm\mandelbrot_core.js")
Copy-Item $moduleWasm (Join-Path $OutDir "wasm\mandelbrot_core.wasm")
Write-Output "Built static web site: $OutDir"
Write-Output "Serve locally with: py -m http.server 8000 --directory `"$OutDir`""
