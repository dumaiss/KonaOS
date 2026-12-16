KOS_SDK_ROOT ?= ../kos-sdk-0.2.0
include $(KOS_SDK_ROOT)/mk/kos.mk

$(eval $(call exe_program,calltag,.,calltag.c,STACK=256))
$(eval $(call exe_program,nibbles,.,nibbles.c sample.c,STACK=512))
$(eval $(call exe_program,swatch,.,swatch.c sample.c,STACK=512,LIBS=gfx))
$(eval $(call exe_program,ledger,.,ledger.c sample.c,STACK=512,LIBS=tui))
$(eval $(call exe_program,window,.,window.c fold.c,STACK=512,ZONES=work=2+1:exec=4+1/code,OVERLAYS=calc@exec,PLACE=fold.c=calc))
$(eval $(call exe_program,downbeat,.,downbeat.c,STACK=1024,LIBS=snd:kres))

$(eval $(call exe_program,pulse,.,pulse.c,STACK=512,PERMANENT=pulse.c))

.DEFAULT_GOAL := all
all: calltag nibbles ledger swatch window downbeat pulse
