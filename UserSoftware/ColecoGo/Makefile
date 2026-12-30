# ColecoGo for KonaOS.  The first build unpacks the standalone SDK supplied
# with ZephyrOS, then re-enters this makefile with the SDK available.

include ../sdk.mk

KOS_SDK_HASH := $(shell sha256sum "$(KOS_SDK_ARCHIVE)" 2>/dev/null | cut -c1-64)
KOS_SDK_STORED_HASH := $(shell sed -n '1p' build/.kos-sdk-sha256 2>/dev/null)
KOS_SDK_READY := $(and $(wildcard $(KOS_SDK_ROOT)/mk/kos.mk),$(filter $(KOS_SDK_HASH),$(KOS_SDK_STORED_HASH)))

ifeq ($(KOS_SDK_READY),)

.PHONY: all bootstrap test clean
.DEFAULT_GOAL := all

all: bootstrap

bootstrap:
	@test -f "$(KOS_SDK_ARCHIVE)" || { \
		echo "missing KonaOS SDK: $(KOS_SDK_ARCHIVE)"; exit 1; \
	}
	mkdir -p build
	rm -rf "$(KOS_SDK_ROOT)"
	tar -xzf "$(KOS_SDK_ARCHIVE)" -C build
	@touch "$(KOS_SDK_ROOT)"/lib/*
	@printf '%s\n' "$(KOS_SDK_HASH)" > build/.kos-sdk-sha256
	$(MAKE) --no-print-directory KOS_SDK_ROOT="$(abspath $(KOS_SDK_ROOT))" all

test: bootstrap
	$(MAKE) --no-print-directory KOS_SDK_ROOT="$(abspath $(KOS_SDK_ROOT))" test

clean:
	rm -rf build

else

include $(KOS_SDK_ROOT)/mk/kos.mk

# The 32 KiB cartridge and private terminal occupy disjoint activations
# of one four-page CODE zone. Scanner, BIOS work area and stack stay home.
COLECO_TERM := $(foreach m,terminal session,libcon.lib($(m).rel)) $(foreach m,gfx_console gfx gfx_mode gfx_font v9958_gfx v9958_io gfx_cmd gfx_emit,libgfx.lib($(m).rel))

$(eval $(call exe_program,colecogo,.,colecogo.c video.asm cart.c,\
	DISPLAY=full,STACK=512,STACK_TOP=0x6000,INCLUDES=$(KOS_SDK_ROOT)/include/kos,\
	ZONES=exec=3+4/code,OVERLAYS=term@exec,DATASEGS=cart@exec,\
	PLACE=cart.c=cart:colecogo.c=permanent))
colecogo_PRIVATE += $(COLECO_TERM)
colecogo_PINS += $(addsuffix =term,$(COLECO_TERM))

.PHONY: all test clean
.DEFAULT_GOAL := all

all: colecogo

test: colecogo
	python3 -m unittest discover -s tests -v

clean:
	rm -rf build

endif
