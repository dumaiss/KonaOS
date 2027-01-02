# KonaOS build for the Zephyr-80.
# nucleus: build/. Drivers, programs, recovery store and SDK:
# build/sys/. KOS_JOBS=1 selects deterministic serialized builds.

SDCC      ?= sdcc
SDASZ80   ?= sdasz80
SDLDZ80   ?= sdldz80
PYTHON    ?= python3
DOXYGEN   ?= doxygen

.PHONY: source-doc source-doc-clean
source-doc:
	$(PYTHON) tools/source_doc.py --doxygen "$(DOXYGEN)"

source-doc-clean:
	$(PYTHON) tools/source_doc.py --clean

# Documentation-only requests must not remake included system manifests or
# require the cross compiler. Mixed requests retain the ordinary build graph.
ifneq ($(strip $(MAKECMDGOALS)),)
ifeq ($(strip $(filter-out source-doc source-doc-clean,$(MAKECMDGOALS))),)
SOURCE_DOC_ONLY := 1
endif
endif
ifneq ($(SOURCE_DOC_ONLY),1)

# Parallel by default.  The dependency graph is complete (the
# exe-fixtures stamp declares its loader-fixture prerequisite), so a
# parallel build is race-free; `make KOS_JOBS=1` reproduces the serial
# build byte for byte.  MAKEFLAGS is exported to recursive image targets.
KOS_JOBS  ?= $(shell nproc 2>/dev/null || echo 1)
MAKEFLAGS += -j$(KOS_JOBS)

BUILD := build/sys
.DEFAULT_GOAL := all

# --- system selection -------------------------------------
# One systems/<name>.json describes the image this makefile builds: its
# drivers in load order, the program the launcher starts, the store's files
# and the image's C flags.  tools/systemgen.py turns that description into
# the generated inputs under $(BUILD) - system.mk, the ROMFS store manifest,
# the boot manifest drivers.man. The generator validates system and driver
# schemas, selected providers, symbolic dependencies and the boot setting.
#
# `include` builds the generated file first and restarts make, so every rule
# below sees KOS_DRIVERS, KOS_BOOT_PROGRAM and the object lists it carries.
# Every image is a system file, so `make SYSTEM=fs` builds the filesystem
# image in place and the image targets at the bottom are one line each.
SYSTEM       ?= production
# The instrumented driver link uses production placement. Its exerciser
# needs validation's shell and outcome programs, with the same driver set.
SYSTEM_JSON  := systems/$(SYSTEM).json
ifeq ($(SYSTEM):$(KOS_PHASE_FLAGS),production:-DKOS_IOC_PHASES=1)
SYSTEM_JSON  := systems/validation.json
endif
SYSTEM_MK    := $(BUILD)/system.mk
SYSTEM_STAMP := $(BUILD)/system.stamp

