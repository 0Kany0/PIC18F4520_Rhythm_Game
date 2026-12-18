// NCKU MP 2026 - Final Project Group 22
// Audio.c
// by czs940902

#include <xc.h>
#include "Audio.h"

#define AUDIO_MIN_FREQUENCY_HZ 245

static uint8_t audioActive;
static uint16_t currentFrequency;

void Audio_Init(void) {
    audioActive = 0;                        // Initialize audioActive
    currentFrequency = 0;                   // Initialize currentFrequency
    LATCbits.LATC2 = 0;                     // Clear RC2 latch
    TRISCbits.TRISC2 = 0;                   // Set RC2 as output
    CCP1CONbits.CCP1M = 0b0000;             // Disable CCP1
    T2CONbits.TMR2ON = 0;                   // Turn off Timer2
    T2CONbits.T2OUTPS = 0;                  // Set postscaler to 1:1
    T2CONbits.T2CKPS = 0;                   // Set prescaler to 1:1
    TMR2 = 0;                               // Set Timer2 initial value to 0
    PR2 = 255;                              // Set PR2 to 255
    CCPR1L = 0;                             // Set initial duty(high) to 0
    CCP1CONbits.DC1B = 0;                   // Set initial duty(low) to 0
    PIR1bits.TMR2IF = 0;                    // Clear Timer2 flag
    return;
}

void Audio_Play(uint16_t frequency) {
    /*
        F_PWM = F_OSC / (4 * (PR2+1) * prescaler)
              = 1000000 / [1, 256] * [1|4|16]
        PR2 = 0,   prescaler = 1 , F_PWM = 1000000
        PR2 = 255, prescaler = 1 , F_PWM = 3907 (3906.25)
        PR2 = 0,   prescaler = 4 , F_PWM = 250000
        PR2 = 255, prescaler = 4 , F_PWM = 977 (976.5625)
        PR2 = 0,   prescaler = 16, F_PWM = 62500
        PR2 = 255, prescaler = 16, F_PWM = 245 (244.140625)
        prescaler = 1,  for 3907 <= F_PWM < 65536
        prescaler = 4,  for  977 <= F_PWM < 3906
        prescaler = 16, for  245 <= F_PWM < 976
        PR2 = 1000000 / (F_PWM * prescaler) - 1
    */
    if (frequency < AUDIO_MIN_FREQUENCY_HZ) {
        return;                             // If frequency out of range, return
    }
    if (frequency == currentFrequency && audioActive) {
        return;                             // If frequency doesn't change, return
    }
    uint8_t prescalerBits;
    uint32_t baseFrequency;
    uint8_t pr2;
    uint16_t period;
    uint16_t duty10;
    if (frequency >= 3907) {
        prescalerBits = 0b00;               // prescalerBits = 0b00 (1:1)
        baseFrequency = 1000000UL;          // Calculate baseFrequency (1000000 / 1 = 1000000)
    } else if (frequency >= 977) {
        prescalerBits = 0b01;               // prescalerBits = 0b01 (1:4)
        baseFrequency = 250000UL;           // Calculate baseFrequency (1000000 / 4 = 250000)
    } else {
        prescalerBits = 0b11;               // prescalerBits = 0b11 (1:16)
        baseFrequency = 62500UL;            // Calculate baseFrequency (1000000 / 16 = 62500)
    }
    // Prescaler selection bounds the rounded period to 1..256.
    period = (uint16_t)((baseFrequency + frequency / 2u) / frequency);
    if (period < 1 || period > 256) {
        return;
    }
    pr2 = (uint8_t)(period - 1u);           // Calculate PR2 value
    duty10 = 2 * (pr2 + 1);                 // Duty = 2 * (PR2+1)
    if (audioActive) {
        CCP1CONbits.CCP1M = 0b0000;         // If audioActive, Disable CCP1
        T2CONbits.TMR2ON = 0;               // If audioActive, Turn off Timer2
        LATCbits.LATC2 = 0;                 // If audioActive, Clear RC2 latch
    }
    T2CONbits.T2CKPS = prescalerBits;       // Set prescaler value
    TMR2 = 0;                               // Reset Timer2 counter
    PR2 = pr2;                              // Set PR2 value
    CCPR1L = (uint8_t)(duty10 >> 2);        // Set duty(high) value
    CCP1CONbits.DC1B = duty10 & 0x03;       // Set duty(low) value
    PIR1bits.TMR2IF = 0;                    // Clear Timer2 flag
    CCP1CONbits.CCP1M = 0b1100;             // Enable CCP1 (PWM)
    T2CONbits.TMR2ON = 1;                   // Turn on Timer2
    audioActive = 1;                        // Set audioActive flag
    currentFrequency = frequency;           // Update currentFrequency
    return;
}

void Audio_Stop(void) {
    audioActive = 0;                        // Clear audioActive
    currentFrequency = 0;                   // Clear currentFrequency
    CCP1CONbits.CCP1M = 0b0000;             // Disable CCP1
    T2CONbits.TMR2ON = 0;                   // Turn off Timer2
    LATCbits.LATC2 = 0;                     // Clear RC2 latch
    return;
}
