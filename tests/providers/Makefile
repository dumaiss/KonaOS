KOS_SDK_ROOT := $(abspath ../../build/sys/kos-sdk-0.3.0)
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,custody,.,custody.c,STACK=512))
