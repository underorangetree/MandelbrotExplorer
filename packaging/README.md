# Release packages

The project publishes GPU-enabled application packages for Windows, Linux and
macOS, plus Python wheels. The CLI defaults to `--backend auto`, so a usable GPU
is used automatically and CPU fallback works everywhere.

## CI builds

1. **Main pushes (platform workflows)** — GPU packages uploaded as Actions
   artifacts (pull requests build/test but skip packaging).
2. **`v*` tags (Python wheels workflow)** — GPU packages built by the release
   jobs and attached to the GitHub Release together with the wheels:
   - `package-linux-x86_64`: `MandelbrotExplorer-0.7.0-linux-x86_64.tar.gz`
     (Vulkan + bundled loader/OpenCV/FFmpeg/MPFR/GMP)
   - `package-windows-x64`: `...-windows-x64.zip` / `.tar.gz`
     (Vulkan + `vulkan-1.dll` + bundled MPFR/GMP; CUDA is not included)
   - `package-macos-arm64`: `...-macos-arm64.tar.gz` / `.zip`
     (macOS 15+ arm64; Vulkan via MoltenVK; high-precision via Homebrew MPFR/GMP;
     requires `brew install opencv vulkan-loader molten-vk mpfr gmp`)

Each package contains `RUNNING.txt`, `LICENSE`, `README.md`, `CHANGELOG.md`,
`THIRD_PARTY_NOTICES.txt` and `docs/`. Each platform also uploads a separate
`SHA256SUMS-*.txt` release asset next to the archives.

## Tag release flow

On a `v*` tag, `.github/workflows/python-wheels.yml` runs:

1. `check-version` verifies the tag matches the CMake/Python/CHANGELOG version.
2. `wheel-linux` and `wheel` (Windows/macOS) build and smoke-test the wheels.
3. `package-linux`, `package-windows`, `package-macos` build the GPU packages.
4. `release` creates or updates the GitHub Release and uploads all wheels,
   app packages and checksum files with `--clobber`.
5. `publish` runs only after `release` succeeds and pushes the wheels to PyPI
   (Trusted Publishing, `skip-existing`).

A packaging failure therefore blocks PyPI, so a tag cannot publish a partial
release. To dry-run the jobs without publishing, use **Run workflow** on `main`:
`release` and `publish` are skipped unless the ref is a `v*` tag.

The release is created with `gh release create --generate-notes`; its body is
not generated from `CHANGELOG.md`. For v0.7.0 the body was replaced with the
0.7.0 CHANGELOG section. Re-running the workflow re-uploads assets but leaves an
existing release body untouched.

## Runtime notes

On consumer GPUs float64 may still choose the CPU by the FP64 policy; use
`--precision float32` for GPU preview/export. The Windows/Linux packages bundle
their Vulkan loader; the macOS package uses the Homebrew loader/MoltenVK.

All package jobs enable `MANDELBROT_EXPLORER_WITH_HP=ON`. Linux bundles
MPFR/GMP through `package_linux_app.sh`, Windows copies the vcpkg DLLs, and
macOS uses the Homebrew `mpfr`/`gmp` runtime. The v0.7.0 release assets predate
the HP integration; the next tag builds include it.

## Manual upload

If a release asset upload needs to be repeated manually:

```bash
gh release upload v0.7.0 \
  MandelbrotExplorer-0.7.0-windows-x64.zip \
  MandelbrotExplorer-0.7.0-windows-x64.tar.gz \
  MandelbrotExplorer-0.7.0-linux-x86_64.tar.gz \
  MandelbrotExplorer-0.7.0-macos-arm64.tar.gz \
  MandelbrotExplorer-0.7.0-macos-arm64.zip \
  --clobber
```
