# Extra docs - toolchain and build environment notes

Written in English on purpose: the project group works in English.

## 1. The aarch64 cross-linker can be dead: symlinks lost during extraction

### Affected

`ToolChains-linaro_gcc_8.3` - `gcc-linaro 8.3-2019.03` (`arm-rel-8.36`),
used from WSL at `/mnt/d/clone/ToolChains-linaro_gcc_8.3`.

The toolchain itself is genuine. It was unpacked with a Windows-side tool
(7-Zip / WinRAR / Explorer), and that is what broke it: such tools write
symlinks out as empty files.

### What goes wrong

57 files are 0 bytes, and they are exactly the ones that were symlinks in the
tarball:

- `bin/aarch64-linux-gnu-{ar,as,g++,gcc-8.3.0,ld,ld.bfd,ld.gold,nm,objcopy,objdump,ranlib,readelf,strip}`
- `aarch64-linux-gnu/bin/ld`
- sysroot header directories (`asm`, `asm-generic`, `drm`, `linux`, ...) and
  `libc/usr/libexec/getconf/*`

`fsutil reparsepoint query` reports "not a reparse point": they are plain empty
files, not links.

gcc links through the path it was configured with
(`aarch64-linux-gnu-gcc -print-prog-name=ld` -> `.../aarch64-linux-gnu/bin/ld`),
which is one of those empty files:

1. `execve()` on an empty file returns `ENOEXEC`
2. glibc `execvp()` then falls back to running it with `/bin/sh` (POSIX behaviour)
3. an empty script exits **0** and does nothing

So the link "succeeds": no error message, no output file.

### Symptom in this tree

```
aarch64-linux-gnu-nm: 'arch/arm64/kernel/vdso/vdso.so.dbg': No such file
../arch/arm64/include/asm/vdso.h:34:11: error:
  'vdso_offset_sigtramp' undeclared (first use in this function)
```

The vDSO is the only link in a kernel build that goes through the gcc driver
(`built-in.o` uses `ld -r`, `vmlinux` uses `$(LD)`), so it is the only victim.
`cmd_vdsold` in `arch/arm64/kernel/vdso/Makefile` now calls `$(LD)` directly,
which sidesteps the broken driver path.

### How to check a toolchain

```sh
find "$TOOLCHAIN" -type f -size 0                 # any hit == symlinks destroyed
type -a aarch64-linux-gnu-ld                      # resolves outside the toolchain == suspicious
aarch64-linux-gnu-ld --version                    # "for Ubuntu" == you are using the distro one
$(aarch64-linux-gnu-gcc -print-prog-name=ld) --version   # no output == linker is dead
```

### Fix

Re-extract with GNU tar **inside WSL**, onto ext4 (not `/mnt/d`):

```sh
tar -xf gcc-linaro-8.3-2019.03-x86_64_aarch64-linux-gnu.tar.xz -C /home/$USER/tools
export PATH=/home/$USER/tools/gcc-linaro-8.3-2019.03-x86_64_aarch64-linux-gnu/bin:$PATH
```

Never unpack a Linux tarball with a Windows tool.

### Current state

This tree is compiled by Linaro gcc 8.3 but linked by the distro linker,
`GNU ld (GNU Binutils for Ubuntu) 2.38`. It builds and boots, but that is not
the intended pairing - re-extract the toolchain before trusting a release build.

## 2. Other build-environment pitfalls seen in this tree

- **Out-of-tree builds (`O=out`) and generated linker scripts.**
  `arch/arm64/kernel/vdso/vdso.lds` is generated into the object tree only, so
  any rule depending on `$(src)/vdso.lds` breaks an `O=` build. Depend on
  `$(obj)/vdso.lds`.

- **Never add `FORCE` to a kbuild rule whose command uses `$^`.** The literal
  word `FORCE` is passed on the command line and you get
  `gcc: error: FORCE: No such file or directory`.

- **An interrupted build can leave a truncated object.** Suspending (`Ctrl-Z`) or
  killing `make` may leave a half-written `.o` behind. It is not deleted, so every
  later build trips over it:

  ```
  security/keys/request_key.o: file not recognized: file format not recognized
  ```

  Find them:

  ```sh
  find out -name '*.o' -size +64c ! -name built-in.o -exec sh -c \
    'head -c4 "$1" | grep -q ELF || echo "BAD $1"' _ {} \;
  ```

  Delete the bad object together with `.<name>.o.cmd` (and any `.tmp_<name>.o`
  leftover) and let make rebuild it. Do not "fix" it by re-running make first -
  make considers the file up to date.

- **Do not modify `out/` from Windows while building in WSL.** Both sides see the
  same NTFS directory, but WSL caches directory state over 9P. Deleting build
  artefacts from the Windows side leaves that cache stale, and the next `make`
  fails with

  ```
  Assembler messages:
  Fatal error: can't create security/keys/.tmp_request_key.o: No such file or directory
  ```

  even though the directory plainly exists. Clean up from inside WSL
  (`rm -rf out/<dir>`, kbuild recreates the directory) and, once it has already
  happened, resync the mount with `wsl --shutdown` from PowerShell before
  rebuilding.

- **A 0-byte generated header means an earlier step failed silently.** kbuild
  pipelines such as `nm | gen_vdso_offsets.sh | sort > vdso-offsets.h` report
  the exit status of the last stage, so a failure at the front is swallowed.
  Check the size of generated headers before trusting `make`.

- **`git maintenance` can wipe the object database.** Background maintenance
  (`maintenance.auto`, enabled by default since git 2.31) repacks and prunes; if
  it is killed mid-run on a drvfs mount the pack files disappear. This tree sets
  `maintenance.auto=false` locally. If it ever happens again, do **not** empty
  the Windows Recycle Bin - it is the only way back.

- **Case-colliding paths.** The tree contains 12 pairs of paths that differ only
  in case (for example `net/netfilter/xt_DSCP.c` vs `xt_dscp.c`). On a
  case-insensitive filesystem (Windows, `/mnt/d`) they overwrite each other and
  `git status` never goes clean. Build on a case-sensitive filesystem.