# Every driver manifest is an input: the resolved copies, the boot manifest
# and the store manifest all derive from them.
DRIVER_MANIFESTS := $(wildcard drivers/*/*.json) \
	$(wildcard tests/*/manifests/*.json) \
	$(wildcard tests/target/*/manifests/*.json)

$(SYSTEM_STAMP): $(SYSTEM_JSON) tools/systemgen.py $(DRIVER_MANIFESTS) \
		| $(BUILD)
	$(PYTHON) tools/systemgen.py $(SYSTEM_JSON) $(BUILD) $(SYSTEM_GEN_FLAGS)
	touch $@

# The generated file the build includes: the empty recipe makes make restart
# after the generator ran, which is what brings KOS_DRIVERS into this make.
$(SYSTEM_MK): $(SYSTEM_STAMP) ;

include $(SYSTEM_MK)

# Audience-specific platform roots.
include platform/zephyr80/config.mk
KOS_ASFLAGS := $(KOS_PLATFORM_ASFLAGS) -Ikernel/memory
ASFLAGS := $(KOS_ASFLAGS) -Itests/target/include
KOS_PHASE_FLAGS ?=

# The standalone SDK release version (`make sdk`).
include config/sdk.mk

VIEW_LAYOUT_INPUT := kernel/memory/view_layout.json tools/gen_view_layout.py
VIEW_LAYOUT_FILES := kernel/memory/view_layout.h kernel/memory/view_layout.inc

$(VIEW_LAYOUT_FILES) &: $(VIEW_LAYOUT_INPUT)
	$(PYTHON) tools/gen_view_layout.py

# Shared object compiler for the kernel placement profiles.
SYSTEM_DIR ?= build
RESIDENCY_OBJDIR ?= build/residency-native
NUCLEUS_BOOT_OBJDIR ?= build/residency-nucleus-boot
KERNEL_RESIDENCY := config/residency.json
KERNEL_TOOLS := tools/kernelplace.py tools/exeplace.py tools/ihx.py tools/mapcheck.py tools/systemgen.py tools/modpack.py tools/pack_image.py
KERNEL_PLATFORM := $(wildcard platform/zephyr80/*/*.inc platform/zephyr80/*/*.h)
KERNEL_HEADERS := $(shell find abi boot kernel formats drivers/include -name '*.h')
KERNEL_INCLUDES := $(shell find abi boot kernel platform/zephyr80 tests/target/include -name '*.inc')
KERNEL_NATIVE_CFLAGS := -mz80 -c --nostdinc --Werror --opt-code-size \
	--max-allocs-per-node 50000 -I . $(KOS_PLATFORM_CFLAGS)
KERNEL_BOOT_CFLAGS := $(KERNEL_NATIVE_CFLAGS)
KERNEL_PRODUCTION_CFLAGS = -mz80 -c --nostdinc --Werror $(KOS_SDCC_OPT) \
	-I . $(KOS_PLATFORM_CFLAGS) -I $(SYSTEM_DIR) $(KOS_SYSTEM_CFLAGS) $(KOS_PHASE_FLAGS)
KERNEL_DRIVER_CFLAGS = -mz80 -c --nostdinc --Werror $(KOS_SDCC_OPT) \
	-I abi -I drivers/include -I platform/zephyr80/public -I $(BUILD) $(KOS_PHASE_FLAGS)
KERNEL_TEST_DRIVER_CFLAGS = -I tests/target/include -I platform/zephyr80/private

define KERNEL_PROFILE
$(1)/placement.mk $(1)/placement.json &: $(KERNEL_RESIDENCY) $(KERNEL_TOOLS) $(KERNEL_PLATFORM) $(VIEW_LAYOUT_FILES) kernel/memory/view_core.inc $(4)
	@mkdir -p $(1)
	$(PYTHON) tools/kernelplace.py plan $(KERNEL_RESIDENCY) --profile $(2) $(5) --output $(1)/placement.json
	$(PYTHON) tools/kernelplace.py make $(KERNEL_RESIDENCY) --profile $(2) $(5) --prefix $(3) --output $(1)/placement.mk
endef
KERNEL_SYSTEM := --system $(SYSTEM) $(if $(filter -DKOS_IOC_PHASES=1,$(KOS_PHASE_FLAGS)),--ioc-phase)
$(eval $(call KERNEL_PROFILE,$(SYSTEM_DIR),production,KERNEL_PRODUCTION,$(SYSTEM_JSON) systems/$(SYSTEM).json $(DRIVER_MANIFESTS),$(KERNEL_SYSTEM)))
$(eval $(call KERNEL_PROFILE,$(RESIDENCY_OBJDIR),native,KERNEL_NATIVE))
$(eval $(call KERNEL_PROFILE,$(NUCLEUS_BOOT_OBJDIR),nucleus_boot,KERNEL_BOOT))
include $(SYSTEM_DIR)/placement.mk $(RESIDENCY_OBJDIR)/placement.mk $(NUCLEUS_BOOT_OBJDIR)/placement.mk

define KERNEL_BOOTSTRAP
$(1)/bootstrap.inc: $(1)/placement.json
	$(PYTHON) tools/kernelplace.py bootstrap $(KERNEL_RESIDENCY) --profile $(2) $(3) --output $$@
endef
$(eval $(call KERNEL_BOOTSTRAP,$(SYSTEM_DIR),production,$(KERNEL_SYSTEM)))
$(eval $(call KERNEL_BOOTSTRAP,$(NUCLEUS_BOOT_OBJDIR),nucleus_boot))
$(SYSTEM_DIR)/boot-copies.inc: $(SYSTEM_DIR)/placement.json
	$(PYTHON) tools/kernelplace.py boot-copies $(KERNEL_RESIDENCY) --profile production $(KERNEL_SYSTEM) --output $@
$(SYSTEM_DIR)/boot-seed.inc: $(SYSTEM_DIR)/placement.json
	$(PYTHON) tools/kernelplace.py boot-seed $(KERNEL_RESIDENCY) --profile production $(KERNEL_SYSTEM) --output $@
$(SYSTEM_DIR)/bindings.inc: $(SYSTEM_DIR)/placement.json
	$(PYTHON) tools/kernelplace.py bindings $(KERNEL_RESIDENCY) --profile production $(KERNEL_SYSTEM) --output $@
$(SYSTEM_DIR)/driver_bindings.h: $(SYSTEM_DIR)/placement.json
	$(PYTHON) tools/kernelplace.py bindings-c $(KERNEL_RESIDENCY) --profile production $(KERNEL_SYSTEM) --output $@

kernel_rels = $(addprefix $(1)/,$(addsuffix .rel,$($(2)_OBJECTS)))

define KERNEL_ASM_OBJECT
$(1)/$(2).rel $(1)/$(2).lst &: $(3) $(KERNEL_INCLUDES) $(VIEW_LAYOUT_FILES) $(1)/placement.json Makefile platform/zephyr80/config.mk $(if $(filter boot_inputs,$(2)),$(1)/bootstrap.inc)
	$(SDASZ80) -plosgff $(KOS_ASFLAGS) -I$(1) -o $(1)/$(2).rel $$<
endef

define KERNEL_C_OBJECT
$(1)/$(2).rel $(1)/$(2).lst &: $(3) $(wildcard $(dir $(3))*.h) $(KERNEL_HEADERS) $(KERNEL_PLATFORM) $(1)/placement.json Makefile platform/zephyr80/config.mk $(6)
	$(SDCC) $(4) $(5) $$< -o $(1)/$(2).rel
endef

define KERNEL_OBJECT
$(if $(filter %.c,$($(3)_SRC_$(2))),\
	$(eval $(call KERNEL_C_OBJECT,$(1),$(2),$($(3)_SRC_$(2)),$(if $(filter $(2),$($(3)_DRIVER_OBJECTS)),$(KERNEL_DRIVER_CFLAGS),$($(3)_CFLAGS)),$($(3)_FLAGS_$(2)),$(4))),\
	$(eval $(call KERNEL_ASM_OBJECT,$(1),$(2),$($(3)_SRC_$(2)))))
endef
$(foreach name,$(KERNEL_NATIVE_OBJECTS),$(call KERNEL_OBJECT,$(RESIDENCY_OBJDIR),$(name),KERNEL_NATIVE,$(VIEW_LAYOUT_FILES)))
$(foreach name,$(KERNEL_BOOT_OBJECTS),$(call KERNEL_OBJECT,$(NUCLEUS_BOOT_OBJDIR),$(name),KERNEL_BOOT,$(VIEW_LAYOUT_FILES)))
$(foreach name,$(KERNEL_PRODUCTION_DRIVER_OBJECTS),$(if $(filter tests/target/%,$(KERNEL_PRODUCTION_SRC_$(name))),$(eval KERNEL_PRODUCTION_FLAGS_$(name) += $(KERNEL_TEST_DRIVER_CFLAGS))))
$(foreach name,$(KERNEL_PRODUCTION_OBJECTS),$(call KERNEL_OBJECT,$(SYSTEM_DIR),$(name),KERNEL_PRODUCTION,$(if $(filter $(name),$(KERNEL_PRODUCTION_DRIVER_OBJECTS)),,$(SYSTEM_DIR)/boot_program.h)))
$(SYSTEM_DIR)/start.rel $(SYSTEM_DIR)/start.lst: $(SYSTEM_DIR)/boot-copies.inc $(SYSTEM_DIR)/boot-seed.inc
$(SYSTEM_DIR)/service_gate.rel $(SYSTEM_DIR)/service_gate.lst: $(SYSTEM_DIR)/bindings.inc
$(SYSTEM_DIR)/ipc_asm.rel $(SYSTEM_DIR)/ipc_asm.lst: $(SYSTEM_DIR)/bindings.inc
$(SYSTEM_DIR)/ipc.rel $(SYSTEM_DIR)/ipc.lst $(SYSTEM_DIR)/ipc_install.rel $(SYSTEM_DIR)/ipc_install.lst: $(SYSTEM_DIR)/driver_bindings.h
$(SYSTEM_DIR)/romfs_endpoint.rel $(SYSTEM_DIR)/romfs_endpoint.lst: $(SYSTEM_DIR)/driver_bindings.h
$(SYSTEM_DIR)/ipc_call.rel $(SYSTEM_DIR)/ipc_call.lst: $(SYSTEM_DIR)/kos_abi.inc
$(SYSTEM_DIR)/drv_ioc_io.rel $(SYSTEM_DIR)/drv_ioc_io.lst: $(SYSTEM_DIR)/ioc_phase_build.inc

$(SYSTEM_DIR)/ioc_phase_build.inc:
	@mkdir -p $(dir $@)
	@printf 'ioc_phase_build = %s\n' $(if $(KOS_PHASE_FLAGS),1,0) > $@

.PHONY: residency-native-objects residency-native-placement residency-nucleus-boot \
	residency-production-objects view-layout-check
residency-native-objects: view-layout-check $(call kernel_rels,$(RESIDENCY_OBJDIR),KERNEL_NATIVE)
residency-native-placement: $(RESIDENCY_OBJDIR)/fixture.checked.json
residency-nucleus-boot: $(NUCLEUS_BOOT_OBJDIR)/fixture.checked.json
residency-production-objects: view-layout-check $(call kernel_rels,$(SYSTEM_DIR),KERNEL_PRODUCTION)
view-layout-check: $(VIEW_LAYOUT_FILES)
	$(PYTHON) tools/gen_view_layout.py --check

define KERNEL_LINK
$(1)/$(2).ihx $(1)/$(2).map &: $(call kernel_rels,$(1),$(3)) $(1)/placement.json $(KERNEL_TOOLS)
	$(PYTHON) tools/kernelplace.py link $(1)/placement.json --config $(KERNEL_RESIDENCY) --linker $(SDLDZ80) \
		$(5) --output $(1)/$(2).ihx --objects $(call kernel_rels,$(1),$(3))

$(1)/$(2).checked.json: $(1)/$(2).ihx $(1)/$(2).map $(1)/placement.json \
		$(call kernel_rels,$(1),$(3)) $(patsubst %.rel,%.lst,$(call kernel_rels,$(1),$(3))) $(KERNEL_TOOLS)
	$(PYTHON) tools/kernelplace.py check $(1)/placement.json --config $(KERNEL_RESIDENCY) --map $(1)/$(2).map --hex $(1)/$(2).ihx \
		$(4) $(5) --output $$@ --objects $(call kernel_rels,$(1),$(3))
endef
$(eval $(call KERNEL_LINK,$(RESIDENCY_OBJDIR),fixture,KERNEL_NATIVE))
$(eval $(call KERNEL_LINK,$(NUCLEUS_BOOT_OBJDIR),fixture,KERNEL_BOOT))
$(eval $(call KERNEL_LINK,$(SYSTEM_DIR),konaos,KERNEL_PRODUCTION,$(if $(filter production serial,$(SYSTEM)),$(if $(KOS_PHASE_FLAGS),,--production-image)),$(KERNEL_SYSTEM)))

# The image-name suffix of each system: the image targets keep their names
# and build into their own directory, build-<image>/konaos<PK_SUFFIX>.bin.
SYSTEM_SUFFIX.serial := -serial
SYSTEM_SUFFIX.console-serial := -console-serial-selftest
SYSTEM_SUFFIX.console-serial-missing := -console-serial-fail-selftest
SYSTEM_SUFFIX.console-init-fail := -driver-init-fail-selftest
SYSTEM_SUFFIX.fs := -fs-selftest
SYSTEM_SUFFIX.ns := -ns-selftest
SYSTEM_SUFFIX.drv := -drv-selftest
SYSTEM_SUFFIX.xmem := -xmem-selftest
SYSTEM_SUFFIX.helloworld := -helloworld
SYSTEM_SUFFIX.boot-missing := -boot-missing-selftest
SYSTEM_SUFFIX.boot-corrupt := -boot-corrupt-selftest
# The image-name suffix, after the table above: an immediate assignment
# cannot see the rows that follow it.
PK_SUFFIX := $(SYSTEM_SUFFIX.$(SYSTEM))

# The required-SERIAL failure store: the serial
# variant's set and boot manifest, with the SIO image left out of the
# store.  The name stays in drivers.man, so the loader's lookup fails and
# the boot must stop explicitly on the early console (5.3) instead of
# falling back.
SYSTEM_OMIT.console-serial-missing := --omit-image sio
# The missing-boot-program store: the boot setting names shell.exe and the
# packed store does not carry it, so the launcher's failure path falls back
# to the monitor.
SYSTEM_OMIT.boot-missing := --omit-store shell.exe
# The generator's own flags, after the table above.
SYSTEM_GEN_FLAGS := $(SYSTEM_OMIT.$(SYSTEM))

.PHONY: all test check check-fast clean sim-core mod-test romfs-test exe-test \
 monitor-test ioc-test hid-test v9958-test sdk acceptance-images \
 console-serial-selftest fs-selftest ns-selftest drv-selftest xmem-selftest \
 helloworld-image phase-image boot-fallback-selftest image boot_test transitions_test process_test \
 ipc-channel-image ipc-channel-selftest

all: image

$(BUILD):
	mkdir -p $@

# --- Recovery files and linked driver binding records ---------------------
# Each BUILD has its own recovery inputs, selected by its system declaration.
# The checked kernel link produces the actual driver entry/export bindings.

MODULES   := $(BUILD)/modules
# Historical acceptance assets use these common driver-facing include paths.
MOD_CFLAGS := -mz80 -c --nostdinc --Werror $(KOS_SDCC_OPT) \
              -I abi -I drivers/include -I platform/zephyr80/public \
              -I $(BUILD) -I drivers/sio

$(MODULES):
	mkdir -p $@

# Driver metadata comes from the checked kernel link. Recovery also carries
# the human-selected load order, produced by the same system declaration.
DRV_SET_MODS := $(addprefix $(MODULES)/,$(addsuffix .mod,$(KOS_DRIVERS)))

$(DRV_SET_MODS) &: $(SYSTEM_DIR)/konaos.checked.json tools/modpack.py | $(MODULES)
	$(PYTHON) tools/modpack.py compose $(SYSTEM_DIR)/konaos.checked.json $(MODULES)

# libgfx's built-in font: the same pinned asset as a C byte list the
# const table (user/sdk/gfx/src/gfx_font.c) includes.  The path is
# spelled out: this rule sits before exe.mk defines EXE_SDK_BUILD.
$(BUILD)/user/sdk/gfx/font_builtin.inc: \
		drivers/v9958/assets/font_cp850_6x8.inc tools/fontpack.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/fontpack.py table $< $@

# libgfx's built-in 4x6 font: the pinned 4x6 asset as a C byte list the
# const table (user/sdk/gfx/src/gfx_font4.c) includes.
$(BUILD)/user/sdk/gfx/font4_builtin.inc: \
		drivers/v9958/assets/font_cp850_4x6.inc tools/fontpack.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/fontpack.py table4x6 $< $@

# --- user programs (SDK) ------------------------
# Every EXE is built by one exe_program line from user/sdk/exe.mk.  The
# sources compile with exactly -I abi -I user/sdk/include plus their own
# directory (extended only by explicit test-owned INCLUDES), crt0 and libkos
# are linked, the manifest is generated from the link map, and exepack packs
# and validates build/sys/user/<name>.exe.  STAGE=1 additionally copies the
# result to build/sys/modules, which the recovery manifests consume.

include user/sdk/exe.mk

# Explicit simulator probe; omitted from production targets and stores.
# On Zephyr-80 the probe's object rows use views in the zone `view`.
$(eval $(call exe_program,perf_probe,tests/perf,probe.c,STACK=512,\
	ZONES=view=4+2))
$(eval $(call exe_program,perf_printf,tests/perf,printf.c,STACK=512))
.PHONY: perf-probe
perf-probe: $(EXE_USER_ROOT)/perf_probe.exe $(EXE_USER_ROOT)/perf_printf.exe

# The helloworld sub-project declares its own demos (one exe_program line
# per program) next to their sources.
include user/helloworld/Makefile

# The monitor calls the SDK's diag wrappers (`diag_mem_read`, ...) and the
# SDK's diag header is the only place they are declared: `kos.h` does not
# include it, so the monitor names the SDK's diag
# directory, which `"diag.h"` resolves to.
$(eval $(call exe_program,monitor,user/monitor,\
	monitor.c monitor_exec.c monitor_mem.c monitor_io.c hexfmt.c \
	hexdump.c status.c,\
	STACK=512,STAGE=1,INCLUDES=user/sdk/include/kos))

# The shell: `/system/shell.exe`, the local recovery and serial root,
# an ordinary SDK program with no far code.  STAGE=1 puts the packed
# program where a system file's store consumes it, beside its monitor.
# It waits for keys and files, so its size matters and its speed does not.
# With these flags it fits without overlays. The rules take them now.
EXE_CFLAGS_PLAIN := $(EXE_CFLAGS)
EXE_CFLAGS += --opt-code-size --max-allocs-per-node 20000
$(eval $(call exe_program,shell,user/shell,\
	main.c parse.c path.c lookup.c builtin.c fscmd.c banner.c logo.c,\
	STACK=512,STAGE=1,LIBS=app:kres,INCLUDES=user/sdk/include/kos))
EXE_CFLAGS := $(EXE_CFLAGS_PLAIN)

# The device-release outcome program: tests/test_device_release.py starts
# it from the monitor or the shell with one mode tail.  It holds the card
# copy, so it is named on the default target beside the shell.
$(eval $(call exe_program,devtest,tests/device,\
	devtest.c,STACK=256,INCLUDES=user/sdk/include/kos))

all: $(EXE_USER_ROOT)/devtest.exe

$(eval $(call exe_program,spin,tests/target/process,spin.c,STACK=256))
$(eval $(call exe_program,zwait,tests/target/process,zwait.c,STACK=384))
$(eval $(call exe_program,zmail,tests/target/process,zmail.c,STACK=384))
$(eval $(call exe_program,zdesk,tests/target/process,zdesk.c,STACK=384))
$(eval $(call exe_program,zlink,tests/target/process,zlink.c,STACK=384,ZONES=page=4+1/data))
$(eval $(call exe_program,zdeskm,tests/target/process,zdeskm.c,STACK=384,ZONES=page=4+1/data))
$(zdeskm_OBJDIR)/zdeskm.rel: tests/target/process/zdesk.c UserSoftware/KDesk/src/link.c UserSoftware/KDesk/src/link.h
$(zdesk_OBJDIR)/zdesk.rel: UserSoftware/KView/src/link.c UserSoftware/KView/src/link.h
$(zlink_OBJDIR)/zlink.rel: user/sdk/src/kv_internal.h
$(eval $(call exe_program,exetest,tests/target/process,\
	exetest.c exetest_sp.asm,STACK=256,STAGE=1,\
	INCLUDES=tests/target/include))

# EXE v2 loader-outcome programs (test only): the
# exe2 image's process selftest runs them to prove the 4.8 zero-only rule
# (BSS zeroed, bank not cleared), the DATA-segment wiring and the
# container-over-64-KiB path.  exe2seg and exe2big attach DATA segment
# payloads through SEGMENTS=; the payload files are generated next to the
# program's manifest so the packer resolves them against --objdir.
EXE2_SEG_DIR := $(EXE_USER_ROOT)/exe2seg
EXE2_BIG_DIR := $(EXE_USER_ROOT)/exe2big

$(EXE2_SEG_DIR)/exe2seg.segments.json: tests/subsys/gen_exe2_segments.py
	$(PYTHON) tests/subsys/gen_exe2_segments.py seg $(EXE2_SEG_DIR)

$(EXE2_BIG_DIR)/exe2big.segments.json: tests/subsys/gen_exe2_segments.py
	$(PYTHON) tests/subsys/gen_exe2_segments.py big $(EXE2_BIG_DIR)

$(eval $(call exe_program,exe2probe,tests/target/process,\
	exe2probe.c,STACK=256,STAGE=1,\
	INCLUDES=tests/target/include))

$(eval $(call exe_program,persona,tests/target/process,\
	persona.c,STACK=256))

$(eval $(call exe_program,xobject,tests/target/process,\
	xobject.c,STACK=384))

$(eval $(call exe_program,xzone,tests/target/process,\
	xzone.c,STACK=384))

# A placement-only edit need not change the generated zones.h.
$(foreach name,ezaccept sndtest ztrtest kresload,$(EXE_USER_ROOT)/$(name)/$(name).link): Makefile

# The placed data-zone probe: ZONES= is a Zephyr-80 option.  Its
# helpers run in a CODE segment at 8000h, beside the data zone.
$(eval $(call exe_program,zview,tests/target/process,\
	zview.c zview_home.c zview_bulk.asm,STACK=384,\
	ZONES=buf=2+1:exec=4+2/code,OVERLAYS=home@exec,\
	PLACE=zview_home.c=home))
$(eval $(call exe_program,zaccept,tests/target/process,\
	zaccept.c,STACK=384,ZONES=wide=2+2:narrow=5+1))
# The executable-zone acceptance programs (tests/test_exec_zones.py): a
# data zone and two CODE zones with three segments; and the low-stack
# 16/40/8 layout.
$(eval $(call exe_program,ezaccept,tests/target/process,\
	ezaccept.c ezaccept_ev.c ezaccept_a.c ezaccept_b.c ezaccept_c.c,\
	STACK=512,PERMANENT=ezaccept_ev.c,\
	ZONES=dat=1+2:exb=3+1/code:exa=4+2/code,\
	OVERLAYS=ova@exa:ovb@exa:ovc@exb,\
	PLACE=ezaccept_a.c=ova:ezaccept_b.c=ovb:ezaccept_c.c=ovc))
$(eval $(call exe_program,ezlow,tests/target/process,\
	ezlow.c,STACK=512,STACK_TOP=0x4000,ZONES=story=2+5))
$(eval $(call exe_program,wild,tests/target/process,wild.c,STACK=256,ZONES=hole=4+1/data))
# A data-only CODE segment ENTERed by permanent code.
$(eval $(call exe_program,ezdyn,tests/target/process,\
	ezdyn.c ezdyn_d.c,STACK=512,ZONES=dz=4+2/code,\
	DATASEGS=zdyn@dz,PLACE=ezdyn_d.c=zdyn))

$(eval $(call exe_program,exe2seg,tests/target/process,\
	exe2seg.c,STACK=256,STAGE=1,\
	INCLUDES=tests/target/include,\
	SEGMENTS=$(EXE2_SEG_DIR)/exe2seg.segments.json))

$(eval $(call exe_program,exe2big,tests/target/process,\
	exe2big.c,STACK=256,STAGE=1,\
	INCLUDES=tests/target/include,\
	SEGMENTS=$(EXE2_BIG_DIR)/exe2big.segments.json))

# Filesystem outcome programs: the checks
# the image boots (`KOS_BOOT_PROGRAM=/system/fs_selftest.exe`) and the child
# it SYS_EXECs.  Both are ordinary SDK programs.
$(eval $(call exe_program,fs_selftest,tests/fs,\
	fs_selftest.c,STACK=384,STAGE=1))

$(eval $(call exe_program,fs_child,tests/fs,\
	fs_child.c,STACK=192,STAGE=1))

# Device-event outcome program: the `fs` image's `/system/events.exe`,
# run from the monitor's X.  It is the event mechanism's replay window
# (watch / loop / run / exit modes), so it lives in the filesystem image,
# which has the console, the card and now the timer driver.
$(eval $(call exe_program,events,tests/events,\
	events.c,STACK=384,STAGE=1))

# The I/O bench: the filesystem image's `/system/iobench.exe`, run from
# the monitor's X (`make fs-selftest` replays it), and a copy on the card
# for the bench runs the owner reads, so the default target builds it
# beside the other card programs.  It measures one row per I/O pattern
# with the TIMER clock and prints min/mean/max T-states per call.
$(eval $(call exe_program,iobench,tests/bench,\
	iobench.c,STACK=384,STAGE=1))

# The direct-text spike: the same mixed text through the console and
# through four direct-write renderers (font in CPU RAM, glyph bytes OUT
# to the data port).  Like READPH below it is not part of the default
# store; the owner carries TEXTBENCH.EXE on a card next to the image.
$(eval $(call exe_program,textbench,tests/bench,\
	textbench.c textbench_render.asm,STACK=384,STAGE=1))
# The renderers' assembly includes the pinned font asset (one source for
# the font).
textbench_INCFLAGS := -Idrivers/v9958/assets
$(EXE_USER_ROOT)/textbench/textbench_render.rel: \
		drivers/v9958/assets/font_cp850_6x8.inc

all: $(EXE_USER_ROOT)/iobench.exe

# The read-path measurement program (`make phase-image` builds it beside
# the instrumented image; the owner carries it on a card as READPH.EXE -
# the FAT 8.3 namespace cannot hold the source's name - and runs
# `readph BIG.BIN`).  It fetches the phase table the instrumented
# provider keeps and prints min/mean/max per phase; see its own header.
$(eval $(call exe_program,readphase,tests/perf,\
	readphase.c,STACK=384,ZONES=exec=5+1/code,OVERLAYS=measure@exec,\
	PLACE=readphase.c=measure))

all: $(EXE_USER_ROOT)/readphase.exe

# The vertical-blank event outcome program: a card program the production
# replay runs from the shell (tests/test_vblank.py), in no store.
$(eval $(call exe_program,vblank,tests/vblank,\
	vblank.c,STACK=256,STAGE=1))
$(vblank_OBJDIR)/vblank.rel: user/sdk/gfx/src/gfx_internal.h

all: $(EXE_USER_ROOT)/vblank.exe

# The sound-driver outcome program: a card program the production replay
# runs from the shell (tests/test_sound.py), in no store.
$(eval $(call exe_program,sound,tests/sound,\
	sound.c,STACK=384,STAGE=1))

all: $(EXE_USER_ROOT)/sound.exe

# The real-time interrupt outcome program: a card program the production
# replay runs from the shell (tests/test_rt.py), in no store.
$(eval $(call exe_program,rt,tests/rt,\
	rt.c rt_handler.asm,STACK=384,STAGE=1))

all: $(EXE_USER_ROOT)/rt.exe

# The serial-hold outcome program: a card program the production replay
# runs from the shell (tests/test_serial.py), in no store.
$(eval $(call exe_program,serial,tests/serial,\
	serial.c,STACK=384,STAGE=1))

all: $(EXE_USER_ROOT)/serial.exe

# The client of the driver example: a card program for /dev/serial/1.
$(eval $(call exe_program,rs232,tests/rs232,\
	rs232.c,STACK=384,STAGE=1))

all: $(EXE_USER_ROOT)/rs232.exe

# The sound-series harness self-test (tests/snd): writes marker ticks
# through sound_out that tests/snd_harness.py splits and times.
$(eval $(call exe_program,sndprobe,tests/snd,\
	sndprobe.c sndprobe_delay.asm,STACK=384))

all: $(EXE_USER_ROOT)/sndprobe.exe

# The libsnd outcome program: a card program the sound-series replays
# run from the shell (tests/test_snd.py).  `LIBS=snd` links libsnd
# after the program objects, before libkos; the private header names the
# engine counters the catchup mode reports.
# The timed callbacks stay visible across terminal activations.
AUDIO_TERM := $(foreach m,terminal session,libcon.lib($(m).rel)) \
	$(foreach m,gfx_console gfx gfx_mode gfx_font gfx_emit,libgfx.lib($(m).rel))
$(eval $(call exe_program,sndtest,tests/snd,\
	sndtest.c playback.c sndtest_put.asm,STACK=384,LIBS=snd,INCLUDES=user/sdk/snd/src,\
	PERMANENT=playback.c,ZONES=exec=4+2/code,OVERLAYS=work@exec:term@exec:extra@exec))

all: $(EXE_USER_ROOT)/sndtest.exe
$(eval $(call exe_program,ztrtest,tests/snd,\
	ztrtest.c playback.c sndtest_put.asm,STACK=384,LIBS=snd,INCLUDES=user/sdk/snd/src,\
	PERMANENT=playback.c,ZONES=exec=4+2/code,OVERLAYS=work@exec:term@exec))
sndtest_PRIVATE += $(AUDIO_TERM)
sndtest_PINS += $(addsuffix =term,$(AUDIO_TERM)) libgfx.lib(gfx_cmd.rel)=term libgfx.lib(v9958_io.rel)=permanent libgfx.lib(v9958_gfx.rel)=permanent
ztrtest_PRIVATE += $(AUDIO_TERM)
ztrtest_PINS += $(addsuffix =term,$(AUDIO_TERM)) libgfx.lib(gfx_cmd.rel)=term libgfx.lib(v9958_io.rel)=permanent libgfx.lib(v9958_gfx.rel)=permanent
all: $(EXE_USER_ROOT)/ztrtest.exe

# Keep the timer callback resident while foreground graphics code changes banks.
$(eval $(call exe_program,sndstress,tests/snd,\
	sndstress.c sndstress_tick.c,STACK=512,LIBS=snd:gfx,PERMANENT=sndstress_tick.c,\
	INCLUDES=user/sdk/snd/src,ZONES=exec=4+2/code,OVERLAYS=work@exec:draw@exec:term@exec,\
	PLACE=libgfx.lib(gfx_cmd.rel)=draw))
$(eval $(call exe_program,sndmanual,tests/snd,\
	sndmanual.c,STACK=384,LIBS=snd))
$(eval $(call exe_program,ztrmem,tests/snd,\
	ztrmem.c,STACK=384,LIBS=snd))
all: $(EXE_USER_ROOT)/sndstress.exe $(EXE_USER_ROOT)/sndmanual.exe $(EXE_USER_ROOT)/ztrmem.exe

$(eval $(call exe_program,sndmatrix,tests/snd,\
	sndmatrix.c,STACK=384,LIBS=snd,INCLUDES=user/sdk/snd/src))
all: $(EXE_USER_ROOT)/sndmatrix.exe

$(eval $(call exe_program,sndparse,tests/snd,\
	sndparse.c,STACK=384,LIBS=snd))
all: $(EXE_USER_ROOT)/sndparse.exe

# The libsnd PCM outcome program (tests/test_snd_pcm.py).
$(eval $(call exe_program,sndpcm,tests/snd,sndpcm.c,STACK=384,LIBS=snd))

all: $(EXE_USER_ROOT)/sndpcm.exe

$(eval $(call exe_program,ztrkres,tests/snd,\
	ztrloadkres.c,STACK=384,LIBS=snd:kres,INCLUDES=user/sdk/snd/src))

all: $(EXE_USER_ROOT)/ztrkres.exe

# The reader outcome programs (tests/reader): readertest runs the four
# adapters over a card fixture, readermap links the memory adapter
# alone (tests/test_reader.py checks both maps).
$(eval $(call exe_program,readertest,tests/reader,\
	readertest.c,STACK=384,LIBS=kres))

all: $(EXE_USER_ROOT)/readertest.exe

$(eval $(call exe_program,readermap,tests/reader,\
	readermap.c,STACK=384))

all: $(EXE_USER_ROOT)/readermap.exe

# The graphics foundation outcome program: a card program the graphics
# replays run from the shell (tests/test_gfx.py), in no store.
# `LIBS=gfx` links libgfx after the program objects, before libkos.
# It measures libGFX, so the terminal gives way and no call of libGFX crosses.
$(eval $(call exe_program,gfxtest,tests/gfx,\
	gfxtest.c,STACK=384,LIBS=gfx,ZONES=exec=4+2/code,OVERLAYS=main@exec:term@exec,\
	PLACE=gfxtest.c=main:libgfx.lib(gfx_atlas_draw.rel)=permanent:libcon.lib(terminal.rel)=term:libcon.lib(session.rel)=term:libgfx.lib(gfx_console.rel)=term))

# The placement probe (tests/test_exeplace.py): sources pinned to every
# zone, so each kind of crossing goes through a veneer.  Zephyr-80 only:
# the placement probes are the ezaccept programs.

all: $(EXE_USER_ROOT)/gfxtest.exe

# The KRES KonaOS edition outcome programs: card programs the KRES
# replays run from the shell (tests/test_kres_native.py), in no
# store.  `LIBS=kres` links libkres after the program objects, before
# libkos.  krestest installs the full adapter; kresread installs the
# read side only, and its map proves a reader links no mutation
# member.
$(eval $(call exe_program,krestest,tests/kres,\
	krestest.c,STACK=384,LIBS=kres))
$(eval $(call exe_program,kresread,tests/kres,\
	kresread.c,STACK=384,LIBS=kres))
# kresload: the catalog cache and the stepwise loader, a reader; on
# Zephyr-80 its XMEM loader views an object in the zone `view`.
$(eval $(call exe_program,kresload,tests/kres,\
	kresload.c kresload_io.c,STACK=384,LIBS=kres,PERMANENT=kresload_io.c,\
	ZONES=view=2+1:exec=4+2/code,OVERLAYS=code@exec:term@exec))

all: $(EXE_USER_ROOT)/krestest.exe $(EXE_USER_ROOT)/kresread.exe \
	$(EXE_USER_ROOT)/kresload.exe

# The TUI SDK outcome program: a card program the TUI replays run from the
# shell, in no store.  `LIBS=tui_widgets:tui` links the widget archive
# before its core dependency and both after the program objects, before
# libkos.  The core probe uses only `libtui`, so its map proves the key,
# region and widget members stay out of a screen-only program.  The
# 85-column fast-path modes live in tui_modes.c; the wide-capacity build
# links a stub instead, so its larger cell map stays inside the outcome
# program's data window.
$(eval $(call exe_program,tui_test,tests/tui,\
	tui_test.c tui_modes.c tui_puttext.c,STACK=256,LIBS=tui_widgets:tui))
# The same outcome program built for the wide capacity (TUI_GRID=128x35):
# its `gridsize` and `shift` modes prove the archive the option selects.
$(eval $(call exe_program,tui_wide,tests/tui,\
	tui_test.c tui_modes_stub.c,STACK=256,LIBS=tui_widgets:tui,TUI_GRID=128x35))
# The puttext equivalence mode on the wide capacity: its own program,
# since tui_wide has no room left for it.
$(eval $(call exe_program,tui_putwide,tests/tui,\
	tui_putwide.c tui_puttext.c,STACK=256,LIBS=tui,TUI_GRID=128x35))

$(eval $(call exe_program,tui_core_probe,tests/tui,\
	tui_core_probe.c,STACK=256,LIBS=tui))

$(eval $(call exe_program,tui_widget_probe,tests/tui,\
	tui_widget_probe.c,STACK=256,LIBS=tui_widgets:tui))

# The mouse outcome program: tui_mouse_enable, the events through the key
# loop and the clickable runners, driven by the scripted controller.
$(eval $(call exe_program,tui_mprobe,tests/tui,\
	tui_mprobe.c,STACK=256,LIBS=tui_widgets:tui))

# The mouse probe placed (tests/test_exeplace.py): tui_mplaced pins the
# libtui mouse member resident with the parentheses written as they are;
# tui_mdeclared pins only its own source, so the SDK's declaration of the
# member is what keeps it resident.
$(eval $(call exe_program,tui_mplaced,tests/tui,\
	tui_mprobe.c,STACK=256,LIBS=tui_widgets:tui,\
	PLACE=libtui.lib(tui_mouse.rel)=permanent))
$(eval $(call exe_program,tui_mdeclared,tests/tui,\
	tui_mprobe.c,STACK=256,LIBS=tui_widgets:tui,\
	ZONES=exec=4+2/code,OVERLAYS=probe@exec:more@exec,PLACE=tui_mprobe.c=probe))

all: $(EXE_USER_ROOT)/tui_test.exe $(EXE_USER_ROOT)/tui_core_probe.exe \
	$(EXE_USER_ROOT)/tui_widget_probe.exe $(EXE_USER_ROOT)/tui_wide.exe \
	$(EXE_USER_ROOT)/tui_putwide.exe $(EXE_USER_ROOT)/tui_mprobe.exe \
	$(EXE_USER_ROOT)/tui_mplaced.exe $(EXE_USER_ROOT)/tui_mdeclared.exe

# Standalone SDK TUI and graphics examples, built in-tree for the
# simulator acceptance only.  They are not added to any store.
$(eval $(call exe_program,tui_demo,user/sdk/examples,\
	tui_demo.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_keys,user/sdk/examples,\
	tui_keys.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_menu,user/sdk/examples,\
	tui_menu.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_dialog,user/sdk/examples,\
	tui_dialog.c,STACK=512,LIBS=tui_widgets:tui))
$(eval $(call exe_program,tui_mouse,user/sdk/examples,\
	tui_mouse.c,STACK=512,LIBS=tui_widgets:tui))
$(eval $(call exe_program,gfx_mouse,user/sdk/examples,\
	gfx_mouse.c,STACK=256,LIBS=gfx))

all: $(EXE_USER_ROOT)/tui_demo.exe $(EXE_USER_ROOT)/tui_keys.exe \
	$(EXE_USER_ROOT)/tui_dialog.exe $(EXE_USER_ROOT)/tui_mouse.exe \
	$(EXE_USER_ROOT)/tui_menu.exe \
	$(EXE_USER_ROOT)/gfx_mouse.exe

# SDK outcome programs for the console-order and stream replays
# (tests/test_io_sim.py): the `fs` image's `/system/iomix.exe` with its
# nested-exec child, and `/system/iostream.exe`, one card-file session
# through the stdio layer.
$(eval $(call exe_program,iomix,tests/io,\
	iomix.c,STACK=384,STAGE=1))

$(eval $(call exe_program,iomix_child,tests/io,\
	iomix_child.c,STACK=192,STAGE=1))

$(eval $(call exe_program,iostream,tests/io,\
	iostream.c,STACK=384,STAGE=1))

# The hardware exerciser: the validation store's
# `/system/hwtest.exe` runner, started from the monitor's X command.  It
# drives the programs above and the xmem family below from the store, so
# it carries no checks of its own beyond the namespace stage.
$(eval $(call exe_program,hwtest,tests/hwtest,\
	hwtest.c,STACK=256,STAGE=1))

# The monotonic-clock outcome program: the validation store's
# `/system/timer.exe`.  Run bare it is the owner's stopwatch check (one
# elapsed-second line per second); the `stage` tail runs the acceptance
# replay's checks.
$(eval $(call exe_program,timer,tests/timer,\
	timer.c,STACK=256,STAGE=1))

# The mouse outcome program: the validation store's
# `/system/mouse.exe`.  Run bare it is the owner's check with a dongle
# (the pointer follows the mouse and each press prints its text cell,
# until a key); the `stage` tail runs the acceptance replay's scripted
# reads and pointer checks.
$(eval $(call exe_program,mouse,tests/mouse,\
	mouse.c,STACK=256,STAGE=1))

# The game-controller outcome program: the validation store's
# `/system/joy.exe`.  Run bare it is the owner's check with the pads (each
# pad's latch byte and its bits whenever it changes, until a key); the
# `stage` tail runs the acceptance replay's checks.
$(eval $(call exe_program,joy,tests/joy,\
	joy.c,STACK=256,STAGE=1))

# The device-event board check: the serial store's
# `/system/beat.exe`.  Run bare it subscribes to the timer's event source
# at 500 ms, toggles a 440 Hz PSG0 tone at every delivery for ten seconds
# and prints `count/missed` per second - the ear-and-stopwatch check of
# the event mechanism's deadlines on a board.
$(eval $(call exe_program,beat,tests/beat,\
	beat.c,STACK=384,STAGE=1,\
	INCLUDES=user/sdk/include/kos))

# kflash writes another KonaOS to flash, kboot starts one from RAM
# (docs/loader.md). Both come from one source and run from a card.
$(eval $(call exe_program,kflash,user/update,\
	kflash.c mover.asm,STACK=512,\
	INCLUDES=user/sdk/include/kos:platform/zephyr80/private:platform/zephyr80/public))
$(eval $(call exe_program,kboot,user/update,\
	kboot.c mover.asm,STACK=512,\
	INCLUDES=user/sdk/include/kos:platform/zephyr80/private:platform/zephyr80/public))
$(kflash_OBJDIR)/kflash.rel $(kboot_OBJDIR)/kboot.rel: user/update/update.c
# The settings in flash, from the command line.
$(eval $(call exe_program,kset,user/kset,kset.c,STACK=384))
all: $(EXE_USER_ROOT)/kflash.exe $(EXE_USER_ROOT)/kboot.exe $(EXE_USER_ROOT)/kset.exe

# In no production store. On the board they run from a card.
all: $(foreach name,hwtest timer mouse joy beat,$(EXE_USER_ROOT)/$(name).exe)

# XMEM allocation/view checks, nested child, and CODE-segment call fixtures.
# xmem_far declares two CODE segments in exec; DATA views use win.
$(eval $(call exe_program,xmem_selftest,tests/xmem,\
	xmem_selftest.c,STACK=512,STACK_TOP=0xA000,STAGE=1,ZONES=win=5+2))

$(eval $(call exe_program,xmem_child,tests/xmem,\
	xmem_child.c,STACK=256,STAGE=1))

# On Zephyr-80 the two far halves are CODE segments 1 and 2 of one
# CODE zone at 8000h.
$(eval $(call exe_program,xmem_far,tests/xmem,\
	xmem_far.c xmem_far_code.c xmem_far_code2.c,STACK=384,STAGE=1,\
	ZONES=exec=4+2/code,OVERLAYS=far1@exec:far2@exec,\
	PLACE=xmem_far_code.c=far1:xmem_far_code2.c=far2))

# Far-data outcome program: the filesystem image's
# `/system/far_data.exe` runner, an ordinary SDK program that maps its own
# DATA1 segment, fills a mappable object straight through the window,
# reads the blob row and the store's `known.bin`, loads files whole with
# `xload` and proves the bank-exhaustion refusal.  Its DATA1 pair (a
# `const` table in `_DATA1`, a zeroed array in `_DATA1B`) and its FAR1
# half are the rule's own three rows; `banks.exe` is the hand-written
# six-row container that cannot fit in a bank budget, and both the program
# and the `known.bin` DATA file it reads are store files.  Both are
# Zephyr-80 programs: the window and the bank budget are its own.
$(eval $(call exe_program,far_data,tests/fardata,\
    far_data.c far_data_levels.c far_data_far.c,STACK=512,STAGE=1,\
    ZONES=exec=4+2/code:lv=2+1:io=3+1,OVERLAYS=far@exec,DATASEGS=levels@lv,\
    PLACE=far_data_levels.c=levels:far_data_far.c=far,\
    BLOBS=far_data_blob.bin))

$(MODULES)/known.bin: tests/fardata/known.bin | $(MODULES)
	cp $< $@

# Namespace acceptance programs: the client the image
# boots (KOS_BOOT_PROGRAM=/system/ns.exe) and the child it SYS_EXECs.  Both
# are SDK programs whose channel calls and output go through
# tests/ns/nscall.asm; the client leaves 0100h-010Fh free for its NS_OP
# argument block.
$(eval $(call exe_program,ns,tests/ns,\
	nscall.asm nsout.c ns.c,STACK=256,STAGE=1,\
	LOWBASE=0x0110,CODEBASE=0x013D,INCLUDES=tests/target/include))

$(eval $(call exe_program,nschild,tests/ns,\
	nscall.asm nsout.c nschild.c,STACK=192,STAGE=1,\
	INCLUDES=tests/target/include))

# Both clients compare the public VIDEO object reported by the test publisher.
# These fixtures include a shared header outside their source directories.
$(fs_selftest_OBJDIR)/fs_selftest.rel $(rt_OBJDIR)/rt.rel \
$(hwtest_OBJDIR)/hwtest.rel $(xmem_selftest_OBJDIR)/xmem_selftest.rel \
$(xmem_far_OBJDIR)/xmem_far_code.rel: tests/foreground.h

$(ns_OBJDIR)/ns.rel $(nschild_OBJDIR)/nschild.rel: tests/target/include/ns_test.h

# Driver handler acceptance client: the program the drv image boots
# (KOS_BOOT_PROGRAM=/system/drv.exe), a raw RST 20h client of the converted
# JOY, timer, sound, HID and V9958 handlers (tests/test_drv_selftest_sim.py).
$(eval $(call exe_program,drv,tests/ns,\
	nscall.asm nsout.c drv.c,STACK=256,STAGE=1,\
	INCLUDES=tests/target/include))

# Deterministic malformed EXE containers (see
# tests/subsys/gen_exe_fixtures.py) of the process acceptance
# manifest; the stamp makes `make clean && make exe-test` self-contained.
$(MODULES)/exe-fixtures.stamp: tests/subsys/gen_exe_fixtures.py \
		tools/exepack.py | $(MODULES)
	$(PYTHON) tests/subsys/gen_exe_fixtures.py $(MODULES)
	touch $@

# --- standalone SDK package --------------------------------
# `make sdk` assembles build/kos-sdk-<version>/ and its tarball: the SDK
# headers (with the ABI closure they include), the prebuilt libkos.lib and
# crt0.rel, the standalone tools (exepack, exemanifest, ihx, exerun), the
# program rules, the template, the examples and the docs.  A developer unpacks the
# tarball and builds a program with no OS source (docs/sdk.md, "Using the
# standalone SDK"); tests/test_sdk_package.py builds the tarball
# out-of-tree and runs the result.  The SDK is built for BOARD: `make sdk
# ` assembles build/sys/kos-sdk-<version>/, whose
# libraries carry the mapping members and whose mk/board.mk makes
# every program it builds a EXE.

KOS_SDK_NAME := kos-sdk-$(KOS_SDK_VERSION)
KOS_SDK_DIR     := $(BUILD)/$(KOS_SDK_NAME)
KOS_SDK_TARBALL := $(BUILD)/$(KOS_SDK_NAME).tar.gz

SDK_INPUTS := $(wildcard abi/kos/*.h) \
	$(wildcard user/sdk/include/*.h) $(wildcard user/sdk/include/kos/*.h) \
	$(wildcard user/sdk/include/klibc/*.h) \
	$(wildcard user/sdk/tui/src/*) \
	$(wildcard user/sdk/widgets/src/*) \
	$(wildcard user/sdk/ui/src/*) $(wildcard user/sdk/gfx/src/*) \
	$(wildcard user/sdk/gfx/src/backends/v9958/*) \
	$(wildcard user/sdk/template/*) $(wildcard user/sdk/examples/*) \
	docs/sdk.md docs/tui-sdk.md docs/ui-sdk.md docs/gfx-sdk.md docs/kres-sdk.md docs/kres-format.md docs/app-sdk.md docs/exe-format.md docs/snd-sdk.md docs/csm-language.md docs/ZTR-Format.md docs/kview-sdk.md $(wildcard docs/images/kview/*.png) mk/kos.mk \
	formats/include/exe.h \
	tools/exepack.py tools/exemanifest.py tools/exeplace.py tools/ihx.py tools/kimg.py tools/kimglz.py \
	tools/exerun.py tools/exerun-font.lua tools/fontpack.py \
	drivers/v9958/assets/font_cp850_6x8.inc tools/pcmconv.py tools/apppack.py tools/sdkpack.py \
	UserSoftware/SNTracker/tools/csmc.py UserSoftware/SNTracker/tools/csm_language.py \
	UserSoftware/SNTracker/tools/fur2ztr.py $(wildcard user/sdk/examples/snd-assets/*) \
	$(wildcard user/sdk/examples/app/*) $(wildcard user/sdk/examples/app/resources/*)

sdk: $(KOS_SDK_TARBALL)
	@echo "sdk: $(KOS_SDK_DIR)"
	@echo "sdk: $(KOS_SDK_TARBALL)"

$(KOS_SDK_TARBALL): $(EXE_LIBCON) $(EXE_SDK_RELEASE_LIB) $(EXE_LIBTUI) $(EXE_LIBTUI_WIDE) \
		$(EXE_LIBTUI_WIDGETS) $(EXE_LIBUI) $(EXE_LIBGFX) $(EXE_LIBKRES) $(EXE_LIBAPP) \
		$(EXE_LIBSND) \
		$(EXE_CRT0) $(BUILD)/host/kres $(SDK_INPUTS)
	$(PYTHON) tools/sdkpack.py --version $(KOS_SDK_VERSION) \
		--libcon $(EXE_LIBCON) --libkos $(EXE_SDK_RELEASE_LIB) --libtui $(EXE_LIBTUI) \
		--libtui-wide $(EXE_LIBTUI_WIDE) \
		--libtui-widgets $(EXE_LIBTUI_WIDGETS) \
		--libui $(EXE_LIBUI) --libgfx $(EXE_LIBGFX) \
		--libkres $(EXE_LIBKRES) --libapp $(EXE_LIBAPP) \
		--libsnd $(EXE_LIBSND) \
		--crt0 $(EXE_CRT0) \
		--kres $(BUILD)/host/kres \
		--out $(KOS_SDK_DIR) --tar $@

# Use the same standalone project as a manual KView build. Each image
# unpacks its own kit and owns its own object tree, even under parallel make.
# KVIEW_DIR=UserSoftware/KView builds the earlier desktop. Use another BUILD
# and SYSTEM_DIR for it.
KVIEW_DIR ?= UserSoftware/KDesk
KVIEW_BUILD := $(abspath $(BUILD)/kview)
$(MODULES)/kview.exe: $(KOS_SDK_TARBALL) UserSoftware/sdk.mk \
		$(KVIEW_DIR)/Makefile $(wildcard $(KVIEW_DIR)/src/*) | $(MODULES)
	$(MAKE) -C $(KVIEW_DIR) KOS_BUILD="$(KVIEW_BUILD)" \
		KOS_SDK_ARCHIVE="$(abspath $<)" KOS_SDK_ROOT="$(KVIEW_BUILD)/$(KOS_SDK_NAME)" all
	cp "$(KVIEW_BUILD)/user/kview.exe" $@

# The file browser that the desktop starts, built the same way.
KFILES_DIR := UserSoftware/KFiles
KFILES_BUILD := $(abspath $(BUILD)/kfiles)
$(MODULES)/files.exe: $(KOS_SDK_TARBALL) UserSoftware/sdk.mk \
		$(KFILES_DIR)/Makefile $(wildcard $(KFILES_DIR)/src/*) | $(MODULES)
	$(MAKE) -C $(KFILES_DIR) KOS_BUILD="$(KFILES_BUILD)" \
		KOS_SDK_ARCHIVE="$(abspath $<)" KOS_SDK_ROOT="$(KFILES_BUILD)/$(KOS_SDK_NAME)" all
	cp "$(KFILES_BUILD)/user/files.exe" $@

# Settings, in the cup menu of the desktop, built the same way.
KSETTINGS_DIR := UserSoftware/KSettings
KSETTINGS_BUILD := $(abspath $(BUILD)/ksettings)
$(MODULES)/settings.exe: $(KOS_SDK_TARBALL) UserSoftware/sdk.mk \
		$(KSETTINGS_DIR)/Makefile $(wildcard $(KSETTINGS_DIR)/src/*) | $(MODULES)
	$(MAKE) -C $(KSETTINGS_DIR) KOS_BUILD="$(KSETTINGS_BUILD)" \
		KOS_SDK_ARCHIVE="$(abspath $<)" KOS_SDK_ROOT="$(KSETTINGS_BUILD)/$(KOS_SDK_NAME)" all
	cp "$(KSETTINGS_BUILD)/user/settings.exe" $@

# The logo in About KView, in the greys of the desktop.
$(MODULES)/logo.g6: user/shell/konaos-logo-80x46.lmmc tools/g6pack.py | $(MODULES)
	$(PYTHON) tools/g6pack.py --desktop $< $@

# --- ROMFS recovery store (ROM pages 08h-2Bh) ------------------------------------
# Every image packs the store tools/systemgen.py wrote for its system file:
# the driver images in load order, drivers.man, then the image's own files.
# The subsystem, process and exe2 acceptance images carry the loader,
# ROMFS and EXE fixtures, and tests/test_romfs_sim.py patches the packed subsystem image in
# place to exercise the kernel's validation (the corrupt-store outcome).
#
# The store's programs arrive through their own rules (one exe_program line
# each); the malformed EXE containers arrive together from one generator run,
# so a store that lists one of them waits for that run's stamp.
EXE_FIXTURES := $(filter $(MODULES)/exe-%,$(KOS_STORE_FILES))
ifneq ($(EXE_FIXTURES),)
$(EXE_FIXTURES): $(MODULES)/exe-fixtures.stamp
endif

$(BUILD)/recovery.romfs: $(BUILD)/store.json $(DRV_SET_MODS) \
		$(MODULES)/drivers.man \
		$(KOS_STORE_FILES) $(EXE_FIXTURES) tools/romfspack.py \
		platform/zephyr80/private/memory.inc platform/zephyr80/public/hardware.inc | $(BUILD)
	$(PYTHON) tools/romfspack.py --memory-inc platform/zephyr80/private/memory.inc pack \
		$(BUILD)/store.json $@ --objdir $(MODULES)

# --- acceptance-only driver objects (tests/) --------------------------------
# The test-only drivers are ordinary driver images: their objects build like
# a production driver's. The placement declaration assigns their linked
# CODE, DATA and boot initializers. They build
# only when a system file selects them.  Their object names carry a prefix so
# they can never collide with a production driver's objects in one module
# directory.

# The namespace acceptance synthetic publisher: one real
# driver image whose /dev publications travel in the container the loader
# reads.
$(MODULES)/nsdev.rel: tests/target/ns/nsdev.asm | $(MODULES)
	$(SDASZ80) -plosgff $(KOS_ASFLAGS) -o $@ $<

$(MODULES)/nsdev_boot.rel: tests/target/ns/nsdev_boot.c \
		tests/target/include/ns_test.h drivers/include/driver.h | $(MODULES)
	$(SDCC) $(DRV_BOOT) -Itests/target/include $< -o $@

# --- boot-program setting --------------------------------------
# tools/systemgen.py validated KOS_BOOT_PROGRAM against the store it wrote -
# an absolute path to one file directly under /system, at most
# KOS_PATH_MAX - 1 bytes, naming an EXE the store carries - and the setting
# travels as a header, never as a -D value: SDCC 4.5.0's driver aborts when
# any argument contains ".exe" (SDCCutil.c's setPrefixSuffix asserts the
# preprocessor command line free of the extension) and every boot program is
# an EXE.  The header depends on the generated system file, so a parallel
# build cannot link a kernel whose boot path was never validated.
BOOT_PROGRAM_H := $(BUILD)/boot_program.h

$(BOOT_PROGRAM_H): $(SYSTEM_STAMP)
	printf '%s\n' \
	    '#define KOS_BOOT_PROGRAM "$(KOS_BOOT_PROGRAM)"' \
	    '#define KOS_BOOT_DESKTOP $(if $(filter desktop,$(KOS_BOOT_AFTER_EXIT)),1,0)' \
	    '#define KOS_BOOT_SHELL $(if $(filter /system/shell.exe,$(KOS_BOOT_PROGRAM)),1,0)' \
	    '#define KOS_BOOT_AFTER_MONITOR $(if $(filter monitor,$(KOS_BOOT_AFTER_EXIT)),1,0)' \
	    > $@


# --- simulator core ----------------------------------------------------------
# The simulator's Z80 core in C (tests/simcore), which every replay runs
# on; tests/z80sim.py loads it and tests/test_sim_trace.py pins its
# behaviour.  `all` builds the library, so the application suites find it
# after `make`.

SIM_CORE_LIB := build/sim/libz80core.so

all: $(SIM_CORE_LIB)

sim-core: $(SIM_CORE_LIB)

$(SIM_CORE_LIB): tests/simcore/z80core.c tests/simcore/z80core.h
	@mkdir -p $(dir $@)
	cc -O2 -Wall -Wextra -shared -fPIC -o $@ tests/simcore/z80core.c

# --- KRES host tool ----------------------------------------------------------
# The portable core plus the stdio tool, for development and export.

KRES_CORE_SRC := $(wildcard user/sdk/kres/src/*.c)
KRES_APP_SRC := user/sdk/app/preview.c user/sdk/app/container.c

kres-host: $(BUILD)/host/kres

$(BUILD)/host/kres: $(KRES_CORE_SRC) $(KRES_APP_SRC) tools/kres/main.c user/sdk/app/internal.h \
		    user/sdk/include/kos/kres.h user/sdk/include/kos/app.h \
		    user/sdk/kres/host/kos/types.h
	@mkdir -p $(dir $@)
	cc -std=c99 -Wall -Wextra -Werror -Iuser/sdk/kres/host -Iabi \
	   -Iuser/sdk/include -Iuser/sdk/kres/src \
	   -o $@ $(KRES_CORE_SRC) $(KRES_APP_SRC) tools/kres/main.c

# Supported application fixtures use their standalone SDK build roots.
SUPPORTED_APPS := ColecoGo GfxDemo KonaCommander KonaEdit PadStat \
	PCMPlay PView RTBench SC2 SDBench SNTracker VGMPlayer ZTRCheck
.PHONY: apps
apps: sdk
	@for app in $(SUPPORTED_APPS); do \
	 $(MAKE) -C UserSoftware/$$app || exit $$?; done

# Discovery starts only after every retained fixture is built.
test: check-fast

check:
	@$(MAKE) all >/dev/null
	@before=$$(sha256sum $(SYSTEM_IMAGE) | cut -d' ' -f1); \
	 $(MAKE) clean >/dev/null && $(MAKE) all >/dev/null || exit $$?; \
	 after=$$(sha256sum $(SYSTEM_IMAGE) | cut -d' ' -f1); \
	 test "$$before" = "$$after" || { echo "check: rebuild differs"; exit 1; }; \
	 echo "check: reproducible rebuild $$after"
	@$(MAKE) check-fast

.PHONY: test-fixtures
test-fixtures: all flash-image kres-host \
		$(addprefix $(EXE_USER_ROOT)/,$(addsuffix .exe,$(KOS_PROGRAMS)))

check-fast: test-fixtures sdk boot_test transitions_test process_test acceptance-images apps
	$(PYTHON) -m unittest discover -s tests -v
	$(MAKE) $(SYSTEM_IMAGE)
	sha256sum $(SYSTEM_IMAGE)
	@echo "make check: OK"

clean:
	rm -rf $(BUILD) build build-*

# --- host-side MOD tooling tests -------------------------------------------
# Validates the selected native driver binding records and XL4 inputs.

mod-test: $(DRV_SET_MODS)
	$(PYTHON) tools/modpack.py validate $(DRV_SET_MODS)
	$(PYTHON) tools/modpack.py dump $(MODULES)/sio.mod
	$(PYTHON) -m unittest discover -s tests -p 'test_mod.py' -v
	@echo "mod-test: OK"


romfs-test: image
	$(PYTHON) tools/romfspack.py --memory-inc platform/zephyr80/private/memory.inc \
		validate $(BUILD)/recovery.romfs
	$(PYTHON) tools/romfspack.py --memory-inc platform/zephyr80/private/memory.inc \
		dump $(BUILD)/recovery.romfs
	$(PYTHON) -m unittest discover -s tests -p 'test_romfs.py' -v
	@echo "romfs-test: OK"

exe-test: image fs-image boot-corrupt-image $(MODULES)/exetest.exe $(MODULES)/exe-fixtures.stamp
	$(PYTHON) tools/exepack.py validate $(MODULES)/exetest.exe
	$(PYTHON) tools/exepack.py dump $(MODULES)/exetest.exe
	$(PYTHON) -m unittest discover -s tests -p 'test_exe.py' -v
	@echo "exe-test: OK"

monitor-test: image $(MODULES)/monitor.exe
	$(PYTHON) tools/exepack.py validate $(MODULES)/monitor.exe
	$(PYTHON) tools/exepack.py dump $(MODULES)/monitor.exe
	$(PYTHON) -m unittest discover -s tests -p 'test_monitor.py' -v
	@echo "monitor-test: OK"

ioc-test: $(MODULES)/ioc.mod
	$(PYTHON) tools/modpack.py validate $(MODULES)/ioc.mod
	$(PYTHON) tools/modpack.py dump $(MODULES)/ioc.mod
	$(PYTHON) -m unittest discover -s tests -p 'test_ioc.py' -v
	@echo "ioc-test: OK"

# --- HID tooling ----------------------------------------------------------

hid-test: $(MODULES)/hid.mod
	$(PYTHON) tools/modpack.py validate $(MODULES)/hid.mod
	$(PYTHON) tools/modpack.py dump $(MODULES)/hid.mod
	$(PYTHON) -m unittest discover -s tests -p 'test_hid.py' -v
	@echo "hid-test: OK"

# --- video tooling --------------------------------------------------------

v9958-test: $(MODULES)/v9958.mod $(EXE_SDK_BUILD)/gfx/font_builtin.inc
	$(PYTHON) tools/modpack.py validate $(MODULES)/v9958.mod
	$(PYTHON) tools/modpack.py dump $(MODULES)/v9958.mod
	$(PYTHON) tools/fontpack.py verify drivers/v9958/assets/font_cp850_6x8.inc
	$(PYTHON) tools/fontpack.py verify4x6 drivers/v9958/assets/font_cp850_4x6.inc
	$(PYTHON) -m unittest discover -s tests -p 'test_v9958.py' -v
	@echo "v9958-test: OK"

# Each acceptance image uses the nucleus and its own assets.
define ACCEPTANCE_IMAGE
.PHONY: $(1)-image
$(1)-image:
	$$(MAKE) BUILD=$(2)/sys SYSTEM_DIR=$(2) SYSTEM=$(3) $(4) $(2)/konaos$(5).bin
endef
$(eval $(call ACCEPTANCE_IMAGE,serial,build-serial,serial,,-serial))
$(eval $(call ACCEPTANCE_IMAGE,validation,build-validation,validation,,))
$(eval $(call ACCEPTANCE_IMAGE,console-serial,build-console-serial-selftest,console-serial,,-console-serial-selftest))
$(eval $(call ACCEPTANCE_IMAGE,console-missing,build-console-serial-fail-selftest,console-serial-missing,,-console-serial-fail-selftest))
$(eval $(call ACCEPTANCE_IMAGE,driver-init-fail,build-driver-init-fail-selftest,console-init-fail,,-driver-init-fail-selftest))
$(eval $(call ACCEPTANCE_IMAGE,fs,build-fs-selftest,fs,,-fs-selftest))
$(eval $(call ACCEPTANCE_IMAGE,xmem,build-xmem-selftest,xmem,,-xmem-selftest))
$(eval $(call ACCEPTANCE_IMAGE,ns,build-ns-selftest,ns,,-ns-selftest))
$(eval $(call ACCEPTANCE_IMAGE,drv,build-drv-selftest,drv,,-drv-selftest))
$(eval $(call ACCEPTANCE_IMAGE,boot-missing,build-boot-missing-selftest,boot-missing,,-boot-missing-selftest))
$(eval $(call ACCEPTANCE_IMAGE,boot-corrupt,build-boot-corrupt-selftest,boot-corrupt,,-boot-corrupt-selftest))
$(eval $(call ACCEPTANCE_IMAGE,rs232,build-rs232,rs232,,))
$(eval $(call ACCEPTANCE_IMAGE,hellofs,build-hellofs,hellofs,,))
$(eval $(call ACCEPTANCE_IMAGE,hello,build-helloworld,helloworld,,-helloworld))
$(eval $(call ACCEPTANCE_IMAGE,residency-growth,build-residency-growth,residency-growth,,))
$(eval $(call ACCEPTANCE_IMAGE,phase,build-phase,production,KOS_PHASE_FLAGS=-DKOS_IOC_PHASES=1,))

acceptance-images: serial-image validation-image console-serial-image console-missing-image driver-init-fail-image \
	fs-image xmem-image ns-image drv-image boot-missing-image boot-corrupt-image \
	hello-image phase-image-build ipc-channel-image

phase-image: $(EXE_USER_ROOT)/readphase.exe

phase-image-build: phase-image

console-serial-selftest: console-serial-image console-missing-image driver-init-fail-image
	$(PYTHON) -m unittest tests.test_console_serial -v
fs-selftest: all fs-image
	$(PYTHON) -m unittest tests.test_fs_selftest_sim tests.test_events tests.test_far_data tests.test_io_sim -v
xmem-selftest: xmem-image
	$(PYTHON) -m unittest tests.test_xmem_selftest_sim -v
ns-selftest: ns-image
	$(PYTHON) -m unittest tests.test_ns_selftest_sim -v
drv-selftest: drv-image
	$(PYTHON) -m unittest tests.test_drv_selftest_sim -v
boot-fallback-selftest: image serial-image validation-image fs-image boot-missing-image boot-corrupt-image $(EXE_USER_ROOT)/tui_mouse.exe
	$(PYTHON) -m unittest tests.test_boot_policy -v
helloworld-image: hello-image
	$(PYTHON) -m unittest tests.test_sdk -v
# The phase builder is separate from its replay, so discovery runs it once.
phase-test: phase-image
	$(PYTHON) -m unittest tests.test_readpath -v

# Zephyr-80 boot proof image (test-only, no nucleus): pass-mode start,
# DAT programming, the common page, the ROM-to-RAM copy, the mapped handoff
# and the IOC reset back to the ROM boot view (tests/test_boot.py).
# The image is the whole 512 KiB flash (sim and MAME `-flash`).

BOOT_TEST_DIR := build-boot-test

boot_test: $(BOOT_TEST_DIR)/boot_test.bin $(SIM_CORE_LIB)
	@echo "boot_test image: $(BOOT_TEST_DIR)/boot_test.bin"

$(BOOT_TEST_DIR)/boot_test.bin: tests/target/boot/boot_test.asm \
		platform/zephyr80/public/hardware.inc
	@mkdir -p $(BOOT_TEST_DIR)
	$(SDASZ80) -plosgff -Iplatform/zephyr80/public \
		-o $(BOOT_TEST_DIR)/boot_test.rel $<
	$(SDLDZ80) -m -w -i $(BOOT_TEST_DIR)/boot_test.ihx $(BOOT_TEST_DIR)/boot_test.rel
	makebin -s 524288 $(BOOT_TEST_DIR)/boot_test.ihx $@

# Zephyr-80 transitions image (test-only, ): the kernel's
# transition sources assembled for - the syscall gate, page zero, the
# IRQ executive, its vectors, init and code end, the event core, the
# mapping state and the view operations - around a bootstrap, stub
# dispatchers and a process in the working bank
# (tests/test_transitions.py).  The image is the whole 512 KiB
# flash, including the gate cost fixture.

TRANSITIONS_TEST_DIR := build-transitions-test
TRANSITIONS_TEST_ASFLAGS := $(KOS_ASFLAGS)
TRANSITIONS_TEST_INC := $(wildcard platform/zephyr80/*/*.inc) \
	kernel/memory/map_ops.inc kernel/memory/view_layout.inc platform/zephyr80/public/hardware.inc
