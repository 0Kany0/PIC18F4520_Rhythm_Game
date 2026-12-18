#ifndef RHYTHM_GAME_SONG_TYPES_H
#define RHYTHM_GAME_SONG_TYPES_H

#include <stdint.h>

/* Times in ms from the start of PLAYING. Lanes 0..3, frequencies in Hz. */
typedef struct {
    uint32_t hitTime;
    uint8_t lane;
} Note;

typedef struct {
    uint32_t startTime;
    uint16_t duration;
    uint16_t frequency;
} MusicEvent;

#endif
