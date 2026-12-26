#
# Building a vDSO image for AArch64.
#
# Author: Will Deacon <will.deacon@arm.com>
# Heavily based on the vDSO Makefiles for other archs.
#

obj-vdso := gettimeofday.o note.o sigreturn.o

# Build rules
targets := $(obj-vdso) vdso.so vdso.so.dbg
obj-vdso := $(addprefix $(obj)/, $(obj-vdso))

ccflags-y := -shared -fno-common -fno-builtin
ccflags-y += -nostdlib -Wl,-soname=linux-vdso.so.1 \
		$(call cc-ldoption, -Wl$(comma)--hash-style=sysv)
ccflags-y += $(DISABLE_LTO)

# Disable gcov profiling for VDSO code
GCOV_PROFILE := n

# Workaround for bare-metal (ELF) toolchains that neglect to pass -shared
# down to collect2, resulting in silent corruption of the vDSO image.
ccflags-y += -Wl,-shared

obj-y += vdso.o
extra-y += vdso.lds
CPPFLAGS_vdso.lds += -P -C -U$(ARCH)

# Force dependency (incbin is bad)
$(obj)/vdso.o : $(obj)/vdso.so

# Link rule for the .so file, .lds has to be first
#
# vdso.lds is a generated file (see extra-y above), so kbuild only ever
# produces it in the object tree. Depending on $(src)/vdso.lds breaks
# out-of-tree builds (O=): the linker cannot open the script, vdso.so.dbg
# is never produced and include/generated/vdso-offsets.h ends up empty.
# Use the object-tree copy; for in-tree builds obj == src so nothing
# changes there.
# No FORCE here: the .lds rule and the .S rules already carry their own,
# and adding one would leak the literal word FORCE into $^, which
# cmd_vdsold passes straight to the linker.
$(obj)/vdso.so.dbg: $(obj)/vdso.lds $(obj-vdso)
	$(call if_changed,vdsold)

# Strip rule for the .so file
$(obj)/%.so: OBJCOPYFLAGS := -S
$(obj)/%.so: $(obj)/%.so.dbg FORCE
	$(call if_changed,objcopy)

# Generate VDSO offsets using helper script
gen-vdsosym := $(srctree)/$(src)/gen_vdso_offsets.sh
quiet_cmd_vdsosym = VDSOSYM $@
define cmd_vdsosym
	$(NM) $< | $(gen-vdsosym) | LC_ALL=C sort > $@
endef

include/generated/vdso-offsets.h: $(obj)/vdso.so.dbg FORCE
	$(call if_changed,vdsosym)

# Assembly rules for the .S files
$(obj-vdso): %.o: %.S FORCE
	$(call if_changed_dep,vdsoas)

# Actual build commands
quiet_cmd_vdsold = VDSOL   $@
# Link with $(LD) directly instead of going through the gcc driver.
# With this toolchain the driver's link step (collect2) exits 0 but never
# produces the output file - not only for the vDSO: even a trivial
# "aarch64-linux-gnu-gcc t.c -o out" creates nothing, on both the drvfs
# mount and native ext4. $(LD) itself is fine (it links every built-in.o).
# Linking directly keeps the build working and makes any real linker error
# visible instead of silent. Flags below are the linker-level equivalent of
# ccflags-y plus -Wl,-n -Wl,-Bsymbolic.
      cmd_vdsold = $(LD) -shared -soname=linux-vdso.so.1 --hash-style=sysv \
		   -n -Bsymbolic -T $^ -o $@
quiet_cmd_vdsoas = VDSOA   $@
      cmd_vdsoas = $(CC) $(a_flags) -c -o $@ $<

# Install commands for the unstripped file
quiet_cmd_vdso_install = INSTALL $@
      cmd_vdso_install = cp $(obj)/$@.dbg $(MODLIB)/vdso/$@

vdso.so: $(obj)/vdso.so.dbg
	@mkdir -p $(MODLIB)/vdso
	$(call cmd,vdso_install)

vdso_install: vdso.so
