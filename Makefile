ARCH ?= x86_64

.DEFAULT_GOAL := all

CC ?= $(CROSS_COMPILE)gcc
NASM ?= nasm
LD ?= $(CROSS_COMPILE)ld
AR ?= $(CROSS_COMPILE)ar
OBJCOPY ?= $(CROSS_COMPILE)objcopy
CP ?= cp
MKDIR ?= mkdir
RM ?= rm
TAR ?= tar

SRC_DIR = $(CURDIR)/data
ARCH_DIR = $(SRC_DIR)/arch/$(ARCH)
ABUILD_DIR = $(CURDIR)/build
BUILD_DIR = $(ABUILD_DIR)/$(ARCH)
TEMP_DIR = $(CURDIR)/temp
DISK_DIR = $(BUILD_DIR)/volume
DEBUG_DIR = $(CURDIR)/debug
DRIVERS_DIR = $(DISK_DIR)/drivers
BIN_DIR = $(DISK_DIR)/bin
LINUX_DIR = $(DISK_DIR)/linux

AOSLIB_DIR    = $(CURDIR)/sdk/aoslib
AOSLIBLIN_DIR = $(CURDIR)/sdk/aosliblin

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

KERNEL_INC    = -I $(SRC_DIR)/include -I $(ARCH_DIR)
SDK_INC       = -I $(AOSLIB_DIR)/include
LIBC_CFLAGS   = -I $(AOSLIBLIN_DIR)/include $(SDK_INC)

COMMON_CFLAGS = -Wall -Wextra -std=gnu11 -fno-omit-frame-pointer -ffreestanding -fno-pic -fno-pie -fstack-protector \
				-ffunction-sections -fdata-sections -Wunused-function

KERNEL_CFLAGS = $(COMMON_CFLAGS) $(ARCH_CFLAGS) $(ARCH_KERNEL_CFLAGS) $(KERNEL_INC) $(SDK_INC) -fmacro-prefix-map=/mnt/d/projects/aos/data/=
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

LDFLAGS = --no-warn-rwx-segments --gc-sections $(ARCH_LDFLAGS)

COMMON_OBJS = $(TEMP_DIR)/caosldr.o $(TEMP_DIR)/pmm.o \
              $(TEMP_DIR)/vmm.o $(TEMP_DIR)/sched.o $(TEMP_DIR)/ipc.o \
              $(TEMP_DIR)/syscall.o $(TEMP_DIR)/elf.o $(TEMP_DIR)/console.o \
              $(TEMP_DIR)/shm.o

KERNEL_OBJS = $(COMMON_OBJS) $(ARCH_OBJS)

.PHONY: all clean kernel libs drivers configs userspace userlinux prepare

all: prepare kernel $(ARCH_EXTRA_TARGETS) libs drivers configs userspace userlinux
	@echo "Build Successful for $(ARCH)!"
	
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
	
kernel: $(DISK_DIR)/AOSLDR.BIN $(DISK_DIR)/INITRD.TAR

$(DISK_DIR)/AOSLDR.BIN: $(KERNEL_OBJS)
	$(ECHO) "${YELLOW}[   LD    ]${NC} (Pass 1: linking kernel) ${TEMP_DIR}/aosldr.elf\n"
	$(Q)$(LD) $(LDFLAGS) -T $(CURDIR)/data/aosldr.ld -Map $(TEMP_DIR)/aosldr.map -o $(TEMP_DIR)/aosldr_tmp.elf $(KERNEL_OBJS)
ifeq ($(DEBUG), 1)
	$(ECHO) "${CYAN}[ GENSYMS ]${NC} Generating symbol table... ${TEMP_DIR}/aosldr.elf\n"
	$(Q)python3 scripts/gensyms.py $(TEMP_DIR)/aosldr_tmp.elf $(TEMP_DIR)/ksyms.c "$(CROSS_COMPILE)"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $(TEMP_DIR)/ksyms.c -o $(TEMP_DIR)/ksyms.o
	$(ECHO) "${YELLOW}[   LD    ]${NC} (Pass 2: embedding symbols)\n"
	$(Q)$(LD) $(LDFLAGS) -T $(CURDIR)/data/aosldr.ld -Map $(TEMP_DIR)/aosldr.map -o $(TEMP_DIR)/aosldr.elf $(KERNEL_OBJS) $(TEMP_DIR)/ksyms.o
else
	$(Q)$(CP) $(TEMP_DIR)/aosldr_tmp.elf $(TEMP_DIR)/aosldr.elf
endif
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} $@\n"
	$(Q)$(OBJCOPY) -O binary -S -R .bss -R .note -R .comment -R .note.gnu.property $(TEMP_DIR)/aosldr.elf $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} ${TEMP_DIR}/aosldr.elf ${GREEN}->${NC} ${DEBUG_DIR}/aosldr.elf\n"
	$(Q)$(CP) -r $(TEMP_DIR)/aosldr.elf $(DEBUG_DIR)
endif

include data/initdrivers/make.mk

$(TEMP_DIR)/aos_start.o $(BUILD_DIR)/libs/libaos.a: FORCE
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} sdk/aoslib\n"
	$(Q)$(MAKE) -s -C $(AOSLIB_DIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG)
	$(Q)$(CP) $(AOSLIB_DIR)/build/libaos.a $(BUILD_DIR)/libs/libaos.a
	$(Q)$(CP) $(AOSLIB_DIR)/build/aos_start.o $(TEMP_DIR)/aos_start.o

