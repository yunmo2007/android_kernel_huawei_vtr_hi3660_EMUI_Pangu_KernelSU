#!/usr/bin/env bash
# Build and package ONE matrix entry for the Pangu kernel CI.
#
# Environment (supplied from the workflow matrix):
#   DEVICE, TARGET, VARIANT, VARIANT_SLUG, DEFCONFIG
#   SUSFS (true/false), KPM (true/false)
#   KSU_REPO, KSU_BRANCH, KSU_CLONE_DIR, SUSFS_VERSION (empty = auto)
#   RUN_NUMBER, RUN_ATTEMPT
#
# KSU builds:
#   - clone the configured KSU repo/branch at full history (latest commit)
#   - fall back to a full clone + nearest tag if branch checkout fails
#   - apply KSU_not_kprobe_base_file/<target>/, then the SUSFS overlay
#   - symlink drivers/kernelsu and wire drivers/Makefile + drivers/Kconfig
# Stock builds skip all KSU source/overlay steps.
set -euo pipefail

: "${DEVICE:?DEVICE is required}"
: "${TARGET:?TARGET is required}"
: "${VARIANT:?VARIANT is required}"
: "${VARIANT_SLUG:?VARIANT_SLUG is required}"
: "${DEFCONFIG:?DEFCONFIG is required}"

SUSFS="${SUSFS:-false}"
KPM="${KPM:-false}"
KSU_REPO="${KSU_REPO:-}"
KSU_BRANCH="${KSU_BRANCH:-}"
KSU_CLONE_DIR="${KSU_CLONE_DIR:-}"
SUSFS_VERSION="${SUSFS_VERSION:-}"
RUN_NUMBER="${RUN_NUMBER:-${GITHUB_RUN_NUMBER:-0}}"
RUN_ATTEMPT="${RUN_ATTEMPT:-${GITHUB_RUN_ATTEMPT:-1}}"

if [ -n "${GITHUB_WORKSPACE:-}" ]; then
    REPO_ROOT="$GITHUB_WORKSPACE"
else
    REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
fi
cd "$REPO_ROOT"

export LANG=C.UTF-8
export LC_ALL=C.UTF-8
export ARCH=arm64
export SUBARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-
export GIT_TERMINAL_PROMPT=0

KSU_COMMIT=""
KSU_DESCRIBE=""
KSU_BRANCH_ACTUAL=""
KSU_FALLBACK_TAG=""
KSU_SOURCE_PATCHES=""
SUSFS_OVERLAY_USED=""
SUSFS_VERSION_USED=""

die() {
    echo "::error::$*"
    exit 1
}

# ---------------------------------------------------------------------------
# Toolchain / interpreter setup
# ---------------------------------------------------------------------------
TOOLCHAIN_DIR="${TOOLCHAIN_DIR:-$HOME/toolchains/linaro_gcc_5.5}"
[ -x "$TOOLCHAIN_DIR/bin/aarch64-linux-gnu-gcc" ] || \
    die "GCC 5.5 toolchain missing at $TOOLCHAIN_DIR; run .github/scripts/setup_toolchain.sh first"
export PATH="$TOOLCHAIN_DIR/bin:$PATH"
export TOOLCHAIN_DIR

GCC_VERSION="$("$TOOLCHAIN_DIR/bin/aarch64-linux-gnu-gcc" --version | head -n 1)"

# Kernel 4.9 and tools/mkbootimg historically invoke `python`. Prefer python2
# when it exists; otherwise provide python3 under the name `python`.
SHIM_DIR="${RUNNER_TEMP:-/tmp}/pangu-ci-bin"
mkdir -p "$SHIM_DIR"
if command -v python2 >/dev/null 2>&1; then
    ln -sfn "$(command -v python2)" "$SHIM_DIR/python"
    echo "Using python2 for scripts that invoke 'python'"
elif command -v python >/dev/null 2>&1; then
    echo "Using existing 'python': $(command -v python)"
else
    if command -v python3 >/dev/null 2>&1; then
        ln -sfn "$(command -v python3)" "$SHIM_DIR/python"
        echo "::warning::python2 is not installed; linking 'python' to python3 for this build"
    else
        echo "::warning::No python interpreter found; tools/mkbootimg may fail"
    fi
