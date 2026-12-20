# Publication clients, built beside an unpacked SDK.
KOS_SDK_ROOT ?= ..
include $(KOS_SDK_ROOT)/mk/kos.mk

# The two clients select different logical pages for the same backing.
$(eval $(call exe_program,shmpub,.,publish.c,STACK=512,ZONES=win=2+1))
$(eval $(call exe_program,shmuse,.,consume.c,STACK=512,ZONES=win=4+1))
# An ordinary private XMEM program: it must link no publication code.
$(eval $(call exe_program,shmnone,.,private.c,STACK=256,ZONES=win=2+1))

.DEFAULT_GOAL := all
all: shmpub shmuse shmnone