$(TEMP_DIR)/libc_start.o $(BUILD_DIR)/libs/libaoslin.a $(TEMP_DIR)/libaoslin.a: FORCE
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} sdk/aosliblin\n"
	$(Q)$(MAKE) -s -C $(AOSLIBLIN_DIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG)
	$(Q)$(CP) $(AOSLIBLIN_DIR)/build/libaoslin.a $(BUILD_DIR)/libs/libaoslin.a
	$(Q)$(CP) $(AOSLIBLIN_DIR)/build/libaoslin.a $(TEMP_DIR)/libaoslin.a
	$(Q)$(CP) $(AOSLIBLIN_DIR)/build/libc_start.o $(TEMP_DIR)/libc_start.o

libs: $(BUILD_DIR)/libs/libaos.a $(BUILD_DIR)/libs/libaoslin.a $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/libc_start.o

FORCE:
.PHONY: FORCE
	
include data/drivers/make.mk
	
configs:
	$(ECHO) "${BROWN}[   CP    ]${NC} ${CURDIR}/configs ${GREEN}->${NC} ${DISK_DIR}/configs\n"
	$(Q)$(CP) -r $(CURDIR)/configs $(DISK_DIR)
	$(ECHO) "${BROWN}[   CP    ]${NC} ${CURDIR}/assets ${GREEN}->${NC} ${DISK_DIR}/assets\n"
	$(Q)$(CP) -r $(CURDIR)/assets $(DISK_DIR)

userspace: $(BIN_DIR)/desktop.elf $(BIN_DIR)/aex.elf

$(BIN_DIR)/%.elf: $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/%.o $(BUILD_DIR)/libs/libaos.a
	$(ECHO) "${YELLOW}[   LD    ]${NC} $@\n"
	$(Q)$(LD) $(LDFLAGS) -T $(CURDIR)/data/driver.ld $^ -o $(TEMP_DIR)/$*.elf
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} Stripping debug info for $@\n"
	$(Q)$(OBJCOPY) --strip-debug $(TEMP_DIR)/$*.elf $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} ${TEMP_DIR}/$*.elf ${GREEN}->${NC} ${DEBUG_DIR}/$*.elf\n"
	$(Q)$(CP) -r $(TEMP_DIR)/$*.elf $(DEBUG_DIR)
endif
	
userlinux: $(LINUX_DIR)/tree

$(LINUX_DIR)/tree:
	$(ECHO) "${GRAY}[  MAKE   ]${NC} ${CYAN}${CURDIR}/userlinux/tree${NC} clean\n"
	$(Q)$(MAKE) -s -C $(CURDIR)/userlinux/tree clean
	$(ECHO) "${GRAY}[  MAKE   ]${NC} ${CYAN}${CURDIR}/userlinux/tree${NC}\n"
	$(Q)$(MAKE) -s -C $(CURDIR)/userlinux/tree \
		CC="$(CC)" \
		CFLAGS="-O2 -Wall -nostdinc $(USER_COMMON_CFLAGS) -fno-stack-protector $(LIBC_CFLAGS)" \
		LDFLAGS="-nostdlib -static $(ARCH_LDFLAGS) -T $(CURDIR)/data/driver.ld $(TEMP_DIR)/libc_start.o $(TEMP_DIR)/libaoslin.a"
	$(ECHO) "${BROWN}[   CP    ]${NC} ${CURDIR}/userlinux/tree/tree ${GREEN}->${NC} ${DISK_DIR}/tree_linux\n"
	$(Q)$(CP) $(CURDIR)/userlinux/tree/tree $(DISK_DIR)/tree_linux

$(TEMP_DIR)/%.o: $(CURDIR)/data/drivers/%.c
	@$(MKDIR) -p $(dir $@)
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(DRV_CFLAGS) -c $< -o $@

$(TEMP_DIR)/%.o: $(CURDIR)/data/userspace/%.c
	@$(MKDIR) -p $(dir $@)
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(USR_CFLAGS) -c $< -o $@
	
$(TEMP_DIR)/hal_%.o: $(CURDIR)/data/arch/$(ARCH)/hal_%.c
	@$(MKDIR) -p $(dir $@)
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(TEMP_DIR)/%.o: $(CURDIR)/data/%.c
	@$(MKDIR) -p $(dir $@)
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $< -o $@
	
clean:
	$(ECHO) "${DRED}[   RM    ]${NC} ${TEMP_DIR}/*\n"
	$(Q)$(RM) -rf $(TEMP_DIR)/*
	$(ECHO) "${DRED}[   RM    ]${NC} ${ABUILD_DIR}/*\n"
	$(Q)$(RM) -rf $(ABUILD_DIR)/*
	$(ECHO) "${DRED}[   RM    ]${NC} ${DEBUG_DIR}/*\n"
	$(Q)$(RM) -rf $(DEBUG_DIR)/*
	$(Q)$(MAKE) -s -C $(AOSLIB_DIR) clean
	$(Q)$(MAKE) -s -C $(AOSLIBLIN_DIR) clean