TRANSITIONS_TEST_KERNEL := kernel/syscall/page_zero.asm kernel/syscall/entry.asm \
	kernel/irq/entry.asm kernel/irq/vectors.asm kernel/irq/init.asm \
	kernel/event/event_common.asm kernel/memory/mapping.asm \
	kernel/memory/view_ops.asm kernel/irq/code_end.asm
TRANSITIONS_TEST_RELS := $(TRANSITIONS_TEST_DIR)/transitions_test.rel \
	$(foreach src,$(TRANSITIONS_TEST_KERNEL),$(TRANSITIONS_TEST_DIR)/$(subst /,_,$(basename $(src))).rel)
TRANSITIONS_TEST_LINK := -b _CODE=0x2000 -b _IRQ_BOOT=0x3F00 -b _DATA=0x4000 -b _PROC=0x6000 \
	-b _COMMON=0xE000

transitions_test: $(TRANSITIONS_TEST_DIR)/transitions_test.bin \
		$(TRANSITIONS_TEST_DIR)/exec/proof.json $(SIM_CORE_LIB)
	@echo "transitions_test image: $(TRANSITIONS_TEST_DIR)/transitions_test.bin"

$(TRANSITIONS_TEST_DIR)/transitions_test.rel: tests/target/transitions/transitions_test.asm \
		$(TRANSITIONS_TEST_INC)
	@mkdir -p $(TRANSITIONS_TEST_DIR)
	$(SDASZ80) -plosgff $(TRANSITIONS_TEST_ASFLAGS) -o $@ $<

