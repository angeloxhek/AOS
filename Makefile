ROOT_DIR ?= $(CURDIR)
ARCH ?= x86_64

INCLUDE_CONFIG := $(CURDIR)/include.mk

KERNEL_DIR := $(ROOT_DIR)/kernel
KERNEL_ARCH_DIR := $(KERNEL_DIR)/build/$(ARCH)
KERNEL_DISK_DIR := $(KERNEL_ARCH_DIR)/volume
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

MAKE_FLAGS := ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG) ROOT_DIR=$(ROOT_DIR) V=$(V) SDK_PREBUILT=1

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
	@echo "[   OK    ] (AOS      ) Build successful for $(ARCH)!"

all-with-userlinux: all userlinux
	
INCLUDE_CONFIG_SUBMAKES := $(KERNEL_DIR)/include.mk $(DRIVERS_SRC_DIR)/include.mk $(INITDRIVERS_SRC_DIR)/include.mk $(USERSPACE_SRC_DIR)/include.mk 

$(INCLUDE_CONFIG_SUBMAKES): $(INCLUDE_CONFIG)
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${INCLUDE_CONFIG} ${GREEN}->${NC} $@\n"
	$(Q)$(CP) -r $(INCLUDE_CONFIG) $@

$(ARCH_INCLUDE_GLOBAL): $(KERNEL_DIR)/include.mk
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (KERNEL  ) Get arch ${ARCH} include kernel\n"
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

ifeq ($(wildcard $(AOSLIB_DIR)/Makefile),)
# SDK не инициализирован: ожидаем готовые артефакты (например, из локальной сборки).
$(BUILD_DIR)/libs/libaos.a:
	@test -f "$(AOSLIB_ARCHIVE)" || { echo "error: missing $(AOSLIB_ARCHIVE); initialize sdk/aoslib" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIB_ARCHIVE)" "$@"

$(TEMP_DIR)/aos_start.o:
	@test -f "$(AOSLIB_START)" || { echo "error: missing $(AOSLIB_START); initialize sdk/aoslib" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIB_START)" "$@"
else
$(AOSLIB_ARCHIVE) $(AOSLIB_START) &: $(AOSLIB_INPUTS)
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (AOSLIB  ) ${AOSLIB_DIR}\n"
	$(Q)$(MAKE) -s -C "$(AOSLIB_DIR)" $(MAKE_FLAGS) all
	$(Q)$(TOUCH) "$(AOSLIB_ARCHIVE)" "$(AOSLIB_START)"

