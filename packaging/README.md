# Release packages

The project publishes GPU-enabled application packages for Windows, Linux and
macOS, plus Python wheels. The CLI defaults to `--backend auto`, so a usable GPU
is used automatically and CPU fallback works everywhere.

## CI builds

1. **Main pushes (platform workflows)** — GPU packages uploaded as Actions
   artifacts (pull requests build/test but skip packaging).
2. **`v*` tags (Python wheels workflow)** — GPU packages built by the release
   jobs and attached to the GitHub Release together with the wheels:
   - `package-linux-x86_64`: `MandelbrotExplorer-0.8.0-linux-x86_64.tar.gz`
     (Vulkan + bundled loader/OpenCV/FFmpeg/MPFR/GMP + optional GUI preview)
   - `package-windows-x64`: `...-windows-x64.zip` / `.tar.gz` plus
     `...-windows-x64-setup.exe` (NSIS installer)
     (Vulkan + `vulkan-1.dll` + bundled MPFR/GMP/GLFW/OpenCV/VC++ runtime; CUDA is not included)
   - `package-macos-arm64`: `...-macos-arm64.tar.gz` / `.zip`
     (macOS 15+ arm64; Vulkan via MoltenVK; high-precision via Homebrew MPFR/GMP;
     requires `brew install opencv vulkan-loader molten-vk mpfr gmp`)

Each package contains `RUNNING.txt`, `LICENSE`, `README.md`, `CHANGELOG.md`,
`THIRD_PARTY_NOTICES.txt` and `docs/`. All application packages enable
`MANDELBROT_EXPLORER_WITH_GUI=ON` and include the CLI executable
`MandelbrotExplorerCLI` and the GUI executable `MandelbrotExplorer`
(the GUI dependencies GLFW/ImGui/glad come from vcpkg; Linux/macOS link them
statically and Windows ships `glfw3.dll`). The package jobs smoke-test both the
CLI (`MandelbrotExplorerCLI --version`) and GUI (`MandelbrotExplorer --selftest`)
in a temporary directory.
Windows packaging also installs NSIS (`choco install nsis -y`) and builds the
optional `-setup.exe` installer with `tools/build_windows_installer.ps1` and
`packaging/windows/installer.nsi`. The installer defaults to a per-user install
under `%LOCALAPPDATA%\Programs\MandelbrotExplorer` (no administrator prompt),
creates Start Menu and optional desktop shortcuts, offers optional C ABI
development files, registers an uninstaller in Apps & Features, and supports
silent `/S` install/uninstall. A separate smoke step runs the installer
silently, launches the installed CLI (`MandelbrotExplorerCLI --version`) and
GUI (`MandelbrotExplorer --selftest`), then tests the silent uninstaller and
verifies cleanup. The installer is currently unsigned,
so downloaded copies may trigger SmartScreen's unknown-publisher warning.
Each platform also uploads a separate `SHA256SUMS-*.txt` release asset next to
the archives; the Windows checksum file includes the installer.

## Tag release flow

On a `v*` tag, `.github/workflows/python-wheels.yml` runs:

1. `check-version` verifies the tag matches the CMake/Python versions and the
   `CHANGELOG.md` section exists.
2. `wheel-linux` and `wheel` (Windows/macOS) build and smoke-test the wheels.
3. `package-linux`, `package-windows`, `package-macos` build the GPU packages.
4. `release` extracts the matching `CHANGELOG.md` section with
   `tools/changelog_section.py` as the release body, creates or updates the
   GitHub Release, and uploads all wheels, app packages and checksum files
   with `--clobber`.
5. `publish` runs only after `release` succeeds and pushes the wheels to PyPI
   (Trusted Publishing, `skip-existing`).

A packaging failure therefore blocks PyPI, so a tag cannot publish a partial
release. To dry-run the jobs without publishing, use **Run workflow** on `main`:
`release` and `publish` are skipped unless the ref is a `v*` tag.

The `release` job checks out the repository and runs
`tools/changelog_section.py "$GITHUB_REF_NAME"` to write the detailed matching
`CHANGELOG.md` section as the GitHub Release body instead of the auto-generated
`Full Changelog` link. Re-running the workflow re-uploads assets but leaves an
existing release body untouched, so manual edits survive. `v0.8.0` was released
with 12 assets (three wheels, three platform archives, Windows `-setup.exe`
and three checksum files) and three wheels published to PyPI.

## Runtime notes

On consumer GPUs float64 may still choose the CPU by the FP64 policy; use
`--precision float32` for GPU preview/export. The Windows/Linux packages bundle
their Vulkan loader; the macOS package uses the Homebrew loader/MoltenVK.

All package jobs enable `MANDELBROT_EXPLORER_WITH_HP=ON` and
`MANDELBROT_EXPLORER_WITH_GUI=ON`. Linux bundles MPFR/GMP and the preview
executable's runtime dependencies through `package_linux_app.sh`, Windows copies
the vcpkg DLLs (including `glfw3.dll`), and macOS uses the Homebrew `mpfr`/`gmp`
runtime with GUI dependencies linked statically from vcpkg. The GUI preview
needs a desktop OpenGL environment (Windows/macOS or X11/OpenGL on Linux); the
Chinese interface needs a system CJK font (Windows/macOS/Linux fonts are
auto-detected, with ImGui's default fallback). The v0.7.0 release assets predate
the HP/GUI integration; the v0.8.0 tag builds include both and the Windows NSIS installer.

## Manual upload

If a release asset upload needs to be repeated manually:

For releases that include the optional Windows installer, upload its
`MandelbrotExplorer-<version>-windows-x64-setup.exe` alongside the archives.

```bash
gh release upload v0.8.0 \
  MandelbrotExplorer-0.8.0-windows-x64.zip \
  MandelbrotExplorer-0.8.0-windows-x64.tar.gz \
  MandelbrotExplorer-0.8.0-windows-x64-setup.exe \
  MandelbrotExplorer-0.8.0-linux-x86_64.tar.gz \
  MandelbrotExplorer-0.8.0-macos-arm64.tar.gz \
  MandelbrotExplorer-0.8.0-macos-arm64.zip \
  --clobber
```