define TRANSITIONS_TEST_RULE
$(TRANSITIONS_TEST_DIR)/$(subst /,_,$(basename $(1))).rel: $(1) $(TRANSITIONS_TEST_INC)
	@mkdir -p $(TRANSITIONS_TEST_DIR)
	$(SDASZ80) -plosgff $(TRANSITIONS_TEST_ASFLAGS) -o $$@ $$<
endef
$(foreach src,$(TRANSITIONS_TEST_KERNEL),$(eval $(call TRANSITIONS_TEST_RULE,$(src))))

$(TRANSITIONS_TEST_DIR)/transitions_test.bin: $(TRANSITIONS_TEST_RELS)
	$(SDLDZ80) -m -w -i $(TRANSITIONS_TEST_DIR)/transitions_test.ihx $(TRANSITIONS_TEST_LINK) \
		$(TRANSITIONS_TEST_RELS)
	makebin -s 524288 $(TRANSITIONS_TEST_DIR)/transitions_test.ihx $@

# Channel-call self-test image (test-only): the channel call
# (kernel/ipc/ipc_call.asm) with both gates, page zero, the comparing
# writers, the DAT state, the IRQ executive and trampoline with its writer
# keys and the event core, linked around a fixture of C-symbol stubs, a
# process and test providers in two CODE pairs
# (tests/target/ipc_channel/channel_test.asm).  The test loads the linked
# records into SRAM by link page (tests/test_ipc_channel_sim.py).
# ipc_asm.asm takes the production placement's binding constants.

