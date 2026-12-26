# KernelSU-Next + SUSFS v2.1.0 integration files (Linux 4.9)

KernelSU source used for the verified build:

- repo: `sidex15/KernelSU-Next`
- branch: `legacy-susfs-v2`
- tag/commit: `v3.4.0-legacy-susfs-v2` = `d999a2aff11575c6e2f520129ecffb7c6058fb02`

Kernel overlay: `KSU_Susfs_base_file/2.1.0/kernelsu-next/` (SUSFS v2.1.0
NON-GKI + the sidex15 manual hook entry points, based on kernel HEAD
`56ec90d33c27`).

## KSU-side patch

`0001-kernelsu-next-4.9-gcc5-build-fixes.patch` applies to the clean KSU
source at the tag above. It fixes three build blockers on 4.9 with GCC 5.5:

1. `kernel/policy/allowlist.c`: the `KSU_DEBUG`-only profile initializer used
   the stale field `current_uid`; the field is `curr_uid` since v3.4.0.
2. `uapi/selinux.h` and `uapi/supercall.h`: convert `static const __u32/__u8`
   declarations to `#define`. GCC 5.5 in gnu89 mode rejects `static const`
   variables in `case` labels and static initializers; these headers are used
   that way by `selinux/rules.c` and `supercall/dispatch.c`.
3. `kernel/feature/selinux_hide.c`: include `<linux/kthread.h>` for
   `kthread_run()`.

The repository CI discovers patches under
`KSU_manager_patch_file/<target>/<branch>/` recursively, so this path
(`KSU_manager_patch_file/kernelsu-next/legacy-susfs-v2/2.1.0/`) is picked up by
`apply_ksu_source_patches` for the `kernelsu-next` target.

## Kconfig

Start from `arch/arm64/configs/Pangu_V9_KSU_NEXT_S_defconfig`, apply
`susfs-v2.1.0-v9.config-fragment`, then run `olddefconfig`. Do not edit the
tracked defconfig for the initial bring-up. `CONFIG_KSU_SUSFS_TRY_UMOUNT=y`
requires the v2.1.0 kernel core used here (it provides
`susfs_add_try_umount()` / `susfs_try_umount()`); v2.2.0+ community 4.9
patches drop those functions and are not a drop-in for this KSU fork.
