# initdrivers/Makefile
#
# Автономная сборка критичных драйверов, упакованных в INITRD.TAR.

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
.PHONY: all initdrivers prepare clean

INITDRIVERS_SRC_DIR := $(CURDIR)
VFS_SRC_DIR := $(INITDRIVERS_SRC_DIR)/vfs
VFS_INC := -I $(VFS_SRC_DIR)/include

BUILD_DIR := $(CURDIR)/build/$(ARCH)
LIBS_DIR := $(BUILD_DIR)/libs
TEMP_DIR := $(CURDIR)/temp
DISK_DIR := $(BUILD_DIR)/volume
DEBUG_DIR := $(CURDIR)/debug

MAKE_FLAGS := ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG) ROOT_DIR=$(ROOT_DIR) V=$(V)

all: initdrivers

initdrivers: $(DISK_DIR)/INITRD.TAR | prepare

INITDRIVERS = $(TEMP_DIR)/INITDRIVER.ELF $(TEMP_DIR)/AUTHDRIVER.ELF $(TEMP_DIR)/VFSDRIVER.ELF

VFSDRIVER_OBJS = $(addprefix $(TEMP_DIR)/, \
                 vfsdriver.o fat32_vfsmodule.o procfs_vfsmodule.o ide_diskmodule.o \
                 mbr_partmodule.o gpt_partmodule.o bsd_partmodule.o iso9660_partmodule.o \
                 ipcfs_vfsmodule.o)

$(TEMP_DIR)/INITDRIVER.ELF: $(TEMP_DIR)/initdriver.o
$(TEMP_DIR)/AUTHDRIVER.ELF: $(TEMP_DIR)/authdriver.o
$(TEMP_DIR)/VFSDRIVER.ELF:  $(VFSDRIVER_OBJS)

$(INITDRIVERS): $(TEMP_DIR)/aos_start.o $(LIBS_DIR)/libaos.a | prepare
	$(ECHO) "${YELLOW}[   LD    ]${NC} (INITDRIVERS) $@\n"
	$(Q)$(LD) $(LDFLAGS) -Map $(TEMP_DIR)/$(notdir $(basename $@)).map -T $(USER_LDSCRIPT) \
		$(TEMP_DIR)/aos_start.o $(filter-out $(TEMP_DIR)/aos_start.o $(LIBS_DIR)/libaos.a,$^) $(LIBS_DIR)/libaos.a -o $@-DEBUG
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} (INITDRIVERS) Stripping debug info for $@\n"
	$(Q)$(OBJCOPY) --strip-debug $@-DEBUG $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} (INITDRIVERS) $@-DEBUG ${GREEN}->${NC} ${DEBUG_DIR}/$(notdir $@)\n"
	$(Q)$(CP) $@-DEBUG $(DEBUG_DIR)/$(notdir $@)
endif

$(DISK_DIR)/INITRD.TAR: $(INITDRIVERS) | prepare
	$(ECHO) "${PURPLE}[   TAR   ]${NC} (INITDRIVERS) $@\n"
	$(Q)$(TAR) -cf $@ -C $(TEMP_DIR) $(notdir $(INITDRIVERS))

$(TEMP_DIR)/%.o: $(INITDRIVERS_SRC_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} (INITDRIVERS) $<\n"
	$(Q)$(CC) $(DRV_CFLAGS) -c $< -o $@

$(TEMP_DIR)/%.o: $(VFS_SRC_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} (INITDRIVERS) $<\n"
	$(Q)$(CC) $(DRV_CFLAGS) $(VFS_INC) -c $< -o $@

prepare:
	$(ECHO) "${RED}[  MKDIR  ]${NC} (INITDRIVERS) ${BUILD_DIR}\n"
	$(Q)$(MKDIR) -p $(BUILD_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (INITDRIVERS) ${TEMP_DIR}\n"
	$(Q)$(MKDIR) -p $(TEMP_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (INITDRIVERS) ${LIBS_DIR}\n"
	$(Q)$(MKDIR) -p $(LIBS_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (INITDRIVERS) ${DISK_DIR}\n"
	$(Q)$(MKDIR) -p $(DISK_DIR)
ifeq ($(DEBUG), 1)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (INITDRIVERS) ${DEBUG_DIR}\n"
	$(Q)$(MKDIR) -p $(DEBUG_DIR)
endif

# Для линковки нужны libaos.a и aos_start.o из AOSLIB.
ifeq ($(SDK_PREBUILT),1)
# SDK уже собран корневой сборкой: только копируем готовые артефакты.
$(TEMP_DIR)/aos_start.o: | prepare
	@test -f "$(AOSLIB_START)" || { echo "error: missing $(AOSLIB_START); initialize sdk/aoslib" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIB_START)" "$@"

$(LIBS_DIR)/libaos.a: | prepare
	@test -f "$(AOSLIB_ARCHIVE)" || { echo "error: missing $(AOSLIB_ARCHIVE); initialize sdk/aoslib" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIB_ARCHIVE)" "$@"

else ifeq ($(wildcard $(AOSLIB_DIR)/Makefile),)
# SDK не инициализирован: ожидаем готовые артефакты (например, из корневой сборки).
$(TEMP_DIR)/aos_start.o:
	@test -f "$(AOSLIB_START)" || { echo "error: missing $(AOSLIB_START); initialize sdk/aoslib" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIB_START)" "$@"

$(LIBS_DIR)/libaos.a:
	@test -f "$(AOSLIB_ARCHIVE)" || { echo "error: missing $(AOSLIB_ARCHIVE); initialize sdk/aoslib" >&2; exit 1; }
	@mkdir -p "$(dir $@)"
	@cp "$(AOSLIB_ARCHIVE)" "$@"
else
# SDK доступен: собираем недостающие артефакты через submake.
$(TEMP_DIR)/aos_start.o: $(AOSLIB_START) | prepare
	$(Q)$(CP) "$<" "$@"

$(LIBS_DIR)/libaos.a: $(AOSLIB_ARCHIVE) | prepare
	$(Q)$(CP) "$<" "$@"

$(AOSLIB_ARCHIVE) $(AOSLIB_START) &: $(AOSLIB_INPUTS)
	$(ECHO) "${PURPLE}[ SUBMAKE ]${NC} (AOSLIB  ) ${AOSLIB_DIR}\n"
	$(Q)$(MAKE) -s -C "$(AOSLIB_DIR)" $(MAKE_FLAGS) all
	$(Q)$(TOUCH) "$(AOSLIB_ARCHIVE)" "$(AOSLIB_START)"
endif

clean:
	$(ECHO) "${DRED}[   RM    ]${NC} (INITDRIVERS) ${TEMP_DIR}\n"
	$(Q)$(RM) -rf "$(TEMP_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (INITDRIVERS) ${BUILD_DIR}\n"
	$(Q)$(RM) -rf "$(BUILD_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (INITDRIVERS) ${DEBUG_DIR}\n"
	$(Q)$(RM) -rf "$(DEBUG_DIR)"