IPC_CHANNEL_TEST_DIR := build-ipc-channel-test
IPC_CHANNEL_TEST_KERNEL := kernel/syscall/page_zero.asm kernel/syscall/entry.asm \
	kernel/ipc/ipc_call.asm kernel/ipc/ipc_asm.asm kernel/memory/view_static.asm \
	kernel/memory/mapping.asm kernel/memory/page_copy.asm kernel/irq/entry.asm \
	kernel/irq/vectors.asm kernel/irq/init.asm kernel/event/event_common.asm \
	kernel/irq/code_end.asm
IPC_CHANNEL_TEST_ABI := $(IPC_CHANNEL_TEST_DIR)/kos_abi.inc
IPC_CHANNEL_TEST_INC := $(TRANSITIONS_TEST_INC) kernel/ipc/ipc_call.inc \
	kernel/memory/view_core.inc kernel/runtime/fastcopy.inc $(SYSTEM_DIR)/bindings.inc \
	$(IPC_CHANNEL_TEST_ABI)
IPC_CHANNEL_TEST_RELS := $(IPC_CHANNEL_TEST_DIR)/channel_test.rel \
	$(foreach src,$(IPC_CHANNEL_TEST_KERNEL),$(IPC_CHANNEL_TEST_DIR)/$(subst /,_,$(basename $(src))).rel)
