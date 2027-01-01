# The file browser of the KView desktop, an ordinary program with windows.
# KView starts it from ROM.
include ../sdk.mk
KOS_BUILD ?= build
.DEFAULT_GOAL := all
.PHONY: all clean
clean:
	rm -rf build

ifeq ($(KFILES_SDK_READY),)
all: $(KOS_BUILD)/.sdk
	$(MAKE) --no-print-directory KFILES_SDK_READY=1 all

$(KOS_BUILD)/.sdk: $(KOS_SDK_ARCHIVE) Makefile ../sdk.mk
	mkdir -p "$(KOS_BUILD)"
	tar -xzf "$<" -C "$(KOS_BUILD)"
	touch $@
else
include $(KOS_SDK_ROOT)/mk/kos.mk
EXE_CFLAGS += --opt-code-size
SOURCES := main.c window.c folder.c work.c copy.c look.c
$(eval $(call exe_program,files,src,$(SOURCES),STACK=1024,LIBS=app:kres,ZONES=page=5+1/data))
$(addprefix $(files_OBJDIR)/,$(SOURCES:.c=.rel)): $(KOS_BUILD)/.sdk src/files.h
all: files
endif
