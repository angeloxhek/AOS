ROOT_DIR ?= $(abspath $(CURDIR)/..)

ifeq ($(wildcard $(CURDIR)/include.mk),)
$(shell cp "$(ROOT_DIR)/include.mk" "$(CURDIR)/include.mk")
endif
ifeq ($(wildcard $(CURDIR)/include.mk),)
$(error missing $(CURDIR)/include.mk; copy $(ROOT_DIR)/include.mk)
endif
include $(CURDIR)/include.mk

.DEFAULT_GOAL := all
.SECONDARY:
.PHONY: all prepare getinclude

KERNEL_DIR := $(CURDIR)

ARCH_DIR := $(KERNEL_DIR)/arch/$(ARCH)
TEMP_DIR := $(KERNEL_DIR)/temp
DEBUG_DIR := $(KERNEL_DIR)/debug
BUILD_DIR := $(KERNEL_DIR)/build/$(ARCH)
DISK_DIR := $(BUILD_DIR)/volume

include $(ARCH_DIR)/arch.mk
include $(ARCH_DIR)/archinclude_$(ARCH).mk

KERNEL_INC        = -I $(KERNEL_DIR)/include -I $(ARCH_DIR)/include
KERNEL_LDSCRIPT  := $(KERNEL_DIR)/aosldr.ld

KERNEL_CFLAGS = $(COMMON_CFLAGS) $(ARCH_KERNEL_CFLAGS) $(KERNEL_INC) $(SDK_INC) -fmacro-prefix-map=$(CURDIR)=

COMMON_OBJS = $(TEMP_DIR)/caosldr.o $(TEMP_DIR)/pmm.o \
              $(TEMP_DIR)/vmm.o $(TEMP_DIR)/sched.o $(TEMP_DIR)/ipc.o \
              $(TEMP_DIR)/syscall.o $(TEMP_DIR)/elf.o $(TEMP_DIR)/console.o \
              $(TEMP_DIR)/shm.o

KERNEL_OBJS = $(COMMON_OBJS) $(ARCH_OBJS)

all: prepare loaders $(DISK_DIR)/AOSLDR.BIN | prepare
	@echo "[   OK    ] (AOSLDR   ) Build successful for $(ARCH)!"

prepare:
	@echo "[ AOSLDR Arch: $(ARCH) ]"
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOSLDR   ) ${BUILD_DIR}\n"
	$(Q)$(MKDIR) -p $(BUILD_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOSLDR   ) ${TEMP_DIR}\n"
	$(Q)$(MKDIR) -p $(TEMP_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOSLDR   ) ${DISK_DIR}\n"
	$(Q)$(MKDIR) -p $(DISK_DIR)
ifeq ($(DEBUG), 1)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOSLDR   ) ${DEBUG_DIR}\n"
	$(Q)$(MKDIR) -p $(DEBUG_DIR)
endif

$(DISK_DIR)/AOSLDR.BIN: $(KERNEL_OBJS) $(KERNEL_LDSCRIPT) | prepare
	$(ECHO) "${YELLOW}[   LD    ]${NC} (AOSLDR   ) (Pass 1) ${TEMP_DIR}/aosldr.elf\n"
	$(Q)$(LD) $(LDFLAGS) --no-warn-rwx-segments -T $(KERNEL_LDSCRIPT) -Map $(TEMP_DIR)/aosldr.map -o $(TEMP_DIR)/aosldr_tmp.elf $(KERNEL_OBJS)
ifeq ($(DEBUG), 1)
	$(ECHO) "${CYAN}[ GENSYMS ]${NC} (AOSLDR   ) Generating symbol table... ${TEMP_DIR}/aosldr.elf\n"
	$(Q)python3 scripts/gensyms.py $(TEMP_DIR)/aosldr_tmp.elf $(TEMP_DIR)/ksyms.c "$(CROSS_COMPILE)"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $(TEMP_DIR)/ksyms.c -o $(TEMP_DIR)/ksyms.o
	$(ECHO) "${YELLOW}[   LD    ]${NC} (AOSLDR   ) (Pass 2)\n"
	$(Q)$(LD) $(LDFLAGS) --no-warn-rwx-segments -T $(KERNEL_LDSCRIPT) -Map $(TEMP_DIR)/aosldr.map -o $(TEMP_DIR)/aosldr.elf $(KERNEL_OBJS) $(TEMP_DIR)/ksyms.o
else
	$(Q)$(CP) $(TEMP_DIR)/aosldr_tmp.elf $(TEMP_DIR)/aosldr.elf
endif
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} (AOSLDR   ) $@\n"
	$(Q)$(OBJCOPY) -O binary -S -R .bss -R .note -R .comment -R .note.gnu.property $(TEMP_DIR)/aosldr.elf $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOSLDR   ) ${TEMP_DIR}/aosldr.elf ${GREEN}->${NC} ${DEBUG_DIR}/aosldr.elf\n"
	$(Q)$(CP) -r $(TEMP_DIR)/aosldr.elf $(DEBUG_DIR)
endif

$(TEMP_DIR)/%.o: $(KERNEL_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} (AOSLDR   ) $<\n"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $< -o $@

getarchinclude: $(ARCH_DIR)/archinclude_$(ARCH).mk
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOSLDR   ) ${ARCH_DIR}/archinclude_${ARCH}.mk ${GREEN}->${NC} ${OUTPUT}\n"
	$(Q)$(CP) -r $(ARCH_DIR)/archinclude_$(ARCH).mk $(OUTPUT)
	
clean:
	$(ECHO) "${DRED}[   RM    ]${NC} (AOSLDR   ) ${TEMP_DIR}\n"
	$(Q)$(RM) -rf "$(TEMP_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (AOSLDR   ) ${BUILD_DIR}\n"
	$(Q)$(RM) -rf "$(BUILD_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (AOSLDR   ) ${DEBUG_DIR}\n"
	$(Q)$(RM) -rf "$(DEBUG_DIR)"