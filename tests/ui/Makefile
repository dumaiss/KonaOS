KOS_SDK_ROOT := $(abspath ../../build/sys/kos-sdk-1.0.1)
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,uiprobe,.,uiprobe.c,STACK=512,LIBS=ui:gfx))
$(eval $(call exe_program,outcome,.,outcome.c,STACK=512))
$(eval $(call exe_program,guest,.,guest.c,STACK=512))
$(eval $(call exe_program,avguest,.,avguest.c,STACK=512,LIBS=gfx))
$(eval $(call exe_program,window,.,window.c,STACK=512,ZONES=page=4+1/data))
$(eval $(call exe_program,book,.,book.c,STACK=512,ZONES=page=4+1/data))
