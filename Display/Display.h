#ifndef RHYTHM_GAME_DISPLAY_H
#define RHYTHM_GAME_DISPLAY_H

#include <stdint.h>

/* Initialization, before global interrupts are enabled. */
void Display_Init(void);

/* Main Loop only. */
void Display_Update(const uint8_t frame[8]);
void Display_Clear(void);

#endif