IPC_CHANNEL_TEST_LINK := -b _CODE=0x2000 -b _RCONST=0x3F00 -b _DATA=0x4000 \
	-b _VIEW_FRAMES=0x5500 -b _IPC_TABLES=0x5800 -b _IRQ_BOOT=0x5B00 \
	-b _COMMON=0xE000 -b _COMMON_DATA=0xE800 -b _PROV_A=0x16000 -b _PROV_B=0x26000 \
	-b _PROC=0x36000

ipc-channel-image: $(IPC_CHANNEL_TEST_DIR)/ipc_channel_test.ihx

# The errno values, the no-process pid and the channel-call layouts
# (kernel/ipc/ipc_layout.h, the one source the C side also compiles), as
# assembler symbols, for the channel call (kernel/ipc/ipc_call.inc) in the
# production and test images.
$(IPC_CHANNEL_TEST_ABI) $(SYSTEM_DIR)/kos_abi.inc: abi/kos/errno.h kernel/include/process.h \
		kernel/ipc/ipc_layout.h
	@mkdir -p $(@D)
	sed -n -E 's/^#define (KOS_E[A-Z0-9]+)[[:space:]]+(0x[0-9A-Fa-f]+)u?.*/\1 = \2/p' \
		abi/kos/errno.h > $@.tmp
	sed -n -E 's/^#define (PROCESS_NO_PROCESS)[[:space:]]+(0x[0-9A-Fa-f]+)u?.*/\1 = \2/p' \
		kernel/include/process.h >> $@.tmp
	sed -n -E 's/^#define (IPC_[A-Z0-9_]+)[[:space:]]+(0x[0-9A-Fa-f]+|[0-9]+)u?[[:space:]]*$$/\1 = \2/p' \
		kernel/ipc/ipc_layout.h >> $@.tmp
	mv $@.tmp $@

