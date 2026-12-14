ROOT_DIR ?= $(CURDIR)
ARCH ?= x86_64

INCLUDE_CONFIG := $(CURDIR)/include.mk

KERNEL_DIR := $(ROOT_DIR)/kernel
KERNEL_BUILD_DIR := $(KERNEL_DIR)/build
DRIVERS_SRC_DIR := $(ROOT_DIR)/drivers
INITDRIVERS_SRC_DIR := $(ROOT_DIR)/initdrivers
VFS_SRC_DIR := $(INITDRIVERS_SRC_DIR)/vfs
USERSPACE_SRC_DIR := $(ROOT_DIR)/userspace

ABUILD_DIR = $(ROOT_DIR)/build
BUILD_DIR = $(ABUILD_DIR)/$(ARCH)
LIBS_DIR = $(BUILD_DIR)/libs
TEMP_DIR = $(ROOT_DIR)/temp
DISK_DIR = $(BUILD_DIR)/volume
DEBUG_DIR = $(ROOT_DIR)/debug

RESOURCE_DIR := $(ROOT_DIR)/resources
CONFIG_SRC_DIR := $(RESOURCE_DIR)/configs
ASSETS_SRC_DIR := $(RESOURCE_DIR)/assets

DRIVERS_DIR = $(DISK_DIR)/drivers
BIN_DIR = $(DISK_DIR)/bin
LINUX_DIR = $(DISK_DIR)/linux

VFS_INC := -I $(VFS_SRC_DIR)/include

MAKE_FLAGS := ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG) ROOT_DIR=$(ROOT_DIR) V=$(V)

include $(INCLUDE_CONFIG)

.DEFAULT_GOAL := all
.SECONDARY:

ARCH_INCLUDE_GLOBAL := $(ROOT_DIR)/archinclude_$(ARCH).mk
ifeq ($(strip $(MAKECMDGOALS)),clean)
else
-include $(ARCH_INCLUDE_GLOBAL)
endif

.PHONY: all all-with-userlinux clean kernel libs initdrivers drivers configs userspace userlinux prepare

all: prepare libs kernel initdrivers drivers configs userspace
	@echo "[ AOS Build Successful for $(ARCH)! ]"

all-with-userlinux: all userlinux
	
INCLUDE_CONFIG_SUBMAKES := $(KERNEL_DIR)/include.mk $(DRIVERS_SRC_DIR)/include.mk $(INITDRIVERS_SRC_DIR)/include.mk $(USERSPACE_SRC_DIR)/include.mk 

$(INCLUDE_CONFIG_SUBMAKES): $(INCLUDE_CONFIG)
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${INCLUDE_CONFIG} ${GREEN}->${NC} $@\n"
	$(Q)$(CP) -r $(INCLUDE_CONFIG) $@

$(ARCH_INCLUDE_GLOBAL): $(KERNEL_DIR)/include.mk
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (AOS      ) Get arch ${ARCH} include kernel\n"
	$(Q)$(MAKE) -s -C "$(KERNEL_DIR)" $(MAKE_FLAGS) OUTPUT=$(ARCH_INCLUDE_GLOBAL) getarchinclude
	
prepare: $(ARCH_INCLUDE_GLOBAL)
	@echo "[ AOS Arch: $(ARCH) ]"
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOS      ) ${DRIVERS_DIR}\n"
	$(Q)$(MKDIR) -p $(DRIVERS_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOS      ) ${DISK_DIR}/configs\n"
	$(Q)$(MKDIR) -p $(DISK_DIR)/configs
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOS      ) ${BUILD_DIR}/libs\n"
	$(Q)$(MKDIR) -p $(BUILD_DIR)/libs
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOS      ) ${TEMP_DIR}\n"
	$(Q)$(MKDIR) -p $(TEMP_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOS      ) ${BIN_DIR}\n"
	$(Q)$(MKDIR) -p $(BIN_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOS      ) ${LINUX_DIR}\n"
	$(Q)$(MKDIR) -p $(LINUX_DIR)
ifeq ($(DEBUG), 1)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (AOS      ) ${DEBUG_DIR}\n"
	$(Q)$(MKDIR) -p $(DEBUG_DIR)
endif

$(AOSLIB_ARCHIVE) $(AOSLIB_START) &: $(AOSLIB_INPUTS)
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (AOS      ) ${AOSLIB_DIR}\n"
	$(Q)$(MAKE) -s -C "$(AOSLIB_DIR)" $(MAKE_FLAGS) all
	$(Q)$(TOUCH) "$(AOSLIB_ARCHIVE)" "$(AOSLIB_START)"

