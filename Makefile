ARCH ?= x86_64

.DEFAULT_GOAL := all
.SECONDARY:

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

KERNEL_DIR := $(CURDIR)/kernel
ARCH_DIR := $(KERNEL_DIR)/arch/$(ARCH)

DRIVERS_SRC_DIR := $(CURDIR)/drivers
INITDRIVERS_SRC_DIR := $(CURDIR)/initdrivers
VFS_SRC_DIR := $(INITDRIVERS_SRC_DIR)/vfs
USERSPACE_SRC_DIR := $(CURDIR)/userspace

ABUILD_DIR = $(CURDIR)/build
BUILD_DIR = $(ABUILD_DIR)/$(ARCH)
LIBS_DIR = $(BUILD_DIR)/libs
TEMP_DIR = $(CURDIR)/temp
DISK_DIR = $(BUILD_DIR)/volume
DEBUG_DIR = $(CURDIR)/debug

RESOURCE_DIR := $(CURDIR)/resources
CONFIG_SRC_DIR := $(RESOURCE_DIR)/configs
ASSETS_SRC_DIR := $(RESOURCE_DIR)/assets

DRIVERS_DIR = $(DISK_DIR)/drivers
BIN_DIR = $(DISK_DIR)/bin
LINUX_DIR = $(DISK_DIR)/linux

KERNEL_LDSCRIPT := $(KERNEL_DIR)/aosldr.ld
USER_LDSCRIPT := $(CURDIR)/linker/userspace.ld
VFS_INC := -I $(VFS_SRC_DIR)/include

AOSLIB_DIR    = $(CURDIR)/sdk/aoslib
AOSLIBLIN_DIR = $(CURDIR)/sdk/aosliblin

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

include $(ARCH_DIR)/arch.mk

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

KERNEL_INC    = -I $(KERNEL_DIR)/include -I $(ARCH_DIR)/include
SDK_INC       = -I $(AOSLIB_DIR)/include -I $(AOSLIB_DIR)/agfx
LIBC_CFLAGS   = -I $(AOSLIBLIN_DIR)/include $(SDK_INC)

