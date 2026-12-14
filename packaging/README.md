# Release packages

All CI packages are GPU-enabled (Vulkan; macOS uses MoltenVK), and the CLI
defaults to `--backend auto`, so a machine with a usable GPU uses it
automatically and falls back to the CPU otherwise.

1. **Main pushes (platform workflows)** — GPU packages uploaded as Actions
   artifacts (pull requests build/test but skip packaging).
2. **`v*` tags (Python wheels workflow)** — GPU packages built by the release
   jobs and attached to the GitHub Release together with the wheels:
   - `package-linux-x86_64`: `MandelbrotExplorer-0.7.0-linux-x86_64.tar.gz`
     (Vulkan + bundled loader/OpenCV/FFmpeg)
   - `package-windows-x64`: `...-windows-x64.zip` / `.tar.gz`
     (Vulkan + `vulkan-1.dll`; CUDA is not included)
   - `package-macos-arm64`: `...-macos-arm64.tar.gz` / `.zip`
     (Vulkan via MoltenVK; requires `brew install opencv vulkan-loader molten-vk`)

Each artifact also contains `RUNNING.txt`, `LICENSE`, `README.md`,
`CHANGELOG.md`, `THIRD_PARTY_NOTICES.txt`, `docs/`, and SHA256 checksums.

On consumer GPUs float64 may still choose the CPU by the FP64 policy; use
`--precision float32` for GPU preview/export. The Windows/Linux packages bundle
their Vulkan loader; the macOS package uses the Homebrew loader/MoltenVK.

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
