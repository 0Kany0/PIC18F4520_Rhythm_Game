#ifndef UART_FMT_H
#define UART_FMT_H

#include <stdint.h>

// Decimal formatting without printf or division. Pure logic, host-testable. Output is not NUL-terminated.

// Writes value right-aligned in at least `width` characters (space padded).
// `out` needs max(width, 5) bytes. Returns the number of characters written.
uint8_t UartFmt_U16(uint16_t value, uint8_t width, char *out);

// Writes value with no padding. `out` needs 10 bytes. Returns the number of characters written.
uint8_t UartFmt_U32(uint32_t value, char *out);

#endif
