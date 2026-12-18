// UART.c - EUSART service for the PIC18F4520 rhythm game (spec v1.5, sections 13 and 16).
//
// Data flow
//   RX: wire -> ISR (rx_push) -> rxBuf -> UART_Process (rx_pop) -> UartCmd_Feed -> pending flags
//   TX: Main (tx_begin / tx_put* / tx_commit) -> txBuf -> ISR (TXREG) -> wire
//
// Each ring has exactly one producer and one consumer, so no interrupt masking is needed:
// the producer writes the data first and publishes it by moving its own index last.
// Functions called from the ISR are never called from the main loop (and vice versa), because
// XC8's compiled stack makes a function shared by both contexts non-reentrant.

#include <xc.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "UART.h"
#include "uart_cmd.h"
#include "uart_fmt.h"

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
#define UART_SPBRG_VALUE        103u    // FOSC 4 MHz, BRG16=1, BRGH=1: 4e6 / (4 * (103 + 1)) = 9615 baud (+0.16 %)

#define UART_RX_SIZE            32u     // power of two
#define UART_TX_SIZE            256u    // power of two, at most 256 (indices are uint8_t)
#define UART_RX_MASK            (UART_RX_SIZE - 1u)
#define UART_TX_MASK            (UART_TX_SIZE - 1u)
// Free-running uint8_t indices cannot tell "full" from "empty", so one slot always stays unused.
#define UART_RX_CAPACITY        (UART_RX_SIZE - 1u)
#define UART_TX_CAPACITY        (UART_TX_SIZE - 1u)

#define UART_COMBO_FIELD_LEN    12u     // "%5u Combo " is 5 + 7 characters
#define UART_COMBO_ERASE_LEN    12u     // one backspace per character of the previous field
// Worst case of the result block: 2 + (13+10+2) + (11+5+2) + (9+5+2) + (6+5+2) + (6+5+2).
#define UART_RESULT_MAX_LEN     87u
#define UART_UNKNOWN_TEXT       "Unknown Command\r\n"
#define COMBO_DEPTH             16u

// Compile-time checks: a negative array size is a compile error.
typedef char uart_check_result_fits[(UART_TX_CAPACITY >= UART_RESULT_MAX_LEN) ? 1 : -1];
typedef char uart_check_tx_index_fits_uint8[(UART_TX_SIZE <= 256u) ? 1 : -1];

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static volatile uint8_t rxBuf[UART_RX_SIZE];
static volatile uint8_t rxHead;         // written by the ISR
static volatile uint8_t rxTail;         // written by Main
static volatile uint8_t rxDropCount;    // incremented by the ISR whenever rxBuf was full
static uint8_t          rxDropSeen;     // Main's last observed rxDropCount

static volatile uint8_t txBuf[UART_TX_SIZE];
static volatile uint8_t txHead;         // written by Main (publishes a finished message)
static volatile uint8_t txTail;         // written by the ISR
static uint8_t          txStage;        // Main only: write cursor of the message being built

static UartLine rxLine;                 // Main only: line under construction
static bool     startPending;           // Main only
static bool     resetPending;           // Main only
static bool     echoEnabled;
static bool     previousWasCR;
static bool     comboFieldShown;        // true while the cursor sits right after a Combo field

// Main only. Keep semantic values until an entire message fits in the TX ring.
static struct {
    uint32_t score;
    uint16_t maxCombo, perfect, good, miss;
} result;
static bool resultPending;
static uint16_t resetReplies, unknownReplies;
static uint16_t combos[COMBO_DEPTH];
static uint8_t comboFront, comboCount;
static void tx_service(void);

// ---------------------------------------------------------------------------
// ISR side (called only from UART_ISR_Service)
// ---------------------------------------------------------------------------
static void rx_push(uint8_t data)
{
    if ((uint8_t)(rxHead - rxTail) >= UART_RX_CAPACITY)
    {
        rxDropCount++;                  // full: keep the old bytes, drop the new one
        return;
    }
    rxBuf[rxHead & UART_RX_MASK] = data;
    rxHead++;                           // publish last
}

void UART_ISR_Service(void)
{
    uint8_t framingError;
    uint8_t data;

    if (PIE1bits.RCIE)
    {
        while (PIR1bits.RCIF)
        {
            framingError = RCSTAbits.FERR;  // FERR describes the byte at the head of the FIFO: read it BEFORE RCREG
            data = RCREG;                   // this read moves the FIFO on to the next byte
            if (!framingError)
            {
                rx_push(data);
            }
        }
        if (RCSTAbits.OERR)                 // FIFO overrun: the receiver has stopped
        {
            RCSTAbits.CREN = 0;             // the FIFO is already drained above; 0 -> 1 restarts the receiver
            RCSTAbits.CREN = 1;
        }
    }

    if (PIE1bits.TXIE && PIR1bits.TXIF)
    {
        if (txHead != txTail)
        {
            TXREG = txBuf[txTail & UART_TX_MASK];
            txTail++;
        }
        else
        {
            PIE1bits.TXIE = 0;              // queue empty: stop the interrupt (TXIF stays 1 while TXREG is empty)
        }
    }
}

