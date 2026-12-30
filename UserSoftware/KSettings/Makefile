# Settings, a program with a window on the KView desktop. KView starts it
# from ROM.
include ../sdk.mk
KOS_BUILD ?= build
.DEFAULT_GOAL := all
.PHONY: all clean
clean:
	rm -rf build

ifeq ($(KSETTINGS_SDK_READY),)
all: $(KOS_BUILD)/.sdk
	$(MAKE) --no-print-directory KSETTINGS_SDK_READY=1 all

$(KOS_BUILD)/.sdk: $(KOS_SDK_ARCHIVE) Makefile ../sdk.mk
	mkdir -p "$(KOS_BUILD)"
	tar -xzf "$<" -C "$(KOS_BUILD)"
	touch $@
else
include $(KOS_SDK_ROOT)/mk/kos.mk
EXE_CFLAGS += --opt-code-size
$(eval $(call exe_program,settings,src,main.c,STACK=768,ZONES=page=5+1/data))
$(settings_OBJDIR)/main.rel: $(KOS_BUILD)/.sdk
all: settings
endif
