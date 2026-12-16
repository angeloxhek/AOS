# kernel/arch/x86_64/arch.mk

ARCH_KERNEL_CFLAGS = -mcmodel=kernel

ARCH_OBJS = $(TEMP_DIR)/hal_boot.o $(TEMP_DIR)/hal_asm.o $(TEMP_DIR)/hal_idt.o \
			$(TEMP_DIR)/hal_gdt.o $(TEMP_DIR)/hal_pmm.o $(TEMP_DIR)/hal_vmm.o \
			$(TEMP_DIR)/hal_sched.o $(TEMP_DIR)/hal_syscall.o $(TEMP_DIR)/hal_com.o

loaders: $(DISK_DIR)/pbr.bin $(DISK_DIR)/PBRLDR.BIN | prepare

$(DISK_DIR)/pbr.bin: $(ARCH_DIR)/hal_pbr.asm | prepare
	$(ECHO) "${GREEN}[   AS    ]${NC} (AOSLDR   ) $<\n"
	$(Q)$(NASM) $< -o $@

$(DISK_DIR)/PBRLDR.BIN: $(ARCH_DIR)/hal_pbrldr.asm | prepare
	$(ECHO) "${GREEN}[   AS    ]${NC} (AOSLDR   ) $<\n"
	$(Q)$(NASM) $< -o $@
	
$(TEMP_DIR)/hal_boot.o: $(ARCH_DIR)/hal_boot.asm | prepare
	$(ECHO) "${GREEN}[   AS    ]${NC} (AOSLDR   ) $<\n"
	$(Q)$(NASM) -f elf64 -w-number-overflow $< -o $@
	
$(TEMP_DIR)/hal_%.o: $(ARCH_DIR)/hal_%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} (AOSLDR   ) $<\n"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $< -o $@