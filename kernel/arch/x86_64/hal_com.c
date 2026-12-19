#include <kernel/aosldr.h>
#include <arch/hal_arch.h>
#include <kernel/hal.h>

#define COM1_PORT 0x3F8

void serial_init() {
    hal_outb(COM1_PORT + 1, 0x00);
    hal_outb(COM1_PORT + 3, 0x80);
    hal_outb(COM1_PORT + 0, 0x03);
    hal_outb(COM1_PORT + 1, 0x00);
    hal_outb(COM1_PORT + 3, 0x03);
    hal_outb(COM1_PORT + 2, 0xC7);
    hal_outb(COM1_PORT + 4, 0x0B);
}

int serial_is_transmit_empty() {
    return hal_inb(COM1_PORT + 5) & 0x20;
}

void serial_putchar(char a) {
    while (serial_is_transmit_empty() == 0);
    hal_outb(COM1_PORT, a);
}

void serial_print(const char* str) {
	if (!str) return;
    while (*str) {
        serial_putchar(*str++);
    }
}