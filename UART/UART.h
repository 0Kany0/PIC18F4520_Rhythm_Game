#ifndef UART_H
#define UART_H

#include <stdbool.h>
#include <stdint.h>

#define UART_RESET_TEXT "Game Reset - Waiting for START\r\n"

// EUSART module of the four-lane rhythm game (spec v1.5, sections 13 and 16).
// The call context of every function is part of the contract (spec section 16.5):
//   [INIT] once, before global interrupts are enabled
//   [ISR]  only from the unified ISR, never from the main loop
//   [MAIN] only from the main loop, never from the ISR
// The module never touches GameState. It also never touches TRISC, PEIE or GIE (Core owns those).

void UART_Init(void);                       // [INIT] 9600 8N1, RX interrupt armed, TX interrupt off
void UART_ISR_Service(void);                // [ISR]  RX/TX hardware service only, no text handling
void UART_SetEchoEnabled(bool enabled);     // [MAIN] affects display only, never command parsing
void UART_Process(void);                    // [MAIN] parse received bytes, set START/RESET pending flags

bool UART_ConsumeResetPending(void);        // [MAIN] true once per RESET command, then false
bool UART_ConsumeStartPending(void);        // [MAIN] true once per START command, then false
void UART_ClearPendingCommands(void);      // [MAIN] clear both flags (used when RESET wins)

void UART_Write_Text(const char *text);     // [MAIN] raw text; RESET acknowledgments are retried
void UART_Display_Combo(uint16_t combo);    // [MAIN] in-place "%5u Combo " update, buffered during bursts
void UART_Display_Result(uint32_t score,    // [MAIN] snapshot one round for nonblocking delivery
                         uint16_t maxCombo,
                         uint16_t perfect,
                         uint16_t good,
                         uint16_t miss);

#endif
