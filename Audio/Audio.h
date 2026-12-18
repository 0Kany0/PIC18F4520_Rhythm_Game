#ifndef RHYTHM_GAME_AUDIO_H
#define RHYTHM_GAME_AUDIO_H

#include <stdint.h>

/* Initialization, before global interrupts are enabled. */
void Audio_Init(void);

/* Main Loop only. */
void Audio_Play(uint16_t frequency);
void Audio_Stop(void);

#endif
