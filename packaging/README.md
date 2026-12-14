# Release packages

The platform workflows build runnable packages on pushes to `main` and `v*`
tags (pull requests still build and test, but skip packaging) and upload them
as GitHub Actions artifacts:

| Artifact | Contents |
|---|---|
| `package-windows-x64` | `MandelbrotExplorer-0.7.0-windows-x64.zip` / `.tar.gz` (CPU; OpenCV + VC runtime bundled) |
| `package-linux-x86_64` | `MandelbrotExplorer-0.7.0-linux-x86_64.tar.gz` (CPU; OpenCV/FFmpeg dependencies bundled, `$ORIGIN` RUNPATH) |
| `package-macos-arm64` | `MandelbrotExplorer-0.7.0-macos-arm64.tar.gz` / `.zip` (CPU; requires `brew install opencv`) |

Each artifact also contains `RUNNING.txt`, `LICENSE`, `README.md`,
`CHANGELOG.md`, `THIRD_PARTY_NOTICES.txt`, and `docs/`. Checksums are uploaded
next to the archives.

## Attach to a GitHub Release

The Python-wheel workflow creates the Release from a `v*` tag and uploads the
wheels. The application packages are separate artifacts; download them from
the corresponding Actions runs and attach them to the same release, for
example:

```bash
gh release upload v0.7.0 \
  MandelbrotExplorer-0.7.0-windows-x64.zip \
  MandelbrotExplorer-0.7.0-windows-x64.tar.gz \
  MandelbrotExplorer-0.7.0-linux-x86_64.tar.gz \
  MandelbrotExplorer-0.7.0-macos-arm64.tar.gz \
  MandelbrotExplorer-0.7.0-macos-arm64.zip \
  --clobber
```

The Windows/Linux CI packages are CPU-only; to ship GPU-enabled application
packages, build with `MANDELBROT_EXPLORER_WITH_GPU=ON` (Vulkan) or
`MANDELBROT_EXPLORER_WITH_CUDA=ON` (CUDA) and bundle the corresponding loader
as the local package does.