$(IPC_CHANNEL_TEST_DIR)/channel_test.rel: tests/target/ipc_channel/channel_test.asm \
		$(IPC_CHANNEL_TEST_INC)
	@mkdir -p $(IPC_CHANNEL_TEST_DIR)
	$(SDASZ80) -plosgff $(KOS_ASFLAGS) -I$(IPC_CHANNEL_TEST_DIR) -o $@ $<

define IPC_CHANNEL_TEST_RULE
$(IPC_CHANNEL_TEST_DIR)/$(subst /,_,$(basename $(1))).rel: $(1) $(IPC_CHANNEL_TEST_INC)
	@mkdir -p $(IPC_CHANNEL_TEST_DIR)
	$(SDASZ80) -plosgff $(KOS_ASFLAGS) -I$(SYSTEM_DIR) -I$(IPC_CHANNEL_TEST_DIR) -o $$@ $$<
endef
$(foreach src,$(IPC_CHANNEL_TEST_KERNEL),$(eval $(call IPC_CHANNEL_TEST_RULE,$(src))))

$(IPC_CHANNEL_TEST_DIR)/ipc_channel_test.ihx: $(IPC_CHANNEL_TEST_RELS)
	$(SDLDZ80) -m -w -i $@ $(IPC_CHANNEL_TEST_LINK) $(IPC_CHANNEL_TEST_RELS)

ipc-channel-selftest: ipc-channel-image $(SIM_CORE_LIB)
	$(PYTHON) -m unittest tests.test_ipc_channel_sim -v

# Zephyr-80 processes image (test-only, ): the nucleus's
# page allocator, page copy, view operations, launch gate, process lifecycle,
# page loader and extended-memory family built for (C with
# the platform include roots), with the transitions
# image's kernel sources, around a bootstrap, a C syscall dispatcher and
# one program (tests/test_processes.py).  The image is the whole
# 512 KiB flash.

PROCESS_TEST_DIR := build-process-test
PROCESS_TEST_CFLAGS := -mz80 -c --nostdinc --Werror $(KOS_SDCC_OPT) \
	-DKOS_TARGET_TEST_BUILD=1 -I . $(KOS_PLATFORM_CFLAGS)
PROCESS_TEST_ASM := tests/target/process_fixture/process_test.asm \
	$(filter-out kernel/irq/code_end.asm,$(TRANSITIONS_TEST_KERNEL)) \
	kernel/process/launch.asm \
	kernel/memory/page_copy.asm kernel/runtime/sdcc_helpers.asm
PROCESS_TEST_C := tests/target/process_fixture/process_test_kernel.c \
	kernel/memory/pages.c kernel/memory/pages_init.c kernel/memory/view.c \
	kernel/process/process.c kernel/process/exec.c kernel/syscall/xmem.c \
	kernel/event/event_syscall.c kernel/event/event_return.c kernel/event/event.c \
	kernel/syscall/process_state.c kernel/vfs/handles.c kernel/vfs/path.c
PROCESS_TEST_H := $(wildcard abi/kos/*.h kernel/include/*.h kernel/event/*.h \
	kernel/memory/*.h kernel/syscall/*.h formats/include/*.h \
	platform/zephyr80/*/*.h)
PROCESS_TEST_REL = $(PROCESS_TEST_DIR)/$(subst /,_,$(basename $(1))).rel
PROCESS_TEST_RELS := $(foreach src,$(PROCESS_TEST_ASM) $(PROCESS_TEST_C) \
	kernel/irq/code_end.asm,$(call PROCESS_TEST_REL,$(src)))
PROCESS_TEST_XMEM_SEG := --codeseg PROC_TEST_XMEM --dataseg PROC_TEST_META
PROCESS_TEST_LINK := -b _CODE=0x2000 -b _IRQ_BOOT=0x9F00 -b _DATA=0xEF30 -b _PROG=0x0100 \
	-b _PROC_TEST_XMEM=0x16000 -b _PROC_TEST_META=0xC000 -b _PROC_TEST_POLICY=0x6000 -b _PROC_TEST_NAMES=0x9ba0 -b _BOOT=0x1000 -b _COMMON=0xE000

process_test: $(PROCESS_TEST_DIR)/process_test.bin $(SIM_CORE_LIB)
	@echo "process_test image: $(PROCESS_TEST_DIR)/process_test.bin"

define PROCESS_TEST_ASM_RULE
$(call PROCESS_TEST_REL,$(1)): $(1) $(TRANSITIONS_TEST_INC) kernel/runtime/fastcopy.inc
	@mkdir -p $(PROCESS_TEST_DIR)
	$(SDASZ80) -plosgff $(TRANSITIONS_TEST_ASFLAGS) -o $$@ $$<
endef
$(foreach src,$(PROCESS_TEST_ASM) kernel/irq/code_end.asm,$(eval $(call PROCESS_TEST_ASM_RULE,$(src))))

define PROCESS_TEST_C_RULE
$(call PROCESS_TEST_REL,$(1)): $(1) $(PROCESS_TEST_H) Makefile
	@mkdir -p $(PROCESS_TEST_DIR)
	$(SDCC) $(PROCESS_TEST_CFLAGS) $(if $(filter kernel/syscall/xmem.c,$(1)),$(PROCESS_TEST_XMEM_SEG)) $(if $(filter kernel/syscall/process_state.c kernel/vfs/path.c kernel/vfs/handles.c,$(1)),--codeseg PROC_TEST_POLICY) $(if $(filter kernel/syscall/process_state.c kernel/vfs/handles.c,$(1)),--dataseg PROC_TEST_NAMES) -o $$@ $$<
endef
$(foreach src,$(PROCESS_TEST_C),$(eval $(call PROCESS_TEST_C_RULE,$(src))))

$(PROCESS_TEST_DIR)/process_test.bin: $(PROCESS_TEST_RELS) Makefile \
		tests/target/process_fixture/check_layout.py tools/ihx.py tools/mapcheck.py
	$(SDLDZ80) -m -w -i $(PROCESS_TEST_DIR)/process_test.ihx $(PROCESS_TEST_LINK) \
		$(PROCESS_TEST_RELS)
	$(PYTHON) tests/target/process_fixture/check_layout.py $(PROCESS_TEST_DIR)/process_test
	makebin -s 524288 $(PROCESS_TEST_DIR)/process_test.ihx $@

# The transitions image's executable-zone pair (test-only, ,
# built by `make transitions_test`): the transitions image's kernel sources, the
# event core and the production view and activation operations
# (kernel/memory/view_ops.asm) included, and zone state
# (kernel/memory/view.c), around a bootstrap and a stub dispatcher
# (tests/target/transitions/exec/xp_kernel.asm), and a separately linked program
# with the SDK's veneer engine and banked-call adapter
# (user/sdk/src/vcall.asm, bcall.asm): its permanent code at 0100h, its
# data at 1800h, and three CODE overlays linked at their zone bases in
# their own record streams (tagged 1xxxxh-3xxxxh; tests/test_transitions.py
# places them in SRAM).  SDCC takes a __banked definition's bank (b_<fn>)
# from the trailing digits of its code segment's name, so segment n's area
# is _XSEG<n>.  proof.py writes build-transitions-test/exec/proof.json: the
# measurements, the byte ledger and the source hashes.

EXEC_TEST_DIR := $(TRANSITIONS_TEST_DIR)/exec
EXEC_TEST_SRC := tests/target/transitions/exec
EXEC_TEST_KASM := $(EXEC_TEST_SRC)/xp_kernel.asm \
	$(TRANSITIONS_TEST_KERNEL) \
	kernel/runtime/sdcc_helpers.asm
EXEC_TEST_KC := kernel/memory/view.c
EXEC_TEST_PASM := $(EXEC_TEST_SRC)/xp_prog.asm $(EXEC_TEST_SRC)/xp_veneers.asm \
	user/sdk/src/vcall.asm user/sdk/src/bcall.asm
