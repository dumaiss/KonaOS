# Test-only real-shell and standalone-SDBench adapters, built beside an
# unpacked SDK. Shipping user/shell and UserSoftware/SDBench sources are
# copied into this build directory by tests/test_shm_app.py and never edited.
KOS_SDK_ROOT ?= ..
include $(KOS_SDK_ROOT)/mk/kos.mk

# Publisher (shell) maps slot at 8000h (zone 4+1); consumer (SDBench) maps
# slot at A000h (zone 5+1). Both use only the packaged SDK.
$(eval $(call exe_program,shmshell,.,\
	shell_adapter.c parse.c path.c lookup.c builtin.c fscmd.c,\
	STACK=512,ZONES=slot=4+1:ov=5+1/code,OVERLAYS=shmov0@ov:shmov1@ov:shmov2@ov,PLACE=parse.c=shmov2,LIBS=app:kres))

$(eval $(call exe_program,shmsdb,.,\
	sdbench_adapter.c,\
	STACK=512,ZONES=slot=5+1))

.DEFAULT_GOAL := all
all: shmshell shmsdb
