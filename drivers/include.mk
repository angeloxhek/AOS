ROOT_DIR ?= $(CURDIR)

ARCH ?= x86_64

ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
NASM ?= nasm
LD ?= $(CROSS_COMPILE)ld
AR ?= $(CROSS_COMPILE)ar
OBJCOPY ?= $(CROSS_COMPILE)objcopy
CP ?= cp
MKDIR ?= mkdir
RM ?= rm
TAR ?= tar
TOUCH ?= touch
PYTHON ?= python3
TEST ?= test

USER_LDSCRIPT := $(ROOT_DIR)/linker/userspace.ld

AOSLIB_DIR    ?= $(ROOT_DIR)/sdk/aoslib
AOSLIBLIN_DIR ?= $(ROOT_DIR)/sdk/aosliblin

AOSLIB_INPUTS := $(shell find "$(AOSLIB_DIR)/src" "$(AOSLIB_DIR)/include" "$(AOSLIB_DIR)/agfx" -type f -print 2>/dev/null) \
                 $(AOSLIB_DIR)/Makefile

AOSLIBLIN_INPUTS := $(shell find "$(AOSLIBLIN_DIR)/src" "$(AOSLIBLIN_DIR)/include" \
                                  "$(AOSLIBLIN_DIR)/aoslib/src" \
                                  "$(AOSLIBLIN_DIR)/aoslib/include" \
                                  "$(AOSLIBLIN_DIR)/aoslib/agfx" -type f -print 2>/dev/null) \
                    $(AOSLIBLIN_DIR)/Makefile \
                    $(AOSLIBLIN_DIR)/aoslib/Makefile
					
AOSLIB_ARCHIVE    := $(AOSLIB_DIR)/build/libaos.a
AOSLIB_START      := $(AOSLIB_DIR)/build/aos_start.o
AOSLIBLIN_ARCHIVE := $(AOSLIBLIN_DIR)/build/libaoslin.a
AOSLIBLIN_START   := $(AOSLIBLIN_DIR)/build/libc_start.o
					
CONFIG_INPUTS := $(shell find "$(CONFIG_SRC_DIR)" -print 2>/dev/null)
ASSETS_INPUTS := $(shell find "$(ASSETS_SRC_DIR)" -print 2>/dev/null)
CONFIG_STAMP := $(TEMP_DIR)/.configs.stamp
ASSETS_STAMP := $(TEMP_DIR)/.assets.stamp

ifeq ($(V),1)
    Q :=
    ECHO := @true
else
    Q := @
    ECHO := @printf
endif

CYAN   := \033[0;36m
YELLOW := \033[1;33m
GREEN  := \033[0;32m
RED    := \033[1;31m
PURPLE := \033[0;35m
LCYAN  := \033[1;36m
DRED   := \033[0;31m
BROWN  := \033[0;33m
GRAY   := \033[0;37m
NC     := \033[0m

SDK_INC       = -I $(AOSLIB_DIR)/include -I $(AOSLIB_DIR)/agfx
LIBC_CFLAGS   = -I $(AOSLIBLIN_DIR)/include $(SDK_INC)

DEPFLAGS = -MMD -MP -MF $(@:.o=.d) -MT $@
-include $(wildcard $(TEMP_DIR)/*.d)

COMMON_CFLAGS = -Wall -Wextra -std=gnu11 -fno-omit-frame-pointer -ffreestanding -fno-pic -fno-pie -fstack-protector \
				-ffunction-sections -fdata-sections -Wunused-function $(DEPFLAGS)

USER_COMMON_CFLAGS = $(COMMON_CFLAGS) -mpreferred-stack-boundary=4 -fno-asynchronous-unwind-tables
LIB_CFLAGS = $(USER_COMMON_CFLAGS) -nostdinc
DRV_CFLAGS = $(USER_COMMON_CFLAGS) $(SDK_INC) -nostdinc
USR_CFLAGS = $(USER_COMMON_CFLAGS) $(SDK_INC) -nostdinc

ifeq ($(DEBUG), 1)
    COMMON_CFLAGS += -DDEBUG_MODE -g3 -O0
    $(info [INFO] Compiling in DEBUG mode)
else
	COMMON_CFLAGS += -O3
endif

LDFLAGS = --gc-sections