# KernelSU-Next + SUSFS source candidates (Linux 4.9)

Research date: 2026-12-26.

Active CI source remains `sidex15/KernelSU-Next`, branch
`legacy-susfs-v2` (tag `v3.4.0-legacy-susfs-v2`, commit
`d999a2aff11575c6e2f520129ecffb7c6058fb02`) with SUSFS v2.1.0. It is the only
source currently wired for the exact V9/P10 4.9 builds.

No additional **hi3660-specific** tree combining KernelSU-Next and SUSFS was
found. The following repositories are useful candidates, but none is a
drop-in replacement without extracting/adapting sources and hooks:

| Candidate | Kernel | KSU-Next | SUSFS | Shape | Verdict |
| --- | --- | --- | --- | --- | --- |
| [Redminote11tech/exynos9810-kernel](https://github.com/Redminote11tech/exynos9810-kernel), `master` | 4.9.337 | upstream legacy submodule pinned at `465490a26667ba4cf00b3be975a7e28e53978829` | v2.2.0 | full kernel + KSU submodule + KSU-side SUSFS patch | usable with adaptation; best new 4.9 reference |
| [Andrey0800770/samsung_sdm845-kernel](https://github.com/Andrey0800770/samsung_sdm845-kernel), `ksu+susfs` @ `e9cd55012b34955d14880e3cacaa5def86b3b097` | 4.9.337 | embedded v3.2.0 | v2.1.0 | full kernel + embedded KSU source | usable with adaptation; older KSU |
| [SaeedX302/sweet-ksun340-kernel](https://github.com/SaeedX302/sweet-ksun340-kernel), `ksun-v3.4.0-legacy` @ `8ac273dbebd2` | 4.14.357 | v3.4.0-legacy | v2.1.0 | full kernel + embedded KSU source | KSU-side reference only for 4.9; 4.14 kernel |
| [wshamroukh/KernelSU-Next-SUSFS-kernelv4.19](https://github.com/wshamroukh/KernelSU-Next-SUSFS-kernelv4.19), `ksun-v3.4.0-legacy-susfs-v2.3.0` @ `e821d0f6f4ca5fb35b18066764e538a5f336e2d8` | 4.19 target | v3.4.0-legacy | v2.3.0 KSU-side | KSU source only, no kernel tree/patch | reference only; no 4.9 validation |

Related hi3660 references:

- `xixiaobei-bei/KernelSU_on_Huawei`, branch `MHA_EMUI9.0_KernelSU-Next`, commit
  `91a1f94fc4c5075494fc4242ff1001c55ea94930`: full 4.9.111 hi3660 tree with
  KernelSU-Next manual hooks but no SUSFS. Useful for Hi3660 device hook anchors.
- `SuspectWorkers/android_kernel_huawei_hi3660`, branch `android@13`, commit
  `4d31facba9c4c81c7af237a6e17d4c3438fa7b4f`: full hi3660 4.9.337 tree with
  BakaSU and SUSFS v2.4.0. Not KernelSU-Next, but the closest same-SoC reference
  for newer SUSFS kernel integration.
- Baseline kernel source for the current SUSFS v2.1.0 core:
  `AdB-222/android_kernel_realme_RMX1851-susfs`, commit
  `2ed312339fddcc94146cd728c6323bd7d22af95b`.