// ---------------------------------------------------------------------------
// Main side helpers (never called from the ISR)
// ---------------------------------------------------------------------------
static bool rx_pop(uint8_t *out)
{
    if (rxTail == rxHead)
    {
        return false;
    }
    *out = rxBuf[rxTail & UART_RX_MASK];
    rxTail++;
    return true;
}

static uint8_t tx_free(void)
{
    // Reading a stale txTail only under-reports the free space, which is the safe direction.
    return (uint8_t)(UART_TX_CAPACITY - (uint8_t)(txHead - txTail));
}

// A message is built in the free area behind txHead, where the ISR does not look yet.
static void tx_begin(void)
{
    txStage = txHead;
}

static void tx_put(uint8_t c)
{
    txBuf[txStage & UART_TX_MASK] = c;
    txStage++;
}

static void tx_put_buf(const char *p, uint8_t n)
{
    uint8_t i;

    for (i = 0u; i < n; i++)
    {
        tx_put((uint8_t)p[i]);
    }
}

static void tx_put_str(const char *s)
{
    while (*s != '\0')
    {
        tx_put((uint8_t)*s);
        s++;
    }
}

static void tx_commit(void)
{
    txHead = txStage;                   // publish the whole message at once
    PIE1bits.TXIE = 1;                  // (re)arm the TX interrupt; the ISR disarms it when the queue is empty
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void UART_Init(void)
{
    PIE1bits.TXIE = 0;                  // first: never leave a TX interrupt armed while configuring
    PIE1bits.RCIE = 0;
    RCSTAbits.SPEN = 0;

    TXSTAbits.TX9 = 0;                  // 8-bit frames
    TXSTAbits.SYNC = 0;                 // asynchronous
    TXSTAbits.BRGH = 1;                 // high-speed baud generator
    BAUDCONbits.BRG16 = 1;              // 16-bit baud generator
    SPBRGH = 0u;
    SPBRG = UART_SPBRG_VALUE;
    TXSTAbits.TXEN = 1;
    RCSTAbits.RX9 = 0;
    RCSTAbits.CREN = 1;

    rxHead = 0u;
    rxTail = 0u;
    rxDropCount = 0u;
    rxDropSeen = 0u;
    txHead = 0u;
    txTail = 0u;
    txStage = 0u;
    UartCmd_Init(&rxLine);
    echoEnabled = false;
    previousWasCR = false;
    startPending = false;
    resetPending = false;
    comboFieldShown = false;
    resultPending = false;
    resetReplies = unknownReplies = 0u;
    comboFront = comboCount = 0u;

    RCSTAbits.SPEN = 1;                 // enable the serial port last, after everything is configured
    while (PIR1bits.RCIF)
    {
        (void)RCREG;                    // discard anything already sitting in the FIFO
    }
    PIE1bits.RCIE = 1;                  // fires only once Core has enabled PEIE and GIE
}

void UART_SetEchoEnabled(bool enabled)
{
    echoEnabled = enabled;
}

static void echo_input(uint8_t c)
{
    bool trailingLF = previousWasCR && c == '\n';
    previousWasCR = (c == '\r');

    // Track CR even while muted: RESET can return to WAITING before its LF.
    if (!echoEnabled || trailingLF || startPending || resetPending ||
        resultPending || resetReplies)
    {
        return;
    }
    if (c == '\r' || c == '\n')
    {
        if (tx_free() < 2u) return;
        tx_begin();
        tx_put('\r');
        tx_put('\n');
    }
    else
    {
        if (c < 0x20u || c > 0x7Eu || !tx_free()) return;
        tx_begin();
        tx_put(c);
    }
    tx_commit();
}

void UART_Process(void)
{
    uint8_t c;
    uint8_t drops;

    while (rx_pop(&c))
    {
        echo_input(c);
        switch (UartCmd_Feed(&rxLine, c))
        {
        case UART_CMD_START:
            startPending = true;
            break;
        case UART_CMD_RESET:
            resetPending = true;
            break;
        case UART_CMD_UNKNOWN:
            if (unknownReplies < UINT16_MAX)
            {
                unknownReplies++;
            }
            break;
        default:
            break;
        }
    }

    // The ring is drained, so every byte that preceded a loss has been consumed.
    // Best effort: the line in progress cannot be trusted any more.
    drops = rxDropCount;                // read the ISR-owned counter exactly once
    if (drops != rxDropSeen)
    {
        rxDropSeen = drops;
        UartCmd_MarkDamaged(&rxLine);
    }
    tx_service();
}

bool UART_ConsumeResetPending(void)
{
    bool pending = resetPending;

    resetPending = false;
    return pending;
}

bool UART_ConsumeStartPending(void)
{
    bool pending = startPending;

    startPending = false;
    return pending;
}

void UART_ClearPendingCommands(void)
{
    startPending = false;
    resetPending = false;
}

void UART_Write_Text(const char *text)
{
    uint8_t len = 0u;

    if (text == 0)
    {
        return;
    }
    if (strcmp(text, UART_RESET_TEXT) == 0)
    {
        comboCount = 0u;
        if (resetReplies < UINT16_MAX)
        {
            resetReplies++;
        }
        tx_service();
        return;
    }
    while (text[len] != '\0')
    {
        if (len == UART_TX_CAPACITY)
        {
            return;                     // longer than the whole queue: it could never fit
        }
        len++;
    }
    if (len == 0u || tx_free() < len)
    {
        return;                         // all or nothing: a half-sent line would corrupt the terminal
    }

    tx_begin();
    tx_put_buf(text, len);
    tx_commit();
    comboFieldShown = false;            // the cursor is no longer behind a Combo field
}

static void tx_combo(uint16_t combo)
{
    char    field[5];
    uint8_t i;

    (void)UartFmt_U16(combo, 5u, field);

    tx_begin();
    if (comboFieldShown)
    {
        for (i = 0u; i < UART_COMBO_ERASE_LEN; i++)
        {
            tx_put('\b');               // walk the cursor back over the previous field
        }
    }
    tx_put_buf(field, 5u);
    tx_put_str(" Combo ");
    tx_commit();
    comboFieldShown = true;
}

static void tx_result(void)
{
    char    digits[10];
    uint8_t n;

    tx_begin();
    tx_put_str("\r\nTotal Score: ");     // the leading CRLF moves off the Combo line
    n = UartFmt_U32(result.score, digits);
    tx_put_buf(digits, n);
    tx_put_str("\r\nMax Combo: ");
    n = UartFmt_U16(result.maxCombo, 0u, digits);
    tx_put_buf(digits, n);
    tx_put_str("\r\nPerfect: ");
    n = UartFmt_U16(result.perfect, 0u, digits);
    tx_put_buf(digits, n);
    tx_put_str("\r\nGood: ");
    n = UartFmt_U16(result.good, 0u, digits);
    tx_put_buf(digits, n);
    tx_put_str("\r\nMiss: ");
    n = UartFmt_U16(result.miss, 0u, digits);
    tx_put_buf(digits, n);
    tx_put_str("\r\n");
    tx_commit();
    comboFieldShown = false;
}

static bool tx_line(const char *text, uint8_t len)
{
    if (tx_free() < len + (comboFieldShown ? 2u : 0u))
    {
        return false;
    }
    tx_begin();
    if (comboFieldShown)
    {
        tx_put_str("\r\n");
    }
    tx_put_buf(text, len);
    tx_commit();
    comboFieldShown = false;
    return true;
}

// At most one complete message per call. Never wait for TXIF in Main.
static void tx_service(void)
{
    if (resultPending)
    {
        if (tx_free() >= UART_RESULT_MAX_LEN)
        {
            tx_result();
            resultPending = false;
        }
    }
    else if (resetReplies)
    {
        if (tx_line(UART_RESET_TEXT, sizeof(UART_RESET_TEXT) - 1u))
        {
            resetReplies--;
        }
    }
    else if (unknownReplies)
    {
        if (tx_line(UART_UNKNOWN_TEXT, sizeof(UART_UNKNOWN_TEXT) - 1u))
        {
            unknownReplies--;
        }
    }
    else if (comboCount && tx_free() >= UART_COMBO_FIELD_LEN +
             (comboFieldShown ? UART_COMBO_ERASE_LEN : 0u))
    {
        tx_combo(combos[comboFront]);
        comboFront = (comboFront + 1u) % COMBO_DEPTH;
        comboCount--;
    }
}

void UART_Display_Combo(uint16_t combo)
{
    // During sustained overload replace only the newest queued value.
    if (comboCount < COMBO_DEPTH)
    {
        comboCount++;
    }
    combos[(comboFront + comboCount - 1u) % COMBO_DEPTH] = combo;
    tx_service();
}

void UART_Display_Result(uint32_t score, uint16_t maxCombo, uint16_t perfect, uint16_t good, uint16_t miss)
{
    comboCount = 0u;  // Never replay old Combo fields after the result.
    result.score = score;
    result.maxCombo = maxCombo;
    result.perfect = perfect;
    result.good = good;
    result.miss = miss;
    resultPending = true;
    tx_service();
}
