#include <xc.h>
#include <stdint.h>
#include <stdbool.h>
#include "Display.h"

#define _XTAL_FREQ 4000000UL /* Match System_Init for XC8 delay generation. */

/* PIC18F4520, FOSC = 4 MHz, GPIO SPI, MSSP disabled.
 * Core owns clock configuration, global interrupts and timers.
 * RC3 = CLK, RC5 = DIN, RD3 = LOAD/CS; RC4 is unused.
 * With the module rotated 180 degrees, digit 8 is at the top and bit 0 is on the left.
 */
#define MAX_CS LATDbits.LATD3
#define REG_DECODE_MODE  0x09u
#define REG_INTENSITY    0x0Au
#define REG_SCAN_LIMIT   0x0Bu
#define REG_SHUTDOWN     0x0Cu
#define REG_DISPLAY_TEST 0x0Fu

static uint8_t previousFrame[8];
static bool frameValid = false;

static void SPI_Init(void)
{
    SSPCON1 = 0x00;
    MAX_CS = 1;
    TRISDbits.TRISD3 = 0;
    LATCbits.LATC3 = 0;
    TRISCbits.TRISC3 = 0;
    TRISCbits.TRISC4 = 1;
    TRISCbits.TRISC5 = 0;
    PIE1bits.SSPIE = 0;
    LATCbits.LATC5 = 0;
}

static void spi_byte(uint8_t data)
{
    for (uint8_t mask = 0x80u; mask != 0u; mask >>= 1) {
        LATCbits.LATC5 = (data & mask) != 0u;
        __delay_us(4);
        LATCbits.LATC3 = 1;
        __delay_us(4);
        LATCbits.LATC3 = 0;
    }
}

static void MAX7219_Write(uint8_t address, uint8_t data)
{
    MAX_CS = 0;
    __delay_us(4);
    spi_byte(address);
    spi_byte(data);
    __delay_us(4);
    MAX_CS = 1;
    __delay_us(4);
}

void Display_Init(void)
{
    SPI_Init();
    MAX7219_Write(REG_SHUTDOWN, 0x00);
    MAX7219_Write(REG_DISPLAY_TEST, 0x00);
    MAX7219_Write(REG_DECODE_MODE, 0x00);
    MAX7219_Write(REG_SCAN_LIMIT, 0x07);
    MAX7219_Write(REG_INTENSITY, 0x07);
    Display_Clear();
    MAX7219_Write(REG_SHUTDOWN, 0x01);
}

void Display_Update(const uint8_t frame[8])
{
    uint8_t row;
    for (row = 0; row < 8; ++row) {
        if (!frameValid || frame[row] != previousFrame[row]) {
            MAX7219_Write((uint8_t)(8u - row), frame[row]);
            previousFrame[row] = frame[row];
        }
    }
    frameValid = true;
}

void Display_Clear(void)
{
    uint8_t row;
    for (row = 0; row < 8; ++row) {
        MAX7219_Write((uint8_t)(row + 1u), 0x00);
        previousFrame[row] = 0x00;
    }
    frameValid = false; /* Force a full refresh on next update. */
}
