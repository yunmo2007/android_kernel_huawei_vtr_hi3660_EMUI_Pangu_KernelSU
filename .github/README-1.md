# Pangu kernel CI

One workflow: [`.github/workflows/pangu-kernel-ci.yml`](workflows/pangu-kernel-ci.yml).
It has no push/pull_request triggers.

## Triggers and branch restriction

- **`workflow_dispatch`** (manual): only prepares/builds when
  `github.ref == refs/heads/9.0-337-ACK_Patch_Public`. Both the `prepare` and
  `build` jobs carry that condition, so dispatching the workflow from any other
  branch/tag skips all jobs. The workflow cannot stop the file from being
  copied to another branch; it just makes it inert there.
- **`schedule`**: `00 12 * * 6` (Saturday 12:00 UTC). GitHub schedules always
  run the workflow file on the repository **default branch** (currently `9.0`).
  A scheduled run therefore builds the code on that branch, and the workflow
  file must exist on the default branch for the schedule to trigger at all.

No inputs are delivered to a scheduled run; the matrix generator uses
`build_mode=全量`, all three KSU targets enabled, `include_resukisu=false`, and
all SUSFS/placeholder checkboxes off.

## `workflow_dispatch` inputs

| Input | Type | Default | Meaning |
| --- | --- | --- | --- |
| `build_mode` | choice | `全量` | `全量` / `原始` / `KSU` (see below) |
| `include_resukisu` | boolean | `false` | Include ReSukiSU (KSU-only) in `全量` and `KSU` modes |
| `ksu_bakasu` | boolean | `true` | BakaSU target (KSU mode) |
| `ksu_sukisu` | boolean | `true` | SukiSU target (KSU mode) |
| `ksu_ksunext` | boolean | `true` | KernelSU-Next target (KSU mode) |
| `susfs` | boolean | `false` | SUSFS extension (KSU mode only) |
| `rekernel` | boolean | `false` | Reserved placeholder; warns and has no effect |
| `droidspace` | boolean | `false` | Reserved placeholder; warns and has no effect |

### Modes

- **`全量`**: stock V9+P10 plus every supported variant for BakaSU, SukiSU and
  KernelSU-Next (currently KSU-only and KSU+SUSFS). ReSukiSU is added (KSU-only)
  only when `include_resukisu` is checked. Target and SUSFS checkboxes are
  ignored: all supported feature combinations are built.
- **`原始`**: stock V9+P10 only. All KSU target/feature/include_resukisu inputs
  are ignored. ReKernel/DroidSpace still emit placeholder warnings if checked.
- **`KSU`**: one variant per selected target with all checked, applicable
  extensions. No applicable extension means a KSU-only variant. ReSukiSU is
  KSU-only. No selected target is an error.

Feature combinations in `全量` are `KSU` and `KSU+SUSFS` for bakasu,
sukisu and kernelsu-next. ReSukiSU is only `KSU`.

## Matrix and jobs

`prepare` runs `gen_matrix.py` and emits `{"include": [...]}` as a job output;
`build` consumes it with `fromJSON(needs.prepare.outputs.matrix)`. Each matrix
entry is one `(device, target, variant)` job. `fail-fast: false`, so one failed
variant does not cancel the others. Each build job compiles once and packs both
enforcing and permissive boot images from that compile.

Matrix fields: `device`, `target`, `variant`, `variant_slug`, `build_name`,
`defconfig`, `susfs`, `susfs_version`, `ksu_repo`, `ksu_branch`,
`ksu_clone_dir`.

## KSU sources and overlays

[`.github/ksu-sources.json`](ksu-sources.json) maps each target to its repository,
branch and in-tree clone directory:

| Target | Source | Branch | Clone dir |
| --- | --- | --- | --- |
| bakasu | `Baka-SU/BakaSU` | `main` | `KernelSU` |
| sukisu | `SukiSU-Nova/SukiSU-Nova` | `builtin-new` | `SukiSU-Nova` |
| kernelsu-next | `KernelSU-Next/KernelSU-Next` | `legacy` | `KernelSU-Next` |
| resukisu | `rksuorg/KernelSU` | `main` | `KernelSU-RKSU` |

KernelSU-Next + SUSFS uses `sidex15/KernelSU-Next@legacy-susfs-v2` with
SUSFS v2.1.0. This is the `legacy-susfs-v2` fork; SUSFS v2.2.0+ is not a
drop-in for it. BakaSU and SukiSU use SUSFS v2.4.0. `susfs_version` in
`ksu-sources.json` pins the overlay version, while `susfs_source` selects the
fork source only for the SUSFS variant. Additional candidate KSU-Next + SUSFS
repositories (none wired into CI yet) are recorded in
[`KSU_manager_patch_file/kernelsu-next/CANDIDATES.md`](../KSU_manager_patch_file/kernelsu-next/CANDIDATES.md).

