# KView, the desktop. The file browser is ../KFiles.
include ../sdk.mk
KOS_BUILD ?= build
.DEFAULT_GOAL := all
.PHONY: all clean
clean:
	rm -rf build

ifeq ($(KVIEW_SDK_READY),)
all: $(KOS_BUILD)/.sdk
	$(MAKE) --no-print-directory KVIEW_SDK_READY=1 all

$(KOS_BUILD)/.sdk: $(KOS_SDK_ARCHIVE) Makefile ../sdk.mk
	mkdir -p "$(KOS_BUILD)"
	tar -xzf "$<" -C "$(KOS_BUILD)"
	touch $@
else
include $(KOS_SDK_ROOT)/mk/kos.mk
EXE_CFLAGS += --opt-code-size --max-allocs-per-node $$(ALLOCS)
ALLOCS := 50000
# The loop, the pages and clipped drawing stay resident. Everything they
# call lies in one window of code: a window or widget is drawn through the
# letters of libgfx, which borrow text from the page that is mapped.
SOURCES := main.c start.c act.c pages.c draw.c link.c scene.c windows.c menu.c place.c more.c looks.c cells.c echo.c line.c item.c thumb.c field.c waits.c use.c widgets.c lists.c check.c update.c input.c clients.c launch.c programs.c wait.c terminal.c copy.c bits.asm
PINS := act.c=package:scene.c=frames:widgets.c=widgets:looks.c=widgets:more.c=input:use.c=frames:lists.c=lists:check.c=lists:windows.c=frames:menu.c=menu:input.c=input:clients.c=clients:wait.c=glyphs:programs.c=glyphs:echo.c=lists:line.c=menu:item.c=widgets:thumb.c=widgets:field.c=package:waits.c=clients
PINS += PLACE=link.c=clients:launch.c=package:terminal.c=package:start.c=package:copy.c=package:bits.asm=package
PINS += $(foreach m,gfx_font gfx_font4 gfx_emit gfx_atlas gfx_atlas_draw,PLACE=libgfx.lib($(m).rel)=glyphs)
PINS += PLACE=libui.lib(ui_key.rel)=input
# Only for the start of a session.
PINS += PLACE=libgfx.lib(v9958_gfx.rel)=clients
PINS += $(foreach m,gfx_upload gfx_origin gfx_mode,PLACE=libgfx.lib($(m).rel)=frames)
PINS += PLACE=libgfx.lib(gfx_palette.rel)=clients
$(eval $(call exe_program,kview,src,$(SOURCES),STACK=1024,LIBS=ui:gfx,\
    ZONES=paint=5+1/code:page=4+1/data,OVERLAYS=widgets@paint:lists@paint:menu@paint:input@paint:frames@paint:clients@paint:glyphs@paint:package@paint,PLACE=$(PINS)))
$(addprefix $(kview_OBJDIR)/,$(patsubst %.c,%.rel,$(filter %.c,$(SOURCES)))): $(KOS_BUILD)/.sdk src/desk.h src/widgets.h src/link.h src/act.h
# These must be smaller. It takes the compiler several times as long.
$(addprefix $(kview_OBJDIR)/,lists.rel check.rel echo.rel widgets.rel draw.rel place.rel thumb.rel menu.rel): ALLOCS := 300000
all: kview
endif
