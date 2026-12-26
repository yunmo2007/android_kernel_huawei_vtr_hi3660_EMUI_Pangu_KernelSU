# ReSukiSU main + Linux 4.9 compatibility

KernelSU source: `rksuorg/KernelSU`, branch `main`.

`0001-resukisu-4.9-huawei-selinux.patch` resolves the Huawei
EMUI 9 SELinux policydb incompatibilities:

- detect a policydb without `type_attr_map_array` and define
  `CONFIG_IS_HW_HISI`, selecting the direct `type_attr_map` branch;
- include `<linux/flex_array.h>` before the use of `flex_array_*` helpers;
- use the direct `htable` traversal in `remove_avtab_node()` on Huawei
  kernels instead of treating `htable` as a flex array.

ReSukiSU itself remains KSU-only in the CI (no SUSFS/KPM variant).