EXEC_TEST_PC := $(EXEC_TEST_SRC)/xp_main.c $(EXEC_TEST_SRC)/xp_ova.c \
	$(EXEC_TEST_SRC)/xp_ovb.c $(EXEC_TEST_SRC)/xp_ovc.c
EXEC_TEST_CFLAGS := -mz80 -c --nostdinc --Werror -I $(EXEC_TEST_SRC)
EXEC_TEST_SEG.xp_ova := --codeseg XSEG1
EXEC_TEST_SEG.xp_ovb := --codeseg XSEG2
EXEC_TEST_SEG.xp_ovc := --codeseg XSEG3
EXEC_TEST_REL = $(EXEC_TEST_DIR)/$(1)/$(subst /,_,$(basename $(2))).rel
EXEC_TEST_KRELS := $(foreach src,$(filter-out kernel/irq/code_end.asm,$(EXEC_TEST_KASM)) \
	$(EXEC_TEST_KC) kernel/irq/code_end.asm,$(call EXEC_TEST_REL,kernel,$(src)))
EXEC_TEST_PRELS := $(foreach src,$(EXEC_TEST_PASM) $(EXEC_TEST_PC),$(call EXEC_TEST_REL,prog,$(src)))
EXEC_TEST_KLINK := -b _CODE=0x2000 -b _DATA=0x4000 -b _COMMON=0xE000
EXEC_TEST_PLINK := -b _CODE=0x0100 -b _DATA=0x1800 -b _XSEG1=0x18000 \
	-b _XSEG2=0x28000 -b _XSEG3=0x36000

$(EXEC_TEST_DIR)/proof.json: $(EXEC_TEST_DIR)/xp_kernel.bin \
		$(EXEC_TEST_DIR)/xp_prog.ihx $(EXEC_TEST_SRC)/proof.py \
		$(EXEC_TEST_SRC)/xpsim.py $(SIM_CORE_LIB)
	$(PYTHON) $(EXEC_TEST_SRC)/proof.py $(EXEC_TEST_DIR)

define EXEC_TEST_KASM_RULE
$(call EXEC_TEST_REL,kernel,$(1)): $(1) $(TRANSITIONS_TEST_INC) kernel/runtime/fastcopy.inc
	@mkdir -p $(EXEC_TEST_DIR)/kernel
	$(SDASZ80) -plosgff $(TRANSITIONS_TEST_ASFLAGS) -o $$@ $$<
endef
$(foreach src,$(EXEC_TEST_KASM),$(eval $(call EXEC_TEST_KASM_RULE,$(src))))

define EXEC_TEST_KC_RULE
$(call EXEC_TEST_REL,kernel,$(1)): $(1) $(PROCESS_TEST_H)
	@mkdir -p $(EXEC_TEST_DIR)/kernel
	$(SDCC) $(filter-out -DKOS_TARGET_TEST_BUILD=1,$(PROCESS_TEST_CFLAGS)) -o $$@ $$<
endef
$(foreach src,$(EXEC_TEST_KC),$(eval $(call EXEC_TEST_KC_RULE,$(src))))

define EXEC_TEST_PASM_RULE
$(call EXEC_TEST_REL,prog,$(1)): $(1)
	@mkdir -p $(EXEC_TEST_DIR)/prog
	$(SDASZ80) -plosgff -Iabi -o $$@ $$<
endef
$(foreach src,$(EXEC_TEST_PASM),$(eval $(call EXEC_TEST_PASM_RULE,$(src))))

define EXEC_TEST_PC_RULE
$(call EXEC_TEST_REL,prog,$(1)): $(1) $(EXEC_TEST_SRC)/xp.h
	@mkdir -p $(EXEC_TEST_DIR)/prog
	$(SDCC) $(EXEC_TEST_CFLAGS) $(EXEC_TEST_SEG.$(notdir $(basename $(1)))) -o $$@ $$<
endef
$(foreach src,$(EXEC_TEST_PC),$(eval $(call EXEC_TEST_PC_RULE,$(src))))

$(EXEC_TEST_DIR)/xp_kernel.bin: $(EXEC_TEST_KRELS)
	$(SDLDZ80) -m -w -u -i $(EXEC_TEST_DIR)/xp_kernel.ihx $(EXEC_TEST_KLINK) \
		$(EXEC_TEST_KRELS)
	makebin -s 524288 $(EXEC_TEST_DIR)/xp_kernel.ihx $@

$(EXEC_TEST_DIR)/xp_prog.ihx: $(EXEC_TEST_PRELS)
	$(SDLDZ80) -m -w -u -i $@ $(EXEC_TEST_PLINK) $(EXEC_TEST_PRELS)

# The placement receipt is a prerequisite for the packed system image.
SYSTEM_IMAGE := $(SYSTEM_DIR)/konaos$(PK_SUFFIX).bin
SYSTEM_LINK_NAME := konaos

# The image and the builds of the programs tests/test_programs.py
# and tests/test_personality.py run from the card (the SDK demo, the
# process and EXE v2 outcome programs, the placement probe, the
# personality probe, the large-object probe and the data-zone probes).
SYSTEM_PROGRAMS := $(addprefix $(EXE_USER_ROOT)/,hello.exe exetest.exe \
	exe2probe.exe exe2seg.exe exe2big.exe persona.exe \
	xobject.exe xzone.exe zview.exe zaccept.exe ezaccept.exe ezlow.exe wild.exe \
	ezdyn.exe kresload.exe)

image: $(SYSTEM_IMAGE) $(SYSTEM_PROGRAMS) $(SIM_CORE_LIB)
	@echo "image: $(SYSTEM_IMAGE)"

# The production system's boot setting (tools/systemgen.py).
$(SYSTEM_DIR)/boot_program.h: $(BOOT_PROGRAM_H)
	@mkdir -p $(SYSTEM_DIR)
	cp $< $@

# What the boot loader shows for the image: the commit, with + for changes.
IMAGE_LABEL := $(shell git describe --always --dirty=+ --exclude='*' 2>/dev/null)
# A new commit alone also makes a new image.
.PHONY: image-label
$(SYSTEM_DIR)/image.label: image-label
	@mkdir -p $(@D)
	@echo '$(IMAGE_LABEL)' | cmp -s - $@ || echo '$(IMAGE_LABEL)' > $@

$(SYSTEM_IMAGE): $(SYSTEM_DIR)/konaos.checked.json $(BUILD)/recovery.romfs $(SYSTEM_DIR)/image.label \
		tools/pack_image.py tools/romfspack.py platform/zephyr80/private/memory.inc
	$(PYTHON) tools/pack_image.py $(SYSTEM_DIR)/konaos.ihx $(SYSTEM_DIR)/konaos.map \
		$(BUILD)/recovery.romfs $@ platform/zephyr80/private/memory.inc $(SYSTEM_DIR)/konaos.checked.json \
		$(if $(filter console-serial-missing,$(SYSTEM)),--test-omit-sio) \
		--label "$(IMAGE_LABEL)"

# --- the boot loader ---------------------------------------------------------
# One flash page, independent of KonaOS (docs/loader.md). flash-image makes
# the contents of a whole chip: the loader and the KonaOS image behind it.

LOADER_DIR := build/loader

$(LOADER_DIR)/loader.bin: boot/loader.asm platform/zephyr80/public/hardware.inc \
		platform/zephyr80/private/memory.inc
	@mkdir -p $(LOADER_DIR)
	$(SDASZ80) -plosgff -Iplatform/zephyr80/public -Iplatform/zephyr80/private \
		-o $(LOADER_DIR)/loader.rel boot/loader.asm
	$(SDLDZ80) -m -w -u -i $(LOADER_DIR)/loader.ihx $(LOADER_DIR)/loader.rel
	makebin -s 8192 $(LOADER_DIR)/loader.ihx $@

loader: $(LOADER_DIR)/loader.bin

flash-image: $(SYSTEM_DIR)/konaos-flash.bin

$(SYSTEM_DIR)/konaos-flash.bin: $(LOADER_DIR)/loader.bin $(SYSTEM_IMAGE) tools/flashimage.py
	$(PYTHON) tools/flashimage.py $(LOADER_DIR)/loader.bin $(SYSTEM_IMAGE:.bin=.img) $@

.PHONY: loader flash-image

# --- physical-hardware serial smoke checks ----------------------------------
# Requires the board connected at 115200 8N1 on SIO0/B and the matching image
# programmed.  Pass SERIAL_PORT=/dev/ttyUSB0 (or export KOS_SERIAL_PORT).
#
# Each smoke mode checks ONE specific image, and the production image and the
# acceptance images have different serial transcripts.  Build the image for
# the mode, flash it, then run the mode:
#
#   mode                          image to flash                              build with
#   smoke-hardware                build/konaos.bin                          make
#   smoke-hardware-hwtest         build-validation/konaos.bin               make validation-image
#   smoke-hardware-subsystem      build-subsys-selftest/konaos-subsys-selftest.bin
#                                                                             make subsystem-selftest
#   smoke-hardware-process        build-process-selftest/konaos-process-selftest.bin
#                                                                             make process-selftest
#   smoke-hardware-exe2           build-exe2-selftest/konaos-exe2-selftest.bin
#                                                                             make exe2-selftest
#   smoke-hardware-console-serial      build-console-serial-selftest/konaos-console-serial-selftest.bin  make console-serial-selftest
#   smoke-hardware-fs             build-fs-selftest/konaos-fs-selftest.bin  make fs-selftest
#   smoke-hardware-shell          build-console-serial-selftest/konaos-console-serial-selftest.bin  make console-serial-selftest
#
# `smoke-hardware-hwtest` drives the validation image's feature exerciser:
# the tool types `hwtest` at the shell over this lane (the typed bytes reach
# the console through the MCU) and reads the stage lines and the verdict,
# run once with a card and once without.
#
# `smoke-hardware-shell` drives the whole session on the serial production
# image: the prompt, `pwd`, `ls /system`, `hwtest` and `exit` with the
# launcher's relaunch line and the prompt that follows it.
#
# `make hardware-images` builds every image the smoke modes need.  The
# images wait for the tool's host-sync sequence, so start the smoke tool and
# press RESET (the tool re-sends the sequence while the banner is pending).
# Each target below prints the exact image and sha256 to flash and fails with
# the build command when that image is missing.

# $(1) = image path, $(2) = target that builds it.
define smoke_preflight
if [ ! -f "$(1)" ]; then echo "smoke: $(1) is missing - build it first: make $(2)"; exit 1; fi; printf 'smoke: image to flash: %s\n       sha256: %s\n' "$(1)" "$$(sha256sum '$(1)' | cut -d' ' -f1)"
endef

hardware-images: all validation-image serial-image \
		console-serial-selftest \
		fs-selftest xmem-selftest
	@echo "hardware-images: every smoke image is built under build*/"

smoke-hardware:
	@$(call smoke_preflight,build/konaos.bin,all)
	$(PYTHON) tools/serial_smoke.py --mode normal --port $(or $(SERIAL_PORT),$(KOS_SERIAL_PORT))

smoke-hardware-hwtest:
	@$(call smoke_preflight,build-validation/konaos.bin,validation-image)
	$(PYTHON) tools/serial_smoke.py --mode hwtest --port $(or $(SERIAL_PORT),$(KOS_SERIAL_PORT))

# Console mode: the console-serial variant, whose whole dynamic console
# is this serial lane.  The host sync is sent while the banner is
# pending, as for the other console smoke modes.

smoke-hardware-console-serial:
	@$(call smoke_preflight,build-console-serial-selftest/konaos-console-serial-selftest.bin,console-serial-selftest)
	$(PYTHON) tools/serial_smoke.py --mode console-serial --port $(or $(SERIAL_PORT),$(KOS_SERIAL_PORT))

smoke-hardware-fs:
	@$(call smoke_preflight,build-fs-selftest/konaos-fs-selftest.bin,fs-selftest)
	$(PYTHON) tools/serial_smoke.py --mode fs --port $(or $(SERIAL_PORT),$(KOS_SERIAL_PORT))

smoke-hardware-shell:
	@$(call smoke_preflight,build-console-serial-selftest/konaos-console-serial-selftest.bin,console-serial-selftest)
	$(PYTHON) tools/serial_smoke.py --mode shell --port $(or $(SERIAL_PORT),$(KOS_SERIAL_PORT))

endif # ordinary build graph (not documentation-only)
