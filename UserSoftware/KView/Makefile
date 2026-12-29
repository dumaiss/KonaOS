# Consume the standalone SDK. Re-extract when the archive changes.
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
EXE_CFLAGS += --opt-code-size --max-allocs-per-node 50000
# The input loop and window primitives stay resident. Scene calls the
# glyph code synchronously. Both borrow permanent application data.
GLYPHS := gfx_font gfx_font4 gfx_emit gfx_atlas gfx_atlas_draw
APP_PARSER := kres_util kres_verify
PINS := scene.c=scene:launch.c=dialog:preview.c=package:libui.lib(ui_edit.rel)=fileui
PINS += $(foreach m,$(GLYPHS),PLACE=libgfx.lib($(m).rel)=glyphs)
# The KRES adapter's callback table and its targets stay permanent. Direct
# APP verification and idle previews share one CODE overlay. They run at
# different times and borrow only resident state.
PINS += PLACE=libapp.lib(container.rel)=package:libapp.lib(icon.rel)=package:libapp.lib(preview.rel)=package
# Menu code, cup and styles are borrowed synchronously. Menu descriptors
# and target state remain resident across calls and glyph activations.
PINS += PLACE=libui.lib(ui_menu.rel)=dialog
PINS += $(foreach m,$(APP_PARSER),PLACE=libkres.lib($(m).rel)=package)
# File turns carry only resident state between direct calls. Panel styles,
# paths and edited text remain mapped during glyph rendering.
PINS += PLACE=clients.c=clients:link.c=clients
PINS += PLACE=file_begin.c=fileui:file_draw.c=fileui:copy_turn.c=fileui:file_turn.c=fileui:files.c=fileui:directory.c=fileui:libgfx.lib(gfx_palette.rel)=fileui
$(eval $(call exe_program,kview,src,main.c directory.c scene.c launch.c preview.c files.c file_turn.c file_begin.c file_draw.c copy.c copy_turn.c clients.c link.c,STACK=1280,LIBS=ui:gfx:app:kres,\
    ZONES=paint=5+1/code,OVERLAYS=scene@paint:glyphs@paint:dialog@paint:package@paint:fileui@paint:clients@paint,PLACE=$(PINS)))
$(kview_OBJDIR)/main.rel $(kview_OBJDIR)/scene.rel $(kview_OBJDIR)/launch.rel $(kview_OBJDIR)/preview.rel: $(KOS_BUILD)/.sdk src/scene.h src/launch.h
$(addprefix $(kview_OBJDIR)/,main.rel files.rel file_turn.rel file_begin.rel file_draw.rel copy.rel copy_turn.rel): $(KOS_BUILD)/.sdk src/scene.h src/launch.h src/files.h
$(addprefix $(kview_OBJDIR)/,main.rel scene.rel launch.rel clients.rel link.rel directory.rel): $(KOS_BUILD)/.sdk src/scene.h src/launch.h src/clients.h src/link.h
all: kview
endif