DEPFLAGS = -MMD -MP -MF $(@:.o=.d) -MT $@
-include $(wildcard $(TEMP_DIR)/*.d)

COMMON_CFLAGS = -Wall -Wextra -std=gnu11 -fno-omit-frame-pointer -ffreestanding -fno-pic -fno-pie -fstack-protector \
				-ffunction-sections -fdata-sections -Wunused-function $(DEPFLAGS)

KERNEL_CFLAGS = $(COMMON_CFLAGS) $(ARCH_CFLAGS) $(ARCH_KERNEL_CFLAGS) $(KERNEL_INC) $(SDK_INC) -fmacro-prefix-map=$(CURDIR)=
USER_COMMON_CFLAGS = $(COMMON_CFLAGS) -mpreferred-stack-boundary=4 -fno-asynchronous-unwind-tables $(ARCH_CFLAGS) $(ARCH_USER_CFLAGS)
LIB_CFLAGS = $(USER_COMMON_CFLAGS) -nostdinc
DRV_CFLAGS = $(USER_COMMON_CFLAGS) $(SDK_INC) -nostdinc
USR_CFLAGS = $(USER_COMMON_CFLAGS) $(SDK_INC) -nostdinc

ifeq ($(DEBUG), 1)
    COMMON_CFLAGS += -DDEBUG_MODE -g3 -O0
    $(info [INFO] Compiling in DEBUG mode)
else
	COMMON_CFLAGS += -O3
endif

LDFLAGS = --gc-sections $(ARCH_LDFLAGS)

COMMON_OBJS = $(TEMP_DIR)/caosldr.o $(TEMP_DIR)/pmm.o \
              $(TEMP_DIR)/vmm.o $(TEMP_DIR)/sched.o $(TEMP_DIR)/ipc.o \
              $(TEMP_DIR)/syscall.o $(TEMP_DIR)/elf.o $(TEMP_DIR)/console.o \
              $(TEMP_DIR)/shm.o

KERNEL_OBJS = $(COMMON_OBJS) $(ARCH_OBJS)

.PHONY: all all-with-userlinux clean kernel libs initdrivers drivers configs userspace userlinux prepare

all: prepare libs loaders kernel initdrivers drivers configs userspace
	@echo "Build Successful for $(ARCH)!"

all-with-userlinux: all userlinux
	
prepare:
	$(ECHO) "${RED}[  MKDIR  ]${NC} ${DRIVERS_DIR}\n"
	$(Q)$(MKDIR) -p $(DRIVERS_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} ${DISK_DIR}/configs\n"
	$(Q)$(MKDIR) -p $(DISK_DIR)/configs
	$(ECHO) "${RED}[  MKDIR  ]${NC} ${BUILD_DIR}/libs\n"
	$(Q)$(MKDIR) -p $(BUILD_DIR)/libs
	$(ECHO) "${RED}[  MKDIR  ]${NC} ${TEMP_DIR}\n"
	$(Q)$(MKDIR) -p $(TEMP_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} ${BIN_DIR}\n"
	$(Q)$(MKDIR) -p $(BIN_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} ${LINUX_DIR}\n"
	$(Q)$(MKDIR) -p $(LINUX_DIR)
ifeq ($(DEBUG), 1)
	$(ECHO) "${RED}[  MKDIR  ]${NC} ${DEBUG_DIR}\n"
	$(Q)$(MKDIR) -p $(DEBUG_DIR)
endif

$(AOSLIB_ARCHIVE) $(AOSLIB_START) &: $(AOSLIB_INPUTS)
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} sdk/aoslib\n"
	$(Q)$(MAKE) -s -C "$(AOSLIB_DIR)" ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG) all
	$(Q)touch "$(AOSLIB_ARCHIVE)" "$(AOSLIB_START)"

$(BUILD_DIR)/libs/libaos.a: $(AOSLIB_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/aos_start.o: $(AOSLIB_START) | prepare
	$(Q)$(CP) "$<" "$@"


$(AOSLIBLIN_ARCHIVE) $(AOSLIBLIN_START) &: $(AOSLIBLIN_INPUTS)
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} sdk/aosliblin\n"
	$(Q)$(MAKE) -s -C "$(AOSLIBLIN_DIR)" ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG) all
	$(Q)touch "$(AOSLIBLIN_ARCHIVE)" "$(AOSLIBLIN_START)"

$(BUILD_DIR)/libs/libaoslin.a: $(AOSLIBLIN_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/libaoslin.a: $(AOSLIBLIN_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/libc_start.o: $(AOSLIBLIN_START) | prepare
	$(Q)$(CP) "$<" "$@"

libs: $(BUILD_DIR)/libs/libaos.a $(BUILD_DIR)/libs/libaoslin.a \
      $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/libc_start.o $(TEMP_DIR)/libaoslin.a | prepare
	
kernel: $(DISK_DIR)/AOSLDR.BIN | prepare

$(DISK_DIR)/AOSLDR.BIN: $(KERNEL_OBJS) | prepare
	$(ECHO) "${YELLOW}[   LD    ]${NC} (Pass 1: linking kernel) ${TEMP_DIR}/aosldr.elf\n"
	$(Q)$(LD) $(LDFLAGS) --no-warn-rwx-segments -T $(KERNEL_LDSCRIPT) -Map $(TEMP_DIR)/aosldr.map -o $(TEMP_DIR)/aosldr_tmp.elf $(KERNEL_OBJS)
ifeq ($(DEBUG), 1)
	$(ECHO) "${CYAN}[ GENSYMS ]${NC} Generating symbol table... ${TEMP_DIR}/aosldr.elf\n"
	$(Q)python3 scripts/gensyms.py $(TEMP_DIR)/aosldr_tmp.elf $(TEMP_DIR)/ksyms.c "$(CROSS_COMPILE)"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $(TEMP_DIR)/ksyms.c -o $(TEMP_DIR)/ksyms.o
	$(ECHO) "${YELLOW}[   LD    ]${NC} (Pass 2: embedding symbols)\n"
	$(Q)$(LD) $(LDFLAGS) --no-warn-rwx-segments -T $(KERNEL_LDSCRIPT) -Map $(TEMP_DIR)/aosldr.map -o $(TEMP_DIR)/aosldr.elf $(KERNEL_OBJS) $(TEMP_DIR)/ksyms.o
else
	$(Q)$(CP) $(TEMP_DIR)/aosldr_tmp.elf $(TEMP_DIR)/aosldr.elf
endif
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} $@\n"
	$(Q)$(OBJCOPY) -O binary -S -R .bss -R .note -R .comment -R .note.gnu.property $(TEMP_DIR)/aosldr.elf $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} ${TEMP_DIR}/aosldr.elf ${GREEN}->${NC} ${DEBUG_DIR}/aosldr.elf\n"
	$(Q)$(CP) -r $(TEMP_DIR)/aosldr.elf $(DEBUG_DIR)
endif
	
include $(CURDIR)/initdrivers/make.mk
include $(CURDIR)/drivers/make.mk
	
configs: $(CONFIG_STAMP) $(ASSETS_STAMP) | prepare

$(CONFIG_STAMP): $(CONFIG_INPUTS) | prepare
	$(ECHO) "${BROWN}[   CP    ]${NC} ${CONFIG_SRC_DIR} ${GREEN}->${NC} ${DISK_DIR}/configs\n"
	$(Q)$(RM) -rf "$(DISK_DIR)/configs"
	$(Q)$(CP) -r "$(CONFIG_SRC_DIR)" "$(DISK_DIR)/"
	$(Q)touch "$@"

$(ASSETS_STAMP): $(ASSETS_INPUTS) | prepare
	$(ECHO) "${BROWN}[   CP    ]${NC} ${ASSETS_SRC_DIR} ${GREEN}->${NC} ${DISK_DIR}/assets\n"
	$(Q)$(RM) -rf "$(DISK_DIR)/assets"
	$(Q)$(CP) -r "$(ASSETS_SRC_DIR)" "$(DISK_DIR)/"
	$(Q)touch "$@"

userspace: $(BIN_DIR)/desktop.elf $(BIN_DIR)/aex.elf | prepare

$(BIN_DIR)/%.elf: $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/%.o $(BUILD_DIR)/libs/libaos.a | prepare
	$(ECHO) "${YELLOW}[   LD    ]${NC} $@\n"
	$(Q)$(LD) $(LDFLAGS) -T $(USER_LDSCRIPT) $^ -o $(TEMP_DIR)/$*.elf
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} Stripping debug info for $@\n"
	$(Q)$(OBJCOPY) --strip-debug $(TEMP_DIR)/$*.elf $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} ${TEMP_DIR}/$*.elf ${GREEN}->${NC} ${DEBUG_DIR}/$*.elf\n"
	$(Q)$(CP) -r $(TEMP_DIR)/$*.elf $(DEBUG_DIR)
endif
	
userlinux: $(LINUX_DIR)/tree | prepare

$(LINUX_DIR)/tree: | prepare
	$(ECHO) "${GRAY}[  MAKE   ]${NC} ${CYAN}${CURDIR}/userlinux/tree${NC}\n"
	$(Q)$(MAKE) -s -C $(CURDIR)/userlinux/tree \
		CC="$(CC)" \
		CFLAGS="-O3 -Wall -Wextra -nostdinc $(USER_COMMON_CFLAGS) -fno-stack-protector $(LIBC_CFLAGS)" \
		LDFLAGS="-nostdlib -static $(ARCH_LDFLAGS) -T $(USER_LDSCRIPT) $(TEMP_DIR)/libc_start.o $(TEMP_DIR)/libaoslin.a"
	$(ECHO) "${BROWN}[   CP    ]${NC} ${CURDIR}/userlinux/tree/tree ${GREEN}->${NC} ${DISK_DIR}/tree_linux\n"
	$(Q)$(CP) $(CURDIR)/userlinux/tree/tree $(DISK_DIR)/tree_linux

$(TEMP_DIR)/%.o: $(USERSPACE_SRC_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(USR_CFLAGS) -c $< -o $@

$(TEMP_DIR)/%.o: $(KERNEL_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $< -o $@
	
clean:
	$(ECHO) "${DRED}[   RM    ]${NC} ${TEMP_DIR} ${ABUILD_DIR} ${DEBUG_DIR}\n"
	$(Q)$(RM) -rf "$(TEMP_DIR)" "$(ABUILD_DIR)" "$(DEBUG_DIR)"
	$(Q)$(MAKE) -s -C "$(AOSLIB_DIR)" clean
	$(Q)$(MAKE) -s -C "$(AOSLIBLIN_DIR)" clean
	@if [ -f "$(CURDIR)/userlinux/tree/Makefile" ]; then \
		$(MAKE) -s -C "$(CURDIR)/userlinux/tree" clean; \
	fi