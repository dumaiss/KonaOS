# KonaCommander for KonaOS.  The first build unpacks the standalone SDK from
# the sibling ZephyrOS checkout and then re-enters this makefile.

include ../sdk.mk
KOS_SDK_HASH := $(shell sha256sum "$(KOS_SDK_ARCHIVE)" 2>/dev/null | cut -c1-64)
KOS_SDK_STORED_HASH := $(shell sed -n '1p' build/.kos-sdk-sha256 2>/dev/null)
KOS_SDK_READY := $(and $(wildcard $(KOS_SDK_ROOT)/mk/kos.mk),$(filter $(KOS_SDK_HASH),$(KOS_SDK_STORED_HASH)))

ifeq ($(KOS_SDK_READY),)

.PHONY: all bootstrap clean test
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

# KonaCommander is large enough that size-oriented SDCC allocation is part of
# its build contract. Its 896-byte stack preserves substantial headroom while
# leaving the fixed application window room for libtui's render transaction.
EXE_CFLAGS += --opt-code-size --max-allocs-per-node 50000

# Keep the logical input path permanently visible.
# UI, remote protocol and private presentation share a CODE window.
KC_PIN_RESIDENT := libtui.lib(tui_mouse.rel)=permanent:libtui.lib(tui_key.rel)=permanent:libkos.lib(key.rel)=permanent
KC_PIN_FAR := kc_ui.c=ui:kc_remote.c=cold:kc_protocol.c=cold:kc_serial.c=cold:libkos.lib(itoa.rel)=cold:libkos.lib(ltoa.rel)=cold:libkos.lib(ultoa.rel)=cold
# The frame buffers of kc_serial.c are used only there and by kc_protocol.c.
KC_ZONES := ZONES=exec=3+3/code
KC_OVERLAYS := OVERLAYS=ui@exec:cold@exec:term@exec
KC_PLACE := PLACE=$(KC_PIN_RESIDENT):$(KC_PIN_FAR)

$(eval $(call exe_program,kc,src,main.c kc_protocol.c kc_serial.c kc_remote.c kc_ui.c,HEADROOM=768,STACK=896,LIBS=tui_widgets:tui,PRIVATE=kc_serial.c,$(KC_PLACE),$(KC_ZONES),$(KC_OVERLAYS)))

KC_TERM := $(foreach m,terminal session,libcon.lib($(m).rel)) $(foreach m,gfx_console gfx gfx_mode gfx_font v9958_gfx v9958_io gfx_cmd gfx_emit,libgfx.lib($(m).rel))
kc_PRIVATE += $(KC_TERM)
kc_PINS += $(addsuffix =term,$(KC_TERM))

.PHONY: all clean test
.DEFAULT_GOAL := all

all: kc

test: kc
	mkdir -p build/tests
	$(CC) -std=c99 -Wall -Wextra -Werror -Isrc \
		tests/test_protocol.c src/kc_protocol.c -o build/tests/test_protocol
	build/tests/test_protocol
	python3 -m unittest -v tests/test_host.py
	python3 -m unittest -v tests/test_project.py
	python3 -m unittest -v tests/test_ui_sim.py

clean:
	rm -rf build

endif

