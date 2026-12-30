# SNTrackerKos for KonaOS.  The SDK archive is the build input: replacing it
# automatically refreshes the private extracted copy before relinking.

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

clean:
	rm -rf build

test: bootstrap
	$(MAKE) --no-print-directory KOS_SDK_ROOT="$(abspath $(KOS_SDK_ROOT))" test

else

include $(KOS_SDK_ROOT)/mk/kos.mk

# Keep the event closure permanent. Drawing and terminal state share
# one activation. The low-level port operations remain permanently visible.
TERM_UNITS := $(foreach m,terminal session,libcon.lib($(m).rel)) \
	$(foreach m,gfx_console gfx gfx_mode gfx_font gfx_emit,libgfx.lib($(m).rel))
$(eval $(call exe_program,sntrack,.,sntracker.c tick.c,PERMANENT=tick.c,HEADROOM=768,ZONES=exec=4+2/code,OVERLAYS=ui@exec:term@exec,STACK=1024,LIBS=snd))
sntrack_PRIVATE += $(TERM_UNITS)
sntrack_PINS += $(addsuffix =term,$(TERM_UNITS)) libgfx.lib(gfx_cmd.rel)=term libgfx.lib(v9958_io.rel)=permanent libgfx.lib(v9958_gfx.rel)=permanent
# sntview's tick handler and libgfx's mode member stay in the program's
# bank (Zephyr-80 RESIDENT=, resident; Zephyr-80 PERMANENT=, permanent).
$(eval $(call exe_program,sntview,.,sntview.c sntview_tick.c ztrdoc.c view.c,ZONES=exec=4+2/code,OVERLAYS=display@exec:play@exec:work@exec,STACK=1024,LIBS=snd:gfx,PERMANENT=sntview_tick.c,PLACE=libgfx.lib(gfx_mode.rel)=permanent))
# Keep the complete span renderer in one segment. Shared atlas and mode
# operands stay visible to both it and the application drawing routines.
sntview_PRIVATE += libgfx.lib(gfx_font.rel)
# The console itself is only for messages before and after the pictures.
sntview_PINS += libcon.lib(terminal.rel)=work $(addsuffix =display,libcon.lib(session.rel) \
       $(foreach m,gfx_console gfx_font gfx_emit gfx_font4,libgfx.lib($(m).rel)))

.PHONY: all clean test
.DEFAULT_GOAL := all

all: sntrack sntview

test: sntrack sntview
	python3 -m unittest discover -s tests -p 'test_*.py' -v
	$(KOS_PYTHON) $(KOS_TOOLS)/exepack.py validate build/user/sntrack.exe
	$(KOS_PYTHON) $(KOS_TOOLS)/exepack.py validate build/user/sntview.exe

clean:
	rm -rf build

endif