Checkout explicitly uses `submodules: false`; the stale `tiann/KernelSU`
entry in `.gitmodules` is not fetched (the target clone is created by the build
script instead).

Each build job clones the selected source fresh with full history (no shallow
clone), checks out the configured branch, resolves the latest commit and prints
the commit SHA/describe string. If the branch clone/checkout fails, the script
does a full clone of the repository and checks out the nearest tag (or the
newest version-sorted tag if no tag is reachable) with a warning. The clone is
kept as a real git repository (required for BakaSU/KernelSU-Next versioning).
`drivers/kernelsu` is symlinked to `<clone>/kernel`, `obj-$(CONFIG_KSU) += kernelsu/`
is appended to `drivers/Makefile`, and `source "drivers/kernelsu/Kconfig"` is
inserted before the top-level `endmenu` in `drivers/Kconfig`.

KSU source compatibility patches are applied from
`KSU_manager_patch_file/<target>/<branch>/<version>/` (recursively). The
configured KSU branch selects the patch directory, so the SukiSU patch is not
applied to other targets and the `legacy` / `legacy-susfs-v2` KernelSU-Next
patches never cross-apply. Current patch sets:

- SukiSU `builtin-new`: `4.9/0001-selinux-huawei-policydb.patch` (Huawei
  policydb detection and SELinux branch selection).
- KernelSU-Next `legacy`: `4.9/0001-kernelsu-next-legacy-4.9-compat.patch`
  (Huawei policydb flag, `kvmalloc_array` and poll fallbacks).
- KernelSU-Next `legacy-susfs-v2`: `2.1.0/0001-kernelsu-next-4.9-gcc5-build-fixes.patch`
  (sidex15 GCC 5.5 build fixes).
- ReSukiSU `main`: `4.9/0001-resukisu-4.9-huawei-selinux.patch` (Huawei
  SELinux policydb and avtab fixes).

The old KernelSU-Next v1.0.8 patch set is kept under
`KSU_manager_patch_file/1.0.8/` for reference. The Linux 4.9 sched helper
headers required by KernelSU-Next are shipped in its manual overlay at
`KSU_not_kprobe_base_file/kernelsu-next/include/linux/sched/`.

Overlay order for KSU builds:

1. `KSU_not_kprobe_base_file/<target>/` (manual hook overlays; the generic
   top-level files in that directory are not used).
2. If SUSFS is enabled, `KSU_Susfs_base_file/<version>/<target>/`.

Because the SUSFS overlay is copied second, any file that appears in both
overlays must already contain the merged KSU + SUSFS hooks. A target's SUSFS
overlay that carries a stale copy of a manual-hook file would overwrite that
hook.

SUSFS overlay selection: use `susfs_version` from the matrix when present;
otherwise pick the highest version directory that contains a `<target>/`
subdirectory. If no target-specific directory exists, fall back to the highest
legacy flat directory (`KSU_Susfs_base_file/<version>/fs` or `include`) with a
warning. A SUSFS build fails early if no overlay can be found. SUSFS kernel
changes are flattened into the target-specific overlays under
`KSU_Susfs_base_file/<version>/<target>/`; the workflow does not apply a SUSFS
patch at build time.

### Defconfigs

| Target / features | V9 | P10 |
| --- | --- | --- |
| stock | `Pangu_V9_defconfig` | `Old_Pangu_P10_defconfig` |
| bakasu KSU-only | `Pangu_V9_KSU_BAKA_N_defconfig` | `Pangu_P10_KSU_BAKA_N_defconfig` |
| bakasu SUSFS | `Pangu_V9_KSU_BAKA_S_defconfig` | `Pangu_P10_KSU_BAKA_S_defconfig` |
| sukisu KSU-only | `Pangu_V9_KSU_SUKI_N_defconfig` | `Pangu_P10_KSU_SUKI_N_defconfig` |
| sukisu SUSFS | `Pangu_V9_KSU_SUKI_S_defconfig` | `Pangu_P10_KSU_SUKI_S_defconfig` |
| kernelsu-next KSU-only | `Pangu_V9_KSU_NEXT_N_defconfig` | `Pangu_P10_KSU_NEXT_N_defconfig` |
| kernelsu-next SUSFS | `Pangu_V9_KSU_NEXT_S_defconfig` | `Pangu_P10_KSU_NEXT_S_defconfig` |
| resukisu KSU-only | `Pangu_V9_RKSU_N_defconfig` | `Pangu_P10_RKSU_N_defconfig` |


BakaSU has dedicated defconfigs with BakaSU-specific localversions, for
example `CONFIG_LOCALVERSION="-P10-BAKA-S-Yunmo2007@Github"`. The BakaSU
SUSFS defconfigs select the SUSFS inline-hook choice and the v2.4.0 feature
set; the BakaSU KSU-only defconfigs select the manual-hook choice.

