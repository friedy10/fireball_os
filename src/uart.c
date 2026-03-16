/*
 * uart.c - PL011 UART driver for Fireball OS
 *
 * PL011 UART at 0x09000000 on QEMU virt machine.
 */

#include "kernel.h"

/* PL011 register offsets */
#define UART_DR     (UART_BASE + 0x000)  /* Data register */
#define UART_FR     (UART_BASE + 0x018)  /* Flag register */
#define UART_IBRD   (UART_BASE + 0x024)  /* Integer baud rate divisor */
#define UART_FBRD   (UART_BASE + 0x028)  /* Fractional baud rate divisor */
#define UART_LCR_H  (UART_BASE + 0x02C)  /* Line control register */
#define UART_CR     (UART_BASE + 0x030)  /* Control register */

/* Flag register bits */
#define FR_TXFF     (1 << 5)  /* Transmit FIFO full */
#define FR_RXFE     (1 << 4)  /* Receive FIFO empty */

/*
 * uart_init - Initialize PL011 UART
 *
 * Enables UART with TX, RX, and FIFO in 8N1 mode.
 */
void uart_init(void) {
    /* Disable UART before configuring */
    mmio_write32(UART_CR, 0x00);

    /* Set line control: 8 bits, no parity, 1 stop bit, FIFO enabled
     * LCR_H = 0x70: bits [6:5] = 0b11 (8-bit word), bit 4 = 1 (FIFO enable) */
    mmio_write32(UART_LCR_H, 0x70);

    /* Enable UART, TX, RX
     * CR = 0x301: bit 0 = UARTEN, bit 8 = TXE, bit 9 = RXE */
    mmio_write32(UART_CR, 0x301);
}

/*
 * uart_putc - Send a single character over UART
 *
 * Waits for the transmit FIFO to have space, then writes the character.
 * Converts '\n' to '\r\n' for proper terminal display.
 */
void uart_putc(char c) {
    if (c == '\n') {
        /* Send carriage return before newline */
        while (mmio_read32(UART_FR) & FR_TXFF)
            ;
        mmio_write32(UART_DR, '\r');
    }

    /* Wait while transmit FIFO is full */
    while (mmio_read32(UART_FR) & FR_TXFF)
        ;

    mmio_write32(UART_DR, (uint32_t)c);
}

/*
 * uart_getc - Receive a single character from UART
 *
 * Blocks until a character is available in the receive FIFO.
 */
char uart_getc(void) {
    /* Wait while receive FIFO is empty */
    while (mmio_read32(UART_FR) & FR_RXFE)
        ;

    return (char)(mmio_read32(UART_DR) & 0xFF);
}

/*
 * uart_puts - Send a null-terminated string over UART
 */
void uart_puts(const char *s) {
    while (*s) {
        uart_putc(*s++);
    }
}
