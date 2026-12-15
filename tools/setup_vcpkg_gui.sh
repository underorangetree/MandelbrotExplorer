#!/usr/bin/env bash
# Installs the optional preview GUI dependencies with vcpkg for CI. Uses an
# existing vcpkg checkout when available and bootstraps a temporary one
# otherwise, so macOS/Linux GitHub runners without a preinstalled vcpkg work
# too (including ARM64 runners).
set -euo pipefail

vcpkg="${VCPKG_INSTALLATION_ROOT:-}"
if [ -z "$vcpkg" ] || [ ! -x "$vcpkg/vcpkg" ]; then
    for candidate in /usr/local/share/vcpkg /opt/vcpkg "$HOME/vcpkg"; do
        if [ -x "$candidate/vcpkg" ]; then
            vcpkg="$candidate"
            break
        fi
    done
fi
if [ -z "$vcpkg" ] || [ ! -x "$vcpkg/vcpkg" ]; then
    vcpkg="${RUNNER_TEMP:-$HOME}/vcpkg"
    if [ ! -x "$vcpkg/vcpkg" ]; then
        git clone --depth 1 https://github.com/microsoft/vcpkg.git "$vcpkg"
        "$vcpkg/bootstrap-vcpkg.sh" -disableMetrics
    fi
fi

"$vcpkg/vcpkg" install "imgui[glfw-binding,opengl3-binding]" glfw3 glad --clean-after-build
if [ -n "${GITHUB_ENV:-}" ]; then
    echo "VCPKG_ROOT=$vcpkg" >> "$GITHUB_ENV"
fi
echo "VCPKG_ROOT=$vcpkg"
