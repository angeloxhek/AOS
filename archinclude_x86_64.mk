# kernel/arch/x86_64/archinclude_x86_64.mk

ARCH_CFLAGS = -m64 -mno-red-zone -mgeneral-regs-only
ARCH_LDFLAGS = -m elf_x86_64
ARCH_USER_CFLAGS = -mcmodel=small -mstack-protector-guard=tls -mstack-protector-guard-reg=fs -mstack-protector-guard-offset=0x28 -msse -msse2
COMMON_CFLAGS += $(ARCH_CFLAGS)
USER_COMMON_CFLAGS += $(ARCH_USER_CFLAGS)
LDFLAGS += $(ARCH_LDFLAGS)