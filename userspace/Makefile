# userspace/Makefile
#
# Автономная сборка графической оболочки и системного менеджера.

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
.PHONY: all userspace prepare clean

USERSPACE_SRC_DIR := $(CURDIR)

BUILD_DIR := $(CURDIR)/build/$(ARCH)
LIBS_DIR := $(BUILD_DIR)/libs
TEMP_DIR := $(CURDIR)/temp
DISK_DIR := $(BUILD_DIR)/volume
BIN_DIR := $(DISK_DIR)/bin
DEBUG_DIR := $(CURDIR)/debug

MAKE_FLAGS := ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) DEBUG=$(DEBUG) ROOT_DIR=$(ROOT_DIR) V=$(V)

all: userspace

userspace: $(BIN_DIR)/desktop.elf $(BIN_DIR)/aex.elf | prepare

$(BIN_DIR)/%.elf: $(TEMP_DIR)/aos_start.o $(TEMP_DIR)/%.o $(LIBS_DIR)/libaos.a | prepare
	$(ECHO) "${YELLOW}[   LD    ]${NC} (USERSPACE) $@\n"
	$(Q)$(LD) $(LDFLAGS) -T $(USER_LDSCRIPT) $^ -o $(TEMP_DIR)/$*.elf
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} (USERSPACE) $@\n"
	$(Q)$(OBJCOPY) --strip-debug $(TEMP_DIR)/$*.elf $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} (USERSPACE) ${TEMP_DIR}/$*.elf ${GREEN}->${NC} ${DEBUG_DIR}/$*.elf\n"
	$(Q)$(CP) -r $(TEMP_DIR)/$*.elf $(DEBUG_DIR)
endif

$(TEMP_DIR)/%.o: $(USERSPACE_SRC_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} (USERSPACE) $<\n"
	$(Q)$(CC) $(USR_CFLAGS) -c $< -o $@

prepare:
	$(ECHO) "${RED}[  MKDIR  ]${NC} (USERSPACE) ${BUILD_DIR}\n"
	$(Q)$(MKDIR) -p $(BUILD_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (USERSPACE) ${TEMP_DIR}\n"
	$(Q)$(MKDIR) -p $(TEMP_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (USERSPACE) ${LIBS_DIR}\n"
	$(Q)$(MKDIR) -p $(LIBS_DIR)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (USERSPACE) ${BIN_DIR}\n"
	$(Q)$(MKDIR) -p $(BIN_DIR)
ifeq ($(DEBUG), 1)
	$(ECHO) "${RED}[  MKDIR  ]${NC} (USERSPACE) ${DEBUG_DIR}\n"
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
	$(ECHO) "${DRED}[   RM    ]${NC} (USERSPACE) ${TEMP_DIR}\n"
	$(Q)$(RM) -rf "$(TEMP_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (USERSPACE) ${BUILD_DIR}\n"
	$(Q)$(RM) -rf "$(BUILD_DIR)"
	$(ECHO) "${DRED}[   RM    ]${NC} (USERSPACE) ${DEBUG_DIR}\n"
	$(Q)$(RM) -rf "$(DEBUG_DIR)"