$(BUILD_DIR)/libs/libaos.a: $(AOSLIB_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/aos_start.o: $(AOSLIB_START) | prepare
	$(Q)$(CP) "$<" "$@"
endif

ifeq ($(wildcard $(AOSLIBLIN_DIR)/Makefile),)
# SDK не инициализирован: ожидаем готовые артефакты (например, из локальной сборки).
$(BUILD_DIR)/libs/libaoslin.a:
	@test -f "$(AOSLIBLIN_ARCHIVE)" || { echo "error: missing $(AOSLIBLIN_ARCHIVE); initialize sdk/aosliblin" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIBLIN_ARCHIVE)" "$@"

$(TEMP_DIR)/libaoslin.a:
	@test -f "$(AOSLIBLIN_ARCHIVE)" || { echo "error: missing $(AOSLIBLIN_ARCHIVE); initialize sdk/aosliblin" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIBLIN_ARCHIVE)" "$@"

$(TEMP_DIR)/libc_start.o:
	@test -f "$(AOSLIBLIN_START)" || { echo "error: missing $(AOSLIBLIN_START); initialize sdk/aosliblin" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIBLIN_START)" "$@"
else
$(AOSLIBLIN_ARCHIVE) $(AOSLIBLIN_START) &: $(AOSLIBLIN_INPUTS)
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (AOSLIBLIN) ${AOSLIBLIN_DIR}\n"
	$(Q)$(MAKE) -s -C "$(AOSLIBLIN_DIR)" $(MAKE_FLAGS) all
	$(Q)$(TOUCH) "$(AOSLIBLIN_ARCHIVE)" "$(AOSLIBLIN_START)"

$(BUILD_DIR)/libs/libaoslin.a: $(AOSLIBLIN_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/libaoslin.a: $(AOSLIBLIN_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(TEMP_DIR)/libc_start.o: $(AOSLIBLIN_START) | prepare
	$(Q)$(CP) "$<" "$@"
endif

libs: $(BUILD_DIR)/libs/libaos.a $(BUILD_DIR)/libs/libaoslin.a \
      $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/libc_start.o $(TEMP_DIR)/libaoslin.a | prepare
	
kernel: $(KERNEL_DIR)/include.mk $(KERNEL_DISK_DIR)/AOSLDR.BIN | prepare
	$(ECHO) "${BROWN}[   CP    ]${NC} (KERNEL  ) ${KERNEL_DISK_DIR}/* ${GREEN}->${NC} ${DISK_DIR}/\n"
	$(Q)$(CP) -r "$(KERNEL_DISK_DIR)/*" "$(DISK_DIR)/"

$(KERNEL_DISK_DIR)/AOSLDR.BIN: $(KERNEL_DIR)/include.mk | prepare
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (KERNEL  ) ${KERNEL_DIR}\n"
	$(Q)$(MAKE) -s -C "$(KERNEL_DIR)" $(MAKE_FLAGS) all
	
initdrivers: $(INITDRIVERS_SRC_DIR)/include.mk | prepare libs
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (INITDRIVERS) ${INITDRIVERS_SRC_DIR}\n"
	$(Q)$(MAKE) -s -C "$(INITDRIVERS_SRC_DIR)" $(MAKE_FLAGS) all
	$(ECHO) "${BROWN}[   CP    ]${NC} (INITDRIVERS) ${INITDRIVERS_SRC_DIR}/build/$(ARCH)/volume/INITRD.TAR ${GREEN}->${NC} ${DISK_DIR}/\n"
	$(Q)$(CP) -r "$(INITDRIVERS_SRC_DIR)/build/$(ARCH)/volume/INITRD.TAR" "$(DISK_DIR)/"
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} (INITDRIVERS) ${INITDRIVERS_SRC_DIR}/debug ${GREEN}->${NC} ${DEBUG_DIR}/\n"
	$(Q)$(CP) -r "$(INITDRIVERS_SRC_DIR)/debug/." "$(DEBUG_DIR)/"
endif

drivers: $(DRIVERS_SRC_DIR)/include.mk | prepare libs
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (DRIVERS  ) ${DRIVERS_SRC_DIR}\n"
	$(Q)$(MAKE) -s -C "$(DRIVERS_SRC_DIR)" $(MAKE_FLAGS) all
	$(ECHO) "${BROWN}[   CP    ]${NC} (DRIVERS  ) ${DRIVERS_SRC_DIR}/build/$(ARCH)/volume/drivers ${GREEN}->${NC} ${DRIVERS_DIR}/\n"
	$(Q)$(CP) -r "$(DRIVERS_SRC_DIR)/build/$(ARCH)/volume/drivers/." "$(DRIVERS_DIR)/"
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} (DRIVERS  ) ${DRIVERS_SRC_DIR}/debug ${GREEN}->${NC} ${DEBUG_DIR}/\n"
	$(Q)$(CP) -r "$(DRIVERS_SRC_DIR)/debug/." "$(DEBUG_DIR)/"
endif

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

userspace: $(USERSPACE_SRC_DIR)/include.mk | prepare libs
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (USERSPACE) ${USERSPACE_SRC_DIR}\n"
	$(Q)$(MAKE) -s -C "$(USERSPACE_SRC_DIR)" $(MAKE_FLAGS) all
	$(ECHO) "${BROWN}[   CP    ]${NC} (USERSPACE) ${USERSPACE_SRC_DIR}/build/$(ARCH)/volume/bin ${GREEN}->${NC} ${BIN_DIR}/\n"
	$(Q)$(CP) -r "$(USERSPACE_SRC_DIR)/build/$(ARCH)/volume/bin/." "$(BIN_DIR)/"
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} (USERSPACE) ${USERSPACE_SRC_DIR}/debug ${GREEN}->${NC} ${DEBUG_DIR}/\n"
	$(Q)$(CP) -r "$(USERSPACE_SRC_DIR)/debug/." "$(DEBUG_DIR)/"
