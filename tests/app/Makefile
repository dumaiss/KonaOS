KOS_SDK_ROOT ?= ..
include $(KOS_SDK_ROOT)/mk/kos.mk
.DEFAULT_GOAL := guest

$(eval $(call exe_program,guest,.,guest.c,STACK=512,LIBS=app:kres))
