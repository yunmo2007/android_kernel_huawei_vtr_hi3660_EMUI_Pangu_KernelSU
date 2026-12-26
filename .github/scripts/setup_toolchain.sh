#!/usr/bin/env bash
# Ensure the Coconutat/ToolChains linaro_gcc_5.5 toolchain is present.
#
# The workflow restores actions/cache first. This script is the cache-miss
# fallback: it clones the configured branch, retrying with a full clone if the
# shallow branch clone fails. The kernel requires GCC >= 5.1 for arm64, so the
# toolchain must stay on the linaro_gcc_5.5 branch (not 4.9).
set -euo pipefail

TOOLCHAIN_DIR="${TOOLCHAIN_DIR:-$HOME/toolchains/linaro_gcc_5.5}"
TOOLCHAIN_REPO="${TOOLCHAIN_REPO:-https://github.com/Coconutat/ToolChains.git}"
TOOLCHAIN_BRANCH="${TOOLCHAIN_BRANCH:-linaro_gcc_5.5}"
GCC_BIN="$TOOLCHAIN_DIR/bin/aarch64-linux-gnu-gcc"

# This script removes a partially populated toolchain directory. Keep the
# target under the runner's home directory so a bad TOOLCHAIN_DIR cannot make
# rm -rf escape to an unrelated path.
case "$TOOLCHAIN_DIR" in
    "$HOME"/toolchains/*) ;;
    *)
        echo "::error::Refusing to manage TOOLCHAIN_DIR outside \$HOME/toolchains: $TOOLCHAIN_DIR"
        exit 1
        ;;
esac

mkdir -p "$(dirname "$TOOLCHAIN_DIR")"

if [ ! -x "$GCC_BIN" ]; then
    echo "Toolchain cache miss: cloning $TOOLCHAIN_REPO (branch $TOOLCHAIN_BRANCH)"
    rm -rf "$TOOLCHAIN_DIR"
    if ! git clone --depth 1 --branch "$TOOLCHAIN_BRANCH" "$TOOLCHAIN_REPO" "$TOOLCHAIN_DIR"; then
        echo "::warning::Branch clone of the GCC 5.5 toolchain failed; retrying with a full clone"
        rm -rf "$TOOLCHAIN_DIR"
        git clone "$TOOLCHAIN_REPO" "$TOOLCHAIN_DIR"
        git -C "$TOOLCHAIN_DIR" checkout "$TOOLCHAIN_BRANCH"
    fi
    # Only the binaries are consumed by the build. Dropping the clone metadata
    # keeps the actions/cache archive smaller.
    rm -rf "$TOOLCHAIN_DIR/.git"
fi

if [ ! -x "$GCC_BIN" ]; then
    echo "::error::GCC 5.5 toolchain not found at $GCC_BIN"
    exit 1
fi

"$GCC_BIN" --version | head -n 1
if ! "$GCC_BIN" -dumpversion | grep -q '^5\.5'; then
    echo "::error::Expected GCC 5.5 from $TOOLCHAIN_REPO@$TOOLCHAIN_BRANCH, got:"
    "$GCC_BIN" --version | head -n 1
    exit 1
fi

if [ -n "${GITHUB_ENV:-}" ]; then
    echo "TOOLCHAIN_DIR=$TOOLCHAIN_DIR" >> "$GITHUB_ENV"
fi
if [ -n "${GITHUB_PATH:-}" ]; then
    echo "$TOOLCHAIN_DIR/bin" >> "$GITHUB_PATH"
fi