fi
if command -v python >/dev/null 2>&1; then
    python_major="$(python -c 'import sys; print(sys.version_info[0])' 2>/dev/null || true)"
    if [ "$python_major" != "2" ]; then
        echo "::warning::'python' resolves to Python ${python_major:-unknown}; kernel 4.9/mkbootimg scripts may expect python2"
    fi
fi
export PATH="$SHIM_DIR:$PATH"

echo "== Pangu CI build =="
echo "device=$DEVICE target=$TARGET variant=$VARIANT defconfig=$DEFCONFIG susfs=$SUSFS kpm=$KPM"
echo "compiler=$GCC_VERSION"
echo "host=$(uname -a); cpus=$(nproc)"

case "$SUSFS" in true|false) ;; *) die "SUSFS must be true or false, got: $SUSFS" ;; esac
case "$KPM" in true|false) ;; *) die "KPM must be true or false, got: $KPM" ;; esac

[ -f "arch/arm64/configs/$DEFCONFIG" ] || die "Missing defconfig arch/arm64/configs/$DEFCONFIG"

# ---------------------------------------------------------------------------
# KSU source, overlays, and driver wiring
# ---------------------------------------------------------------------------
clone_ksu_source() {
    local repo="$1"
    local branch="$2"
    local dest="$3"
    local url="https://github.com/${repo}.git"
    local tag

    mkdir -p "$(dirname "$dest")"
    rm -rf "$dest"

    echo "Cloning $url branch '$branch' (full history, no shallow clone)"
    if git clone --branch "$branch" "$url" "$dest"; then
        return 0
    fi

    echo "::warning::Could not clone/check out branch '$branch' of $repo; falling back to a full clone and the nearest tag"
    rm -rf "$dest"
    git clone "$url" "$dest" || die "Failed to clone $repo even without a branch"

    # The default branch is now checked out. Use the tag nearest to it; if
    # there is no reachable tag, use the newest version-sorted tag.
    tag="$(git -C "$dest" describe --tags --abbrev=0 2>/dev/null || true)"
    if [ -z "$tag" ]; then
        tag="$(git -C "$dest" tag --sort=-v:refname | head -n 1 || true)"
    fi
    [ -n "$tag" ] || die "$repo has no tags; cannot fall back from missing branch '$branch'"
    echo "Falling back to tag: $tag"
    git -C "$dest" checkout "$tag"
    KSU_FALLBACK_TAG="$tag"
}

apply_ksu_source_patches() {
    local target="$1"
    local source_dir="$2"
    local target_root="$REPO_ROOT/KSU_manager_patch_file/$target"
    local patch_root="$target_root"
    local patch

    # Prefer patches keyed by the configured KSU branch.  This keeps
    # target-specific forks (for example a SUSFS fork) from receiving patches
    # meant for the upstream branch.
    if [ -n "${KSU_BRANCH:-}" ] && [ -d "$target_root/$KSU_BRANCH" ]; then
        patch_root="$target_root/$KSU_BRANCH"
    fi

    [ -d "$patch_root" ] || return 0

    # Optional version subdirectories are allowed. Patches are applied in
    # lexical order after the upstream source is checked out.
    while IFS= read -r patch; do
        echo "Applying KSU source patch: $patch"
        git -C "$source_dir" apply --check "$patch" || \
            die "KSU source patch does not apply: $patch"
        git -C "$source_dir" apply --whitespace=nowarn "$patch" || \
            die "Failed to apply KSU source patch: $patch"
        KSU_SOURCE_PATCHES="${KSU_SOURCE_PATCHES}${KSU_SOURCE_PATCHES:+ }$patch"
    done < <(find "$patch_root" -type f -name '*.patch' -print | sort)
}

