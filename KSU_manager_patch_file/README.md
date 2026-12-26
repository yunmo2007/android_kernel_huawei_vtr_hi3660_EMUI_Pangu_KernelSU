# KSU manager / source compatibility patches

The KSU source trees themselves are cloned by CI from the repositories in
`.github/ksu-sources.json`; this directory contains the compatibility patches
that the build script applies to those source trees.

Layout:

- `1.0.8/` — the old KernelSU-Next v1.0.8 patch set, kept for reference. It is
  not applied by the current CI.
- `<target>/<ksu-branch>/<kernel-version>/` — patches applied only when a
  build uses that target and configured KSU branch. The build script applies
  every `*.patch` below the matching branch directory in lexical order.

Current new patch sets:

- `sukisu/builtin-new/4.9/`: Huawei SELinux policydb compatibility.
- `kernelsu-next/legacy/4.9/`: 4.9 build compatibility for upstream
  KernelSU-Next legacy.
- `kernelsu-next/legacy-susfs-v2/2.1.0/`: sidex15 KernelSU-Next legacy-susfs-v2
  GCC 5.5 build fixes, plus the reference SUSFS v2.1.0 config fragment.
- `resukisu/main/4.9/`: ReSukiSU Huawei SELinux policydb and avtab fixes.

Patches are versioned by target branch and kernel version because the same
target can select a different upstream source branch (for example the
KernelSU-Next `legacy` and `legacy-susfs-v2` branches).

Alternative KernelSU-Next + SUSFS source candidates are recorded in
`kernelsu-next/CANDIDATES.md`; they are not selected by CI yet.