The KernelSU-Next/SUSFS defconfigs still carry obsolete SUSFS 1.5.x symbols.
The reference replacement options are recorded in
`KSU_manager_patch_file/kernelsu-next/legacy-susfs-v2/2.1.0/susfs-v2.1.0-v9.config-fragment`;
`build.sh` applies the equivalent `scripts/config` overrides for both V9 and P10.

## Toolchain, build, and packaging

- Toolchain: `Coconutat/ToolChains`, branch `linaro_gcc_5.5` (Linaro GCC
  5.5-2017.10, not 4.9). `prepare` warms an `actions/cache` entry; build jobs
  restore it and fall back to cloning if the cache misses. The clone script
  retries with a full clone/branch checkout if the shallow clone fails.
- Build job host tools: an apt step installs `build-essential`, `gcc-9`/`g++-9`,
  `python2`, `bc`, `bison`, `flex`, `libssl-dev`, `libelf-dev`, `liblz4-tool`,
  `device-tree-compiler`, and supporting utilities, and points `gcc`/`g++` at
  version 9.
- Build: `O=out ARCH=arm64 SUBARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-` with
  `-j$(nproc)`. The tree is made executable with `chmod -R u+x` because some
  repository scripts lost their exec bits. `python` is a python2 symlink when
  python2 exists, otherwise python3 with a warning.
- **Spectre config fix:** after `make <defconfig>`, the script runs
  `scripts/config --file out/.config --enable HARDEN_BRANCH_PREDICTOR --enable
  MITIGATE_SPECTRE_BRANCH_HISTORY`, runs `make olddefconfig`, and verifies both
  remain `=y`. Several KSU/P10 defconfigs turn `CONFIG_HARDEN_BRANCH_PREDICTOR`
  off, but kernel code references Spectre-BHB helpers compiled only under it.
- Packaging uses the repository `tools/mkbootimg` with the historical cmdline
  and offsets: `--base 0x0`, `--tags_offset 0x07A00000`,
  `--kernel_offset 0x00080000`, `--ramdisk_offset 0x07c00000`,
  `--header_version 1`, `--os_version 9`, `--os_patch_level 2020-09-05`.
  Enforcing and permissive differ only in `androidboot.selinux=...` in the
  cmdline (`buildvariant=user` is common).
- A matrix job uploads its `artifacts/<build_name>/` directory containing both
  boot images and a build-info file. The job display name and artifact name are
  `Pangu_<device>_<target>_<S|N>`; `S` means SUSFS is included, `N` means it is
  not, and stock builds use `stock_N`. Image names are
  `<build_name>_enforcing.img` and `<build_name>_permissive.img`; the build-info
  file is `<build_name>_build-info.txt`. Re-runs overwrite an artifact with the
  same name.

## Placeholder status

ReKernel and DroidSpace are reserved placeholders and never affect the matrix.

## Limitations and local checks

- The workflow was checked with PyYAML and actionlint 1.7.7 (including
  shellcheck 0.10.0 on the run snippets); shell scripts were checked with
  `bash -n` and shellcheck; the matrix generator was exercised for
  schedule/全量/原始/KSU cases. Local GCC 5.5 compile checks passed for V9
  BakaSU, SukiSU, KernelSU-Next and ReSukiSU KSU-only images, for the V9 SUSFS
  images (BakaSU/SukiSU v2.4.0 and KernelSU-Next/sidex15 v2.1.0), for the P10
  stock, P10 KernelSU-Next KSU-only and P10 BakaSU+SUSFS images. All four
  BakaSU defconfigs passed Kconfig/olddefconfig checks. The full GitHub Actions
  workflow, the remaining P10 KSU/SUSFS variants and runtime/boot behavior were
  not exercised end to end.
- KSU source branches are not pinned; every run uses the latest configured
  branch commit (with the documented tag fallback), so builds are not
  bit-for-bit reproducible across upstream moves.
- Scheduled runs are created from the default branch, but the workflow checks
  out and builds `9.0-337-ACK_Patch_Public`. If that branch lacks the KSU
  defconfigs/overlays, the `prepare` job fails defconfig validation rather than
  launching doomed builds.
- Manual branch serialization: the branch gate is job-level `if`; other
  branches are skipped, not failed.
- The workflow installs python2 and prefers it for 4.9-era scripts; if python2
  is unavailable locally, the build shims `python` to python3 with a warning.
- Both jobs pin `ubuntu-22.04`; the build job uses the installed host GCC 9
  rather than `ubuntu-latest`.
- `tools/mkbootimg` and host tools are not pinned beyond the repository.
- Artifacts use GitHub's default retention (90 days). A weekly `全量` run produces
  14 artifacts (16 with ReSukiSU); set `retention-days` if storage needs trimming.
  The same matrix is 14-16 full kernel builds per run, which matters for private
  repository Actions minutes.

Local matrix regression checks: `python3 .github/scripts/test_gen_matrix.py`
(requires the repository's defconfig files; not run by CI).
