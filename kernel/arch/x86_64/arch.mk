# kernel/arch/x86_64/arch.mk

CROSS_COMPILE ?= 

ARCH_CFLAGS = -m64 -mno-red-zone -mgeneral-regs-only
ARCH_LDFLAGS = -m elf_x86_64

ARCH_KERNEL_CFLAGS = -mcmodel=kernel

ARCH_USER_CFLAGS = -mcmodel=small -mstack-protector-guard=tls -mstack-protector-guard-reg=fs -mstack-protector-guard-offset=0x28 -msse -msse2

ARCH_OBJS = $(TEMP_DIR)/hal_boot.o $(TEMP_DIR)/hal_asm.o $(TEMP_DIR)/hal_idt.o \
			$(TEMP_DIR)/hal_gdt.o $(TEMP_DIR)/hal_pmm.o $(TEMP_DIR)/hal_vmm.o \
			$(TEMP_DIR)/hal_sched.o $(TEMP_DIR)/hal_syscall.o $(TEMP_DIR)/hal_com.o

loaders: $(BUILD_DIR)/pbr.bin $(DISK_DIR)/PBRLDR.BIN | prepare

$(BUILD_DIR)/pbr.bin: $(ARCH_DIR)/hal_pbr.asm | prepare
	$(ECHO) "${GREEN}[   AS    ]${NC} $<\n"
	$(Q)$(NASM) $< -o $@

$(DISK_DIR)/PBRLDR.BIN: $(ARCH_DIR)/hal_pbrldr.asm | prepare
	$(ECHO) "${GREEN}[   AS    ]${NC} $<\n"
	$(Q)$(NASM) $< -o $@
	
$(TEMP_DIR)/hal_boot.o: $(ARCH_DIR)/hal_boot.asm | prepare
	$(ECHO) "${GREEN}[   AS    ]${NC} $<\n"
	$(Q)$(NASM) -f elf64 -w-number-overflow $< -o $@
	
$(TEMP_DIR)/hal_%.o: $(ARCH_DIR)/hal_%.c | prepare
	$(ECHO) "${CYAN}[   CC    ]${NC} $<\n"
	$(Q)$(CC) $(KERNEL_CFLAGS) -c $< -o $@