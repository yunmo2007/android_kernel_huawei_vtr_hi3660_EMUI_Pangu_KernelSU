# SukiSU builtin-new + Linux 4.9 compatibility

KernelSU source: `SukiSU-Nova/SukiSU-Nova`, branch `builtin-new`.

`0001-selinux-huawei-policydb.patch` makes the KSU SELinux helper use the
Huawei EMUI 9 policydb layout:

- detect a policydb without `type_attr_map_array` and define
  `CONFIG_IS_HW_HISI`;
- exclude Huawei from the modern `type_attr_map_array` branches so the
  existing Huawei `type_attr_map`/`type_val_to_struct` path is selected.
