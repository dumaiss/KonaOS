KOS_SDK_ROOT := $(abspath ../../build/sys/kos-sdk-0.3.0)
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,session,.,session.c,STACK=512,LIBS=gfx))
$(eval $(call exe_program,input,.,input.c,STACK=512,LIBS=gfx))
$(eval $(call exe_program,bank,.,bank.c caller.c,STACK=512,LIBS=gfx,ZONES=exec=3+3/code,OVERLAYS=caller@exec:term@exec,PLACE=caller.c=caller,PRIVATE=caller.c))
term := $(foreach m,terminal session,libcon.lib($(m).rel)) $(foreach m,gfx_console gfx gfx_mode gfx_font v9958_gfx v9958_io gfx_cmd gfx_emit,libgfx.lib($(m).rel))
bank_PRIVATE += $(term)
bank_PINS += $(addsuffix =term,$(term))
$(eval $(call exe_program,checks,.,checks.c,STACK=512,LIBS=tui))
