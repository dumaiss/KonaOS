# Consume the standalone SDK. Re-extract when the archive changes.
include ../sdk.mk
.DEFAULT_GOAL := all
.PHONY: all clean
clean:
	rm -rf build

ifeq ($(KVIEW_SDK_READY),)
all: build/.sdk
	$(MAKE) --no-print-directory KVIEW_SDK_READY=1 all

build/.sdk: $(KOS_SDK_ARCHIVE) Makefile
	mkdir -p build
	tar -xzf "$<" -C build
	touch $@
else
include $(KOS_SDK_ROOT)/mk/kos.mk
EXE_CFLAGS += --opt-code-size --max-allocs-per-node 50000
$(eval $(call exe_program,kview,src,main.c scene.c,STACK=512,LIBS=ui:gfx))
$(kview_OBJDIR)/main.rel $(kview_OBJDIR)/scene.rel: build/.sdk src/scene.h
all: kview
endif
