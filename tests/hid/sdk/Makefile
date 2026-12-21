KOS_SDK_ROOT := $(abspath ..)
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,rawhid,.,rawhid.c,STACK=512))
$(eval $(call exe_program,hkeys,.,hkeys.c,STACK=512))
$(eval $(call exe_program,hflush,.,hflush.c,STACK=512))
all: rawhid hkeys hflush
