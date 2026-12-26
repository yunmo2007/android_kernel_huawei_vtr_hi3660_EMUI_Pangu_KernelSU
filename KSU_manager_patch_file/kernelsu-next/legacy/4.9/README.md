# KernelSU-Next legacy 4.9 compatibility

KernelSU source: `KernelSU-Next/KernelSU-Next`, branch `legacy` (latest
commit, with the CI's nearest-tag fallback).

The Linux 4.9 sched header shims used by KSU source live in
`KSU_not_kprobe_base_file/kernelsu-next/include/linux/sched/`.

`0001-kernelsu-next-legacy-4.9-compat.patch` provides the 4.9 compiler and
SELinux compatibility needed by the upstream legacy source:

- define `CONFIG_IS_HW_HISI` when the Huawei policydb lacks
  `type_attr_map_array`;
- provide `kvmalloc_array()` for kernels before 4.12;
- provide `__poll_t`/`EPOLL*` fallbacks for kernels before 4.16 and include
  them from `policy/uid_policy.c`.
- use the direct Huawei `htable` traversal in `remove_avtab_node()`
  instead of treating it as a flex array.

KSU-side compatibility patches for this branch live in this directory and
are applied only when the configured branch is `legacy`. They are kept
separate from the `legacy-susfs-v2` branch patches used by the sidex15
KernelSU-Next + SUSFS variant.
