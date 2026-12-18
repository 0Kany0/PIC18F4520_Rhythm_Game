#ifndef UART_CMD_H
#define UART_CMD_H

#include <stdbool.h>
#include <stdint.h>

// Line parser for the two UART commands. Pure logic: no registers, no buffers, host-testable.

#define UART_LINE_MAX 8u            // longer lines are invalid (the longest command has 5 characters)

typedef enum {
    UART_CMD_NONE = 0,              // line not finished yet, or an empty line (ignored)
    UART_CMD_START,
    UART_CMD_RESET,
    UART_CMD_UNKNOWN                // finished line that is not a command
} UartCmd;

typedef struct {
    char    text[UART_LINE_MAX];
    uint8_t len;
    bool    invalid;                // too long, or damaged by lost bytes; reported once at the terminator
} UartLine;

void    UartCmd_Init(UartLine *line);
UartCmd UartCmd_Feed(UartLine *line, uint8_t c);    // returns a result only when c ends a line
void    UartCmd_MarkDamaged(UartLine *line);        // bytes were lost inside the line being built

#endif
