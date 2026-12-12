# initdrivers/make.mk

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
	$(ECHO) "${YELLOW}[   LD    ]${NC} $@\n"
	$(Q)$(LD) $(LDFLAGS) -Map $(TEMP_DIR)/$(notdir $(basename $@)).map -T $(USER_LDSCRIPT) \
		$(TEMP_DIR)/aos_start.o $(filter-out $(TEMP_DIR)/aos_start.o $(LIBS_DIR)/libaos.a,$^) $(LIBS_DIR)/libaos.a -o $@-DEBUG
	$(ECHO) "${PURPLE}[ OBJCOPY ]${NC} Stripping debug info for $@\n"
	$(Q)$(OBJCOPY) --strip-debug $@-DEBUG $@
ifeq ($(DEBUG), 1)
	$(ECHO) "${BROWN}[   CP    ]${NC} $@-DEBUG ${GREEN}->${NC} ${DEBUG_DIR}/$(notdir $@)\n"
	$(Q)$(CP) $@-DEBUG $(DEBUG_DIR)/$(notdir $@)
endif

$(DISK_DIR)/INITRD.TAR: $(INITDRIVERS) | prepare
	$(ECHO) "${PURPLE}[   TAR   ]${NC} $@\n"
	$(Q)$(TAR) -cf $@ -C $(TEMP_DIR) $(notdir $(INITDRIVERS))

$(TEMP_DIR)/%.o: $(INITDRIVERS_SRC_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(DRV_CFLAGS) -c $< -o $@

$(TEMP_DIR)/%.o: $(VFS_SRC_DIR)/%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(DRV_CFLAGS) $(VFS_INC) -c $< -o $@