$(BUILD_DIR)/libs/libaos.a: $(AOSLIB_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/aos_start.o: $(AOSLIB_START) | prepare
	$(Q)$(CP) "$<" "$@"

$(AOSLIBLIN_ARCHIVE) $(AOSLIBLIN_START) &: $(AOSLIBLIN_INPUTS)
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (AOS      ) ${AOSLIBLIN_DIR}\n"
	$(Q)$(MAKE) -s -C "$(AOSLIBLIN_DIR)" $(MAKE_FLAGS) all
	$(Q)$(TOUCH) "$(AOSLIBLIN_ARCHIVE)" "$(AOSLIBLIN_START)"

$(BUILD_DIR)/libs/libaoslin.a: $(AOSLIBLIN_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/libaoslin.a: $(AOSLIBLIN_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/libc_start.o: $(AOSLIBLIN_START) | prepare
	$(Q)$(CP) "$<" "$@"

libs: $(BUILD_DIR)/libs/libaos.a $(BUILD_DIR)/libs/libaoslin.a \
      $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/libc_start.o $(TEMP_DIR)/libaoslin.a | prepare
	
kernel: $(KERNEL_DIR)/include.mk $(DISK_DIR)/AOSLDR.BIN | prepare

$(DISK_DIR)/AOSLDR.BIN: $(KERNEL_DIR)/include.mk | prepare
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (AOS      ) ${KERNEL_DIR}\n"
	$(Q)$(MAKE) -s -C "$(KERNEL_DIR)" $(MAKE_FLAGS) all
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${KERNEL_BUILD_DIR}/* ${GREEN}->${NC} ${DISK_DIR}/\n"
	$(Q)$(CP) -r $(KERNEL_BUILD_DIR)/* $(DISK_DIR)/
	
include $(ROOT_DIR)/initdrivers/make.mk
include $(ROOT_DIR)/drivers/make.mk
	
configs: $(CONFIG_STAMP) $(ASSETS_STAMP) | prepare

$(CONFIG_STAMP): $(CONFIG_INPUTS) | prepare
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${CONFIG_SRC_DIR} ${GREEN}->${NC} ${DISK_DIR}/configs\n"
	$(Q)$(RM) -rf "$(DISK_DIR)/configs"
	$(Q)$(CP) -r "$(CONFIG_SRC_DIR)" "$(DISK_DIR)/"
	$(Q)$(TOUCH) "$@"

$(ASSETS_STAMP): $(ASSETS_INPUTS) | prepare
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${ASSETS_SRC_DIR} ${GREEN}->${NC} ${DISK_DIR}/assets\n"
	$(Q)$(RM) -rf "$(DISK_DIR)/assets"
	$(Q)$(CP) -r "$(ASSETS_SRC_DIR)" "$(DISK_DIR)/"
	$(Q)$(TOUCH) "$@"

userspace: $(BIN_DIR)/desktop.elf $(BIN_DIR)/aex.elf | prepare

$(BIN_DIR)/%.elf: $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/%.o $(BUILD_DIR)/libs/libaos.a | prepare
	$(ECHO) "${YELLOW}[   LD    ]${NC} (AOS      ) $@\n"
	$(Q)$(LD) $(LDFLAGS) -T $(USER_LDSCRIPT) $^ -o $(TEMP_DIR)/$*.elf
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} (AOS      ) $@\n"
	$(Q)$(OBJCOPY) --strip-debug $(TEMP_DIR)/$*.elf $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${TEMP_DIR}/$*.elf ${GREEN}->${NC} ${DEBUG_DIR}/$*.elf\n"
	$(Q)$(CP) -r $(TEMP_DIR)/$*.elf $(DEBUG_DIR)
endif
	
userlinux: $(LINUX_DIR)/tree | prepare

$(LINUX_DIR)/tree: | prepare
	$(ECHO) "${GRAY}[  MAKE   ]${NC} (AOS      ) ${CYAN}${CURDIR}/userlinux/tree${NC}\n"
	$(Q)$(MAKE) -s -C $(ROOT_DIR)/userlinux/tree \
		CC="$(CC)" \
		CFLAGS="-O3 -Wall -Wextra -nostdinc $(USER_COMMON_CFLAGS) -fno-stack-protector $(LIBC_CFLAGS)" \
		LDFLAGS="-nostdlib -static $(ARCH_LDFLAGS) -T $(USER_LDSCRIPT) $(TEMP_DIR)/libc_start.o $(TEMP_DIR)/libaoslin.a"
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${CURDIR}/userlinux/tree/tree ${GREEN}->${NC} ${DISK_DIR}/tree_linux\n"
	$(Q)$(CP) $(ROOT_DIR)/userlinux/tree/tree $(DISK_DIR)/tree_linux

$(TEMP_DIR)/%.o: $(USERSPACE_SRC_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} (AOS      ) $<\n"
	$(Q)$(CC) $(USR_CFLAGS) -c $< -o $@
	
clean:
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${TEMP_DIR}\n"
	$(Q)$(RM) -rf "$(TEMP_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${ABUILD_DIR}\n"
	$(Q)$(RM) -rf "$(ABUILD_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${DEBUG_DIR}\n"
	$(Q)$(RM) -rf "$(DEBUG_DIR)"
	$(Q)$(MAKE) -s -C "$(KERNEL_DIR)" $(MAKE_FLAGS) clean
	$(Q)$(MAKE) -s -C "$(AOSLIB_DIR)" $(MAKE_FLAGS) clean
	$(Q)$(MAKE) -s -C "$(AOSLIBLIN_DIR)" $(MAKE_FLAGS) clean
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${INCLUDE_CONFIG_SUBMAKES}\n"
	$(Q)$(RM) -rf $(INCLUDE_CONFIG_SUBMAKES)
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${ARCH_INCLUDE_GLOBAL}\n"
	$(Q)$(RM) -rf $(ARCH_INCLUDE_GLOBAL)
	$(Q)if [ -f "$(ROOT_DIR)/userlinux/tree/Makefile" ]; then \
		$(MAKE) -s -C "$(ROOT_DIR)/userlinux/tree" clean; \
	fi