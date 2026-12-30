# KonaOS SDK examples.
#
# Build with `make` where this directory sits next to the unpacked SDK
# (KOS_SDK_ROOT names the SDK): every example is one exe_program line
# from the SDK's mk/kos.mk, and the packed programs land in
# build/user/<name>.exe. The SDK package tests build these examples
# outside the OS tree.

KOS_SDK_ROOT ?= ..
include $(KOS_SDK_ROOT)/mk/kos.mk

$(eval $(call exe_program,hello,.,hello.c,STACK=256))

# The far-code example: fardemo_far.c is the CODE segment `far` in the
# CODE zone `exec`, linked at 8000h. Its `__banked` entry is called as
# plain C through the SDK's trampoline.
$(eval $(call exe_program,fardemo,.,fardemo.c fardemo_far.c,STACK=256,\
	ZONES=exec=4+2/code,OVERLAYS=far@exec,PLACE=fardemo_far.c=far))

$(eval $(call exe_program,files,.,files.c,STACK=256))

# TUI SDK examples: core screen/window/style/key use, the symbolic key
# report, menus, the optional widget form, and the form driven by the mouse.
$(eval $(call exe_program,tui_demo,.,tui_demo.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_keys,.,tui_keys.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_menu,.,tui_menu.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_dialog,.,tui_dialog.c,STACK=512,\
	LIBS=tui_widgets:tui))
$(eval $(call exe_program,tui_mouse,.,tui_mouse.c,STACK=512,\
	LIBS=tui_widgets:tui))

# The graphics example: libgfx's pointer following the mouse.
$(eval $(call exe_program,gfx_mouse,.,gfx_mouse.c,STACK=256,LIBS=gfx))

# Keyboard-only graphical menus using the same tracker as mouse clients.
$(eval $(call exe_program,ui_menu,.,ui_menu.c,STACK=512,LIBS=ui:gfx))

# Two windows on the KView desktop. The page zone is for the library.
$(eval $(call exe_program,notes,.,notes.c,STACK=256,ZONES=page=4+1/data))

# All widgets of the desktop, packed as an APP of type kview.
$(eval $(call exe_program,gallery,.,gallery.c controls.c editor.c,STACK=512,ZONES=page=4+1/data))

# The far-data example: levels.c is the bound DATA segment in the data
# zone `lv`, shown by a view. fardata_far.c is a separate CODE segment
# in the CODE zone `exec`.
$(eval $(call exe_program,fardata,.,fardata.c levels.c fardata_far.c,\
	ZONES=exec=4+2/code:lv=2+1,OVERLAYS=far@exec,DATASEGS=levels@lv,\
	PLACE=levels.c=levels:fardata_far.c=far,STACK=256))

# `make` packs every program listed here; each declaration is a target of
# its own name too (`make fardemo`).
.DEFAULT_GOAL := all
all: hello fardemo files fardata tui_demo tui_keys tui_dialog tui_mouse tui_menu \
	gfx_mouse ui_menu notes gallery

# Sound examples retain caller buffers/readers while timer callbacks tick.
SND_TERM := $(foreach m,terminal session,libcon.lib($(m).rel)) \
	$(foreach m,gfx_console gfx gfx_mode gfx_font gfx_emit,libgfx.lib($(m).rel))
define snd_program
$(call exe_program,$(1),.,$(1).c snd-example.c,STACK=512,LIBS=$(2),\
	PERMANENT=snd-example.c,HEADROOM=512,ZONES=exec=4+2/code,OVERLAYS=work@exec:term@exec)
$(1)_PRIVATE += $$(SND_TERM)
$(1)_PINS += $$(addsuffix =term,$$(SND_TERM)) libgfx.lib(gfx_cmd.rel)=term \
	libgfx.lib(v9958_io.rel)=permanent libgfx.lib(v9958_gfx.rel)=permanent
endef
$(eval $(call snd_program,snd-notes,snd))
$(eval $(call snd_program,snd-ztr-file,snd))
$(eval $(call snd_program,snd-ztr-kres,snd:kres))
# Keep catalog helpers beside kres_read in the work overlay. Automatic
# permanent fill can otherwise consume the example's 512-byte reserve.
snd-ztr-kres_PINS += libkres.lib(kres_entry.rel)=work
$(eval $(call snd_program,snd-zvg,snd))
all: snd-notes snd-ztr-file snd-ztr-kres snd-zvg

.PHONY: snd-assets
snd-assets:
	mkdir -p build/snd
	python3 $(KOS_SDK_ROOT)/tools/snd/csmc.py snd-assets/RunawayCircuit.csm build/snd/RunawayCircuit.ztr
	python3 $(KOS_SDK_ROOT)/tools/snd/fur2ztr.py snd-assets/night-market.txt build/snd/night-market.ztr

# Signal Run exercises the package loader and reads its own two resources.
$(eval $(call exe_program,signal,app,signal.c,STACK=512,LIBS=app:kres:gfx))
.PHONY: app
app: $(KOS_BUILD)/SIGNAL.APP $(KOS_BUILD)/GALLERY.APP

$(KOS_BUILD)/SIGNAL.APP: $(EXE_USER_ROOT)/signal.exe app/icon.txt \
		app/resources/ARENA.TXT app/resources/NOTES.TXT \
		$(KOS_TOOLS)/apppack.py $(KOS_TOOLS)/kres $(KOS_TOOLS)/exepack.py
	$(KOS_PYTHON) $(KOS_TOOLS)/apppack.py $< $@ --name "Signal Run" --version "1.0" \
		--author "KonaOS SDK" --description "Collect the beacons and make it to the exit." \
		--icons app/icon.txt --resources app/resources

$(KOS_BUILD)/GALLERY.APP: $(EXE_USER_ROOT)/gallery.exe $(KOS_TOOLS)/apppack.py $(KOS_TOOLS)/kres \
		$(KOS_TOOLS)/exepack.py
	$(KOS_PYTHON) $(KOS_TOOLS)/apppack.py $< $@ --name "Widget Gallery" --type kview \
		--version "1.0" --author "KonaOS SDK" --description "Every widget of the KView desktop."

all: app
