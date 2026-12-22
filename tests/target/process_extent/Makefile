include $(KOS_SDK_ROOT)/mk/kos.mk

$(eval $(call exe_program,extent,.,extent.c first.c second.c,STACK=512,\
	ZONES=exec=4+2/code,OVERLAYS=first@exec:second@exec,\
	PLACE=first.c=first:second.c=second))