wire_ksu_driver() {
    local source_dir="$1"
    local kernel_dir="$source_dir/kernel"
    local link_target

    [ -d "$kernel_dir" ] || die "KSU source $source_dir does not contain a kernel/ directory"
    [ -d "$source_dir/.git" ] || die "KSU source $source_dir is not a real git checkout (needed by KSU Kbuild)"

    rm -rf "$REPO_ROOT/drivers/kernelsu"
    link_target="$(realpath --relative-to="$REPO_ROOT/drivers" "$kernel_dir")"
    ln -s "$link_target" "$REPO_ROOT/drivers/kernelsu"
    echo "drivers/kernelsu -> $link_target"

    # The $(CONFIG_KSU) here is literal Kbuild syntax, not shell expansion.
    # shellcheck disable=SC2016
    if ! grep -Fq 'obj-$(CONFIG_KSU) += kernelsu/' "$REPO_ROOT/drivers/Makefile"; then
        # shellcheck disable=SC2016
        printf '\nobj-$(CONFIG_KSU) += kernelsu/\n' >> "$REPO_ROOT/drivers/Makefile"
    fi

    python3 - "$REPO_ROOT/drivers/Kconfig" <<'PY'
import sys
from pathlib import Path

path = Path(sys.argv[1])
text = path.read_text()
line = 'source "drivers/kernelsu/Kconfig"\n'
if line not in text:
    index = text.rfind('endmenu')
    if index < 0:
        raise SystemExit(f"No top-level endmenu found in {path}")
    path.write_text(text[:index] + line + text[index:])
PY
}

apply_susfs_overlay() {
    local target="$1"
    local root="$REPO_ROOT/KSU_Susfs_base_file"
    local version="$SUSFS_VERSION"
    local source_dir=""
    local candidate

    [ -d "$root" ] || die "SUSFS requested for $target but $root does not exist"

    if [ -n "$version" ]; then
        if [ -d "$root/$version/$target" ]; then
            source_dir="$root/$version/$target"
        elif [ -d "$root/$version/fs" ] || [ -d "$root/$version/include" ]; then
            source_dir="$root/$version"
            echo "::warning::No $target-specific SUSFS directory in version $version; using the flat overlay"
        else
            die "SUSFS overlay version '$version' for target '$target' not found under $root"
        fi
        SUSFS_VERSION_USED="$version"
    else
        # Prefer the newest version that has a <version>/<target>/ directory.
        while IFS= read -r candidate; do
            if [ -d "$root/$candidate/$target" ]; then
                version="$candidate"
                source_dir="$root/$candidate/$target"
                break
            fi
        done < <(find "$root" -mindepth 1 -maxdepth 1 -type d -printf '%f\n' | sort -V -r)

        if [ -z "$source_dir" ]; then
            # Current legacy layout: KSU_Susfs_base_file/<version>/fs + include.
            while IFS= read -r candidate; do
                if [ -d "$root/$candidate/fs" ] || [ -d "$root/$candidate/include" ]; then
                    version="$candidate"
                    source_dir="$root/$candidate"
                    break
                fi
            done < <(find "$root" -mindepth 1 -maxdepth 1 -type d -printf '%f\n' | sort -V -r)
            if [ -n "$source_dir" ]; then
                echo "::warning::No KSU_Susfs_base_file/<version>/$target directory; using flat SUSFS overlay $version"
            fi
        fi
        SUSFS_VERSION_USED="$version"
    fi

    if [ -z "$source_dir" ] || [ ! -d "$source_dir" ]; then
        die "SUSFS requested for $target but no overlay exists under $root"
    fi
    echo "Applying SUSFS overlay after manual hooks: $source_dir"
    cp -a "$source_dir/." "$REPO_ROOT/"
    SUSFS_OVERLAY_USED="$source_dir"
}