endif
	
userlinux: $(LINUX_DIR)/tree | prepare libs

$(LINUX_DIR)/tree: | prepare
	$(ECHO) "${GRAY}[  MAKE   ]${NC} (AOS      ) ${CYAN}${CURDIR}/userlinux/tree${NC}\n"
	$(Q)$(MAKE) -s -C $(ROOT_DIR)/userlinux/tree \
		CC="$(CC)" \
		CFLAGS="-O3 -Wall -Wextra -nostdinc $(USER_COMMON_CFLAGS) -fno-stack-protector $(LIBC_CFLAGS)" \
		LDFLAGS="-nostdlib -static $(ARCH_LDFLAGS) -T $(USER_LDSCRIPT) $(TEMP_DIR)/libc_start.o $(TEMP_DIR)/libaoslin.a"
	$(ECHO) "${BROWN}[   CP    ]${NC} (AOS      ) ${CURDIR}/userlinux/tree/tree ${GREEN}->${NC} ${DISK_DIR}/tree_linux\n"
	$(Q)$(CP) $(ROOT_DIR)/userlinux/tree/tree $(DISK_DIR)/tree_linux

clean:
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${TEMP_DIR}\n"
	$(Q)$(RM) -rf "$(TEMP_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${ABUILD_DIR}\n"
	$(Q)$(RM) -rf "$(ABUILD_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${DEBUG_DIR}\n"
	$(Q)$(RM) -rf "$(DEBUG_DIR)"
	$(Q)$(MAKE) -s -C "$(KERNEL_DIR)" $(MAKE_FLAGS) clean
ifeq ($(wildcard $(AOSLIB_DIR)/Makefile),)
	$(ECHO) "${YELLOW}[  SKIP  ]${NC} (AOS      ) ${AOSLIB_DIR} (not initialized)\n"
else
	$(Q)$(MAKE) -s -C "$(AOSLIB_DIR)" $(MAKE_FLAGS) clean
endif
ifeq ($(wildcard $(AOSLIBLIN_DIR)/Makefile),)
	$(ECHO) "${YELLOW}[  SKIP  ]${NC} (AOS      ) ${AOSLIBLIN_DIR} (not initialized)\n"
else
	$(Q)$(MAKE) -s -C "$(AOSLIBLIN_DIR)" $(MAKE_FLAGS) clean
endif
	$(Q)$(MAKE) -s -C "$(INITDRIVERS_SRC_DIR)" $(MAKE_FLAGS) clean
	$(Q)$(MAKE) -s -C "$(DRIVERS_SRC_DIR)" $(MAKE_FLAGS) clean
	$(Q)$(MAKE) -s -C "$(USERSPACE_SRC_DIR)" $(MAKE_FLAGS) clean
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${INCLUDE_CONFIG_SUBMAKES}\n"
	$(Q)$(RM) -rf $(INCLUDE_CONFIG_SUBMAKES)
	$(ECHO) "${DRED}[   RM    ]${NC} (AOS      ) ${ARCH_INCLUDE_GLOBAL}\n"
	$(Q)$(RM) -rf $(ARCH_INCLUDE_GLOBAL)
	$(Q)if [ -f "$(ROOT_DIR)/userlinux/tree/Makefile" ]; then \
		$(MAKE) -s -C "$(ROOT_DIR)/userlinux/tree" clean; \
	fi