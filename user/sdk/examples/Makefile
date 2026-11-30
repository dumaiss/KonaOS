# KonaOS SDK examples.
#
# Build with `make` where this directory sits next to the unpacked SDK
# (KOS_SDK_ROOT names the SDK): every example is one exe_program line
# from the SDK's mk/kos.mk, and the packed programs land in
# build/user/<name>.exe.  The same sources are built into the OS tree's
# helloworld demo image (user/helloworld/Makefile), so an example that
# breaks fails the normal `make check` run too.

KOS_SDK_ROOT ?= ..
include $(KOS_SDK_ROOT)/mk/kos.mk

$(eval $(call exe_program,hello,.,hello.c,STACK=256))

# The far-code example: fardemo_far.c is linked at 8000h, so the
# `__banked` entry is called as plain C through the SDK's trampoline - on
# Zephyr-80 compiled into `_FAR1` with its own bank, on Zephyr-80 Mk2 the
# CODE segment `far` of a CODE zone.
ifeq ($(KOS_BOARD),mk2)
$(eval $(call exe_program,fardemo,.,fardemo.c fardemo_far.c,STACK=256,\
	ZONES=exec=4+2/code,OVERLAYS=far@exec,PLACE=fardemo_far.c=far))
else
$(eval $(call exe_program,fardemo,.,fardemo.c,\
	FAR1=fardemo_far.c,STACK=256))
endif

$(eval $(call exe_program,files,.,files.c,STACK=256))

# TUI SDK examples: core screen/window/style/key use, the symbolic key
# report, the optional widget form, and the form driven by the mouse.
$(eval $(call exe_program,tui_demo,.,tui_demo.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_keys,.,tui_keys.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,tui_dialog,.,tui_dialog.c,STACK=512,\
	LIBS=tui_widgets:tui))
$(eval $(call exe_program,tui_mouse,.,tui_mouse.c,STACK=512,\
	LIBS=tui_widgets:tui))

# The graphics example: libgfx's pointer following the mouse.
$(eval $(call exe_program,gfx_mouse,.,gfx_mouse.c,STACK=256,LIBS=gfx))

# The far-data example: levels.c is compiled into the
# `_DATA1`/`_DATA1B` pair linked at 8000h as one mappable DATA segment and
# mapped by the program itself, while fardata_far.c is the container's
# FAR1 row - one window, used by the data first and the banked call after.
# On Zephyr-80 Mk2 levels.c is the bound DATA segment of the data zone
# `lv`, shown by a view, and fardata_far.c a CODE segment of `exec`.
ifeq ($(KOS_BOARD),mk2)
$(eval $(call exe_program,fardata,.,fardata.c levels.c fardata_far.c,\
	ZONES=exec=4+2/code:lv=2+1,OVERLAYS=far@exec,DATASEGS=levels@lv,\
	PLACE=levels.c=levels:fardata_far.c=far,STACK=256))
else
$(eval $(call exe_program,fardata,.,fardata.c,\
	DATA1=levels.c,\
	FAR1=fardata_far.c,\
	STACK=256))
endif

# `make` packs every program listed here; each declaration is a target of
# its own name too (`make fardemo`).
.DEFAULT_GOAL := all
all: hello fardemo files fardata tui_demo tui_keys tui_dialog tui_mouse \
	gfx_mouse