if [ "$TARGET" != "stock" ]; then
    [ -n "$KSU_REPO" ] || die "KSU_REPO is required for target $TARGET"
    [ -n "$KSU_BRANCH" ] || die "KSU_BRANCH is required for target $TARGET"
    [ -n "$KSU_CLONE_DIR" ] || die "KSU_CLONE_DIR is required for target $TARGET"
    case "$KSU_REPO" in */*) ;; *) die "KSU_REPO must look like owner/name, got: $KSU_REPO" ;; esac
    case "$KSU_CLONE_DIR" in
        *[!A-Za-z0-9._-]*|.|..) die "Unsafe KSU_CLONE_DIR: $KSU_CLONE_DIR" ;;
    esac

    KSU_SOURCE_DIR="$REPO_ROOT/$KSU_CLONE_DIR"
    clone_ksu_source "$KSU_REPO" "$KSU_BRANCH" "$KSU_SOURCE_DIR"
    KSU_COMMIT="$(git -C "$KSU_SOURCE_DIR" rev-parse HEAD)"
    KSU_DESCRIBE="$(git -C "$KSU_SOURCE_DIR" describe --tags --always 2>/dev/null || echo none)"
    KSU_BRANCH_ACTUAL="$(git -C "$KSU_SOURCE_DIR" rev-parse --abbrev-ref HEAD)"
    echo "KSU source resolved: repo=$KSU_REPO branch=$KSU_BRANCH commit=$KSU_COMMIT describe=$KSU_DESCRIBE actual_ref=$KSU_BRANCH_ACTUAL"
    if [ -n "$KSU_FALLBACK_TAG" ]; then
        echo "KSU fallback tag in use: $KSU_FALLBACK_TAG"
    fi

    apply_ksu_source_patches "$TARGET" "$KSU_SOURCE_DIR"

    MANUAL_OVERLAY="$REPO_ROOT/KSU_not_kprobe_base_file/$TARGET"
    if [ ! -d "$MANUAL_OVERLAY" ]; then
        die "Missing manual hook overlay directory $MANUAL_OVERLAY"
    fi
    if [ -z "$(find "$MANUAL_OVERLAY" -mindepth 1 -print -quit)" ]; then
        die "Manual hook overlay directory $MANUAL_OVERLAY is empty"
    fi
    echo "Applying manual hook overlay: $MANUAL_OVERLAY"
    cp -a "$MANUAL_OVERLAY/." "$REPO_ROOT/"

    if [ "$SUSFS" = "true" ]; then
        apply_susfs_overlay "$TARGET"
    else
        echo "SUSFS not requested for this variant"
    fi

    wire_ksu_driver "$KSU_SOURCE_DIR"
else
    echo "Stock build: skipping KSU source, manual hooks, SUSFS overlays, and driver wiring"
fi

# The repository's scripts have lost executable bits in several places. CI
# needs them executable for Kbuild/mkbootimg.
echo "Setting executable bits under $REPO_ROOT"
chmod -R u+x "$REPO_ROOT"

# ---------------------------------------------------------------------------
# Configure, patch Spectre options, build
# ---------------------------------------------------------------------------
MAKE_ARGS=(O=out ARCH=arm64 SUBARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE")

echo "== make $DEFCONFIG =="
make "${MAKE_ARGS[@]}" "$DEFCONFIG"

# SUSFS overrides: BakaSU/SukiSU use v2.4.0 inline hooks; KernelSU-Next uses
# the sidex15 legacy-susfs-v2 fork with v2.1.0. BakaSU's manual/tracepoint
# choice must be cleared so KSU_SUSFS wins.
if [ "$SUSFS" = "true" ]; then
    case "$TARGET" in
        bakasu|sukisu)
            ./scripts/config --file out/.config \
                --disable KSU_TRACEPOINT_HOOK \
                --disable KSU_MANUAL_HOOK \
                --disable KSU_TAMPER_SYSCALL_TABLE \
                --disable KSU_HACK_ARM64_BRANCH_LINK \
                --disable KSU_SUSFS_AUTO_ADD_SUS_BIND_MOUNT \
                --disable KSU_SUSFS_AUTO_ADD_SUS_KSU_DEFAULT_MOUNT \
                --disable KSU_SUSFS_AUTO_ADD_TRY_UMOUNT_FOR_BIND_MOUNT \
                --disable KSU_SUSFS_TRY_UMOUNT \
                --disable KSU_SUSFS_SPOOF_PROC_CMDLINE \
                --disable KSU_SUSFS_SUS_OVERLAYFS \
                --disable KSU_SUSFS_SUS_SU \
                --enable KSU_SUSFS \
                --enable KSU_SUSFS_INLINE_HOOK \
                --enable KSU_LSM_SECURITY_HOOKS \
                --enable KSU_SUSFS_SUS_PATH \
                --enable KSU_SUSFS_SUS_MOUNT \
                --enable KSU_SUSFS_SUS_KSTAT \
                --enable KSU_SUSFS_SPOOF_UNAME \
                --enable KSU_SUSFS_ENABLE_LOG \
                --enable KSU_SUSFS_HIDE_KSU_SUSFS_SYMBOLS \
                --enable KSU_SUSFS_SPOOF_CMDLINE_OR_BOOTCONFIG \
                --enable KSU_SUSFS_OPEN_REDIRECT \
                --enable KSU_SUSFS_SUS_MAP \
                --enable KSU_SUSFS_PRIORITY_UID_FILTER
            ;;
        kernelsu-next)
            # sidex15/KernelSU-Next legacy-susfs-v2 uses SUSFS v2.1.0.
            ./scripts/config --file out/.config \
                --disable KSU_SUSFS_AUTO_ADD_SUS_BIND_MOUNT \
                --disable KSU_SUSFS_AUTO_ADD_SUS_KSU_DEFAULT_MOUNT \
                --disable KSU_SUSFS_AUTO_ADD_TRY_UMOUNT_FOR_BIND_MOUNT \
                --disable KSU_SUSFS_SPOOF_PROC_CMDLINE \
                --disable KSU_SUSFS_SUS_OVERLAYFS \
                --disable KSU_SUSFS_SUS_SU \
                --disable KSU_SUSFS_HAS_MAGIC_MOUNT \
                --enable KSU \
                --enable KSU_DEBUG \
                --enable KSU_MANUAL_HOOK \
                --disable KSU_KPROBES_HOOK \
                --disable KSU_SYSCALL_TABLE_HOOK \
                --enable KSU_SUSFS \
                --enable KSU_SUSFS_SUS_PATH \
                --enable KSU_SUSFS_SUS_MOUNT \
                --enable KSU_SUSFS_SUS_KSTAT \
                --enable KSU_SUSFS_TRY_UMOUNT \
                --enable KSU_SUSFS_SPOOF_UNAME \
                --enable KSU_SUSFS_ENABLE_LOG \
                --enable KSU_SUSFS_HIDE_KSU_SUSFS_SYMBOLS \
                --enable KSU_SUSFS_SPOOF_CMDLINE_OR_BOOTCONFIG \
                --enable KSU_SUSFS_OPEN_REDIRECT \
                --enable KSU_SUSFS_SUS_MAP \
                --disable KSU_SUSFS_SUS_MEMFD
            ;;
    esac
fi

# Kernel code references Spectre-BHB helpers compiled only when
# CONFIG_HARDEN_BRANCH_PREDICTOR is enabled. P10 and KSU defconfigs turn it off;
# these two symbols must be on for the build/link to work.
echo "== Enabling HARDEN_BRANCH_PREDICTOR + MITIGATE_SPECTRE_BRANCH_HISTORY =="
./scripts/config \
    --file out/.config \
    --enable HARDEN_BRANCH_PREDICTOR \
    --enable MITIGATE_SPECTRE_BRANCH_HISTORY
make "${MAKE_ARGS[@]}" olddefconfig

grep -q '^CONFIG_HARDEN_BRANCH_PREDICTOR=y$' out/.config || \
    die "CONFIG_HARDEN_BRANCH_PREDICTOR did not stay enabled after olddefconfig"
grep -q '^CONFIG_MITIGATE_SPECTRE_BRANCH_HISTORY=y$' out/.config || \
    die "CONFIG_MITIGATE_SPECTRE_BRANCH_HISTORY did not stay enabled after olddefconfig"

echo "== make -j$(nproc) =="
make "${MAKE_ARGS[@]}" -j"$(nproc)"

IMAGE_GZ="out/arch/arm64/boot/Image.gz"
if [ ! -f "$IMAGE_GZ" ]; then
    if [ -f "out/arch/arm64/boot/Image" ]; then
        gzip -c "out/arch/arm64/boot/Image" > "$IMAGE_GZ"
        echo "::warning::Image.gz was not produced by the kernel build; created it from Image"
    else
        die "No Image.gz or Image found under out/arch/arm64/boot"
    fi
fi

# ---------------------------------------------------------------------------
# Package boot images (historical Pangu cmdline/offsets)
# ---------------------------------------------------------------------------
ARTIFACT_DIR="$REPO_ROOT/artifacts/${DEVICE}_${TARGET}_${VARIANT_SLUG}"
case "$ARTIFACT_DIR" in
    "$REPO_ROOT"/artifacts/*) ;;
    *) die "Refusing to clean artifact directory outside $REPO_ROOT/artifacts: $ARTIFACT_DIR" ;;
esac
rm -rf "$ARTIFACT_DIR"
mkdir -p "$ARTIFACT_DIR"

CMDLINE_BASE="loglevel=4 initcall_debug=n page_tracker=on slub_min_objects=16 unmovable_isolate1=2:192M,3:224M,4:256M printktimer=0xfff0a000,0x534,0x538"
OUTPUT_PREFIX="Pangu_${DEVICE}_${TARGET}_${VARIANT_SLUG}_run${RUN_NUMBER}_attempt${RUN_ATTEMPT}"

for selinux in enforcing permissive; do
    echo "Packing $selinux boot image"
    ./tools/mkbootimg \
        --kernel "$IMAGE_GZ" \
        --base 0x0 \
        --cmdline "$CMDLINE_BASE androidboot.selinux=${selinux} buildvariant=user" \
        --tags_offset 0x07A00000 \
        --kernel_offset 0x00080000 \
        --ramdisk_offset 0x07c00000 \
        --header_version 1 \
        --os_version 9 \
        --os_patch_level 2020-09-05 \
        --output "$ARTIFACT_DIR/${OUTPUT_PREFIX}_${selinux}.img"
done

for selinux in enforcing permissive; do
    [ -s "$ARTIFACT_DIR/${OUTPUT_PREFIX}_${selinux}.img" ] || \
        die "Boot image was not created: $ARTIFACT_DIR/${OUTPUT_PREFIX}_${selinux}.img"
done

BUILD_INFO="$ARTIFACT_DIR/${OUTPUT_PREFIX}_build-info.txt"
{
    echo "device=$DEVICE"
    echo "target=$TARGET"
    echo "variant=$VARIANT"
    echo "variant_slug=$VARIANT_SLUG"
    echo "defconfig=$DEFCONFIG"
    echo "susfs=$SUSFS"
    echo "kpm=$KPM"
    echo "susfs_version_requested=$SUSFS_VERSION"
    echo "susfs_version_used=$SUSFS_VERSION_USED"
    echo "susfs_overlay=$SUSFS_OVERLAY_USED"
    echo "ksu_repo=$KSU_REPO"
    echo "ksu_branch=$KSU_BRANCH"
    echo "ksu_clone_dir=$KSU_CLONE_DIR"
    echo "ksu_commit=$KSU_COMMIT"
    echo "ksu_describe=$KSU_DESCRIBE"
    echo "ksu_actual_ref=$KSU_BRANCH_ACTUAL"
    echo "ksu_source_patches=$KSU_SOURCE_PATCHES"
    echo "ksu_fallback_tag=$KSU_FALLBACK_TAG"
    echo "toolchain_dir=$TOOLCHAIN_DIR"
    echo "compiler=$GCC_VERSION"
    echo "run_number=$RUN_NUMBER"
    echo "run_attempt=$RUN_ATTEMPT"
    echo "github_sha=${GITHUB_SHA:-}"
    echo "github_ref=${GITHUB_REF:-}"
    echo "spectre_harden_branch_predictor=y"
    echo "spectre_mitigate_branch_history=y"
    echo "kernel_image_sha256=$(sha256sum "$IMAGE_GZ" | awk '{print $1}')"
    echo "enforcing_sha256=$(sha256sum "$ARTIFACT_DIR/${OUTPUT_PREFIX}_enforcing.img" | awk '{print $1}')"
    echo "permissive_sha256=$(sha256sum "$ARTIFACT_DIR/${OUTPUT_PREFIX}_permissive.img" | awk '{print $1}')"
} > "$BUILD_INFO"

echo "== Build complete =="
ls -lh "$ARTIFACT_DIR"
