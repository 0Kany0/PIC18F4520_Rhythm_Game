#include <xc.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "Audio/Audio.h"
#include "Display/Display.h"
#include "Song/SongData.h"
#include "UART/UART.h"

#pragma config OSC = INTIO67
#pragma config PWRT = ON
#pragma config WDT = OFF
#pragma config LVP = OFF
#pragma config MCLRE = ON
#pragma config PBADEN = OFF
#pragma config CCP2MX = PORTC

#define BUTTON_LANE_COUNT 4
#define BUTTON_DEBOUNCE_TICKS 10
#define BUTTON_BUFFER_SIZE 16
#define BUTTON_BUFFER_MASK 0x0F
#define COUNTDOWN_DURATION_MS 3000UL
#define NOTE_LEAD_TIME_MS 1050UL
#define PERFECT_WINDOW_MS 50UL
#define GOOD_WINDOW_MS 100UL
#define MISS_TIMEOUT_MS 110UL
#define JUDGE_LED_DURATION_MS 200UL
#define NOTE_ROW_TIME_MS 150UL
#define NOTE_DISPLAY_HOLD_MS 100UL
#define DISPLAY_UPDATE_INTERVAL_MS 10UL
#define AUDIO_MIN_FREQUENCY_HZ 245u

typedef enum {
    STATE_WAITING,
    STATE_COUNTDOWN,
    STATE_PLAYING,
    STATE_FINISHED
} GameState;

typedef enum {
    JUDGE_LED_NONE,
    JUDGE_LED_PERFECT,
    JUDGE_LED_GOOD,
    JUDGE_LED_MISS
} JudgeLed;

typedef char NoteCountFitsUint16[(NOTE_COUNT > 0u && NOTE_COUNT <= UINT16_MAX) ? 1 : -1];
typedef char MusicCountFitsUint16[(MUSIC_EVENT_COUNT > 0u && MUSIC_EVENT_COUNT <= UINT16_MAX) ? 1 : -1];

static uint8_t judgedBits[(NOTE_COUNT + 7UL) / 8UL];
static uint16_t nextNoteIndex;
static uint16_t firstVisibleNoteIndex;
static uint16_t nextMissIndex;

static bool musicChartValid;
static uint16_t nextMusicIndex;
static bool musicActive;
static uint32_t musicEndTime;
static uint16_t musicActiveFrequency;

typedef struct {
    uint32_t timestamp;
    uint8_t lane;
} ButtonEvent;

typedef enum {
    BUTTON_READY,
    BUTTON_VERIFY_PRESS,
    BUTTON_WAIT_RELEASE,
    BUTTON_VERIFY_RELEASE
} ButtonDebounceState;

typedef struct {
    ButtonDebounceState state;
    uint8_t stableTicks;
    uint32_t pressTimestamp;
    volatile bool captureAtPress;
} ButtonDebounce;

/* Milliseconds since boot, advanced only by the Timer0 ISR. */
static volatile uint32_t globalTime = 0;
static ButtonDebounce buttons[BUTTON_LANE_COUNT];
static volatile ButtonEvent buttonBuffer[BUTTON_BUFFER_SIZE];
static volatile uint8_t buttonReadIndex;
static volatile uint8_t buttonWriteIndex;
static volatile bool buttonOverflowFlag;
static volatile bool buttonCaptureEnabled = false;

static volatile GameState state = STATE_WAITING;
static uint32_t countdownStartGlobalTime;
static uint32_t gameStartGlobalTime;
static uint32_t lastDisplayUpdateTime;
/* Expose the current timing and last input to the debugger during bring-up. */
static volatile uint8_t countdownValue;
static volatile uint32_t gameTime;
static volatile ButtonEvent lastButtonEvent;
static uint32_t score;
static uint16_t combo;
static uint16_t maxCombo;
static uint16_t perfectCount;
static uint16_t goodCount;
static uint16_t missCount;
static uint16_t judgedNoteCount;
static JudgeLed activeJudgeLed = JUDGE_LED_NONE;
static uint32_t judgeLedStartTime;

/* An out-of-range read returns false; an out-of-range mark is ignored. */
static inline bool Note_IsJudged(uint16_t index)
{
    return index < NOTE_COUNT &&
           (judgedBits[index / 8u] & (1u << (index % 8u))) != 0u;
}

static inline void Note_MarkJudged(uint16_t index)
{
    if (index < NOTE_COUNT) {
        judgedBits[index / 8u] |= (uint8_t)(1u << (index % 8u));
    }
}

static void Note_ClearJudged(void)
{
    memset(judgedBits, 0, sizeof(judgedBits));
}

static void System_Init(void)
{
    INTCONbits.GIE = 0;
    INTCONbits.PEIE = 0;
    RCONbits.IPEN = 0;
    OSCCONbits.IRCF = 0x06; /* 4 MHz internal oscillator. */
    OSCCONbits.SCS = 0x02;
    ADCON1 = 0x0F;

    /* Set idle levels before making the pins outputs. */
    LATCbits.LATC2 = 0; /* Buzzer off. */
    LATCbits.LATC3 = 0; /* SPI clock idle low. */
    LATCbits.LATC5 = 0;
    LATCbits.LATC6 = 1; /* UART TX idle high. */
    LATDbits.LATD0 = 0;
    LATDbits.LATD1 = 0;
    LATDbits.LATD2 = 0;
    LATDbits.LATD3 = 1; /* MAX7219 LOAD/CS inactive. */

    TRISBbits.TRISB0 = 1;
    TRISBbits.TRISB1 = 1;
    TRISBbits.TRISB2 = 1;
    TRISBbits.TRISB3 = 1;
    INTCON2bits.RBPU = 0;
    TRISCbits.TRISC2 = 0;
    TRISCbits.TRISC3 = 0;
    TRISCbits.TRISC5 = 0;
    TRISCbits.TRISC6 = 0;
    TRISCbits.TRISC7 = 1;
    TRISDbits.TRISD0 = 0;
    TRISDbits.TRISD1 = 0;
    TRISDbits.TRISD2 = 0;
    TRISDbits.TRISD3 = 0;
}

static void Button_ClearQueue(void)
{
    /* The caller holds the Timer0 critical section. */
    buttonReadIndex = 0;
    buttonWriteIndex = 0;
    buttonOverflowFlag = false;
}

static void Button_Init(void)
{
    /* System_Init already configured the active-low inputs and weak pull-ups. */
    uint8_t levels = PORTB;
    for (uint8_t lane = 0; lane < BUTTON_LANE_COUNT; ++lane) {
        bool pressed = (levels & (1u << lane)) == 0;
        buttons[lane].state = pressed ? BUTTON_WAIT_RELEASE : BUTTON_READY;
    }
    /* The queue indices and overflow flag start at zero in static storage. */
}

static void Button_PushEvent(uint8_t lane, uint32_t timestamp)
{
    uint8_t writeIndex = buttonWriteIndex;
    if ((uint8_t)(writeIndex - buttonReadIndex) >= BUTTON_BUFFER_SIZE) {
        buttonOverflowFlag = true;
        return;
    }

    uint8_t slot = writeIndex & BUTTON_BUFFER_MASK;
    buttonBuffer[slot].timestamp = timestamp;
    buttonBuffer[slot].lane = lane;
    /* Publish the slot only after both fields have been written. */
    buttonWriteIndex = (uint8_t)(writeIndex + 1u);
}

static void Button_UpdateLane(uint8_t lane, bool pressed)
{
    ButtonDebounce *button = &buttons[lane];
    switch (button->state) {
    case BUTTON_READY:
        if (pressed) {
            button->pressTimestamp = globalTime;
            button->captureAtPress = buttonCaptureEnabled;
            button->stableTicks = 0;
            button->state = BUTTON_VERIFY_PRESS;
        }
        break;

    case BUTTON_VERIFY_PRESS:
        if (!pressed) {
            /* This HIGH is also the first sample of release verification. */
            button->stableTicks = 0;
            button->state = BUTTON_VERIFY_RELEASE;
        } else if (++button->stableTicks >= BUTTON_DEBOUNCE_TICKS) {
            button->state = BUTTON_WAIT_RELEASE;
            if (button->captureAtPress) {
                Button_PushEvent(lane, button->pressTimestamp);
            }
        }
        break;

    case BUTTON_WAIT_RELEASE:
        if (!pressed) {
            button->stableTicks = 0;
            button->state = BUTTON_VERIFY_RELEASE;
        }
        break;

    case BUTTON_VERIFY_RELEASE:
        if (pressed) {
            button->state = BUTTON_WAIT_RELEASE;
        } else if (++button->stableTicks >= BUTTON_DEBOUNCE_TICKS) {
            button->state = BUTTON_READY;
        }
        break;
    }
}

static void Button_Sample(void)
{
    uint8_t levels = PORTB;
    for (uint8_t lane = 0; lane < BUTTON_LANE_COUNT; ++lane) {
        Button_UpdateLane(lane, (levels & 1u) == 0);
        levels >>= 1;
    }
}

static bool Button_PopEvent(uint8_t writeIndexSnapshot, ButtonEvent *event)
{
    uint8_t readIndex = buttonReadIndex;
    if (readIndex == writeIndexSnapshot) {
        return false;
    }

    uint8_t slot = readIndex & BUTTON_BUFFER_MASK;
    event->timestamp = buttonBuffer[slot].timestamp;
    event->lane = buttonBuffer[slot].lane;
    /* Release the slot only after both fields have been copied. */
    buttonReadIndex = (uint8_t)(readIndex + 1u);
    return true;
}

static void Timer0_Init(void)
{
    INTCONbits.TMR0IE = 0;
    T0CONbits.TMR0ON = 0;
    T0CONbits.T08BIT = 0; /* 16-bit mode. */
    T0CONbits.T0CS = 0;   /* Internal instruction clock (FOSC/4). */
    T0CONbits.PSA = 1;    /* Bypass the prescaler. */

    /* Writing the low byte commits both bytes to Timer0. */
    TMR0H = 0xFC;
    TMR0L = 0x18;
    INTCONbits.TMR0IF = 0;
}

static void Timer0_ISR_Service(void)
{
    TMR0H = 0xFC;
    TMR0L = 0x18;
    INTCONbits.TMR0IF = 0;
    ++globalTime;
    Button_Sample();
}

static uint32_t Time_GetSnapshot(uint8_t *writeIndexSnapshot)
{
    uint8_t previousTimer0Enable = INTCONbits.TMR0IE;
    INTCONbits.TMR0IE = 0;
    uint32_t timeSnapshot = globalTime;
    *writeIndexSnapshot = buttonWriteIndex;
    INTCONbits.TMR0IE = previousTimer0Enable;
    return timeSnapshot;
}

void __interrupt() ISR(void)
{
    if (INTCONbits.TMR0IF && INTCONbits.TMR0IE) {
        Timer0_ISR_Service();
    }

    UART_ISR_Service();
}

static void Judge_ClearLed(void)
{
    LATDbits.LATD0 = 0;
    LATDbits.LATD1 = 0;
    LATDbits.LATD2 = 0;
    activeJudgeLed = JUDGE_LED_NONE;
    judgeLedStartTime = 0;
}

static void Judge_Record(uint16_t index, JudgeLed judgment, uint32_t timeSnapshot)
{
    Note_MarkJudged(index);
    ++judgedNoteCount;

    Judge_ClearLed();
    if (judgment == JUDGE_LED_MISS) {
        ++missCount;
        combo = 0;
        LATDbits.LATD2 = 1;
    } else {
        if (judgment == JUDGE_LED_PERFECT) {
            ++perfectCount;
            score += 100UL;
            LATDbits.LATD0 = 1;
        } else {
            ++goodCount;
            score += 50UL;
            LATDbits.LATD1 = 1;
        }
        ++combo;
        if (combo > maxCombo) {
            maxCombo = combo;
        }
    }
    activeJudgeLed = judgment;
    judgeLedStartTime = timeSnapshot;
    UART_Display_Combo(combo);
}

static void Judge_HandleButton(const ButtonEvent *event, uint32_t timeSnapshot)
{
    if (event->lane >= BUTTON_LANE_COUNT) {
        return;
    }

    uint32_t eventGameTime = event->timestamp - gameStartGlobalTime;
    uint16_t bestIndex = NOTE_COUNT;
    uint32_t bestError = GOOD_WINDOW_MS + 1UL;
    for (uint16_t index = nextMissIndex; index < nextNoteIndex; ++index) {
        if (chart[index].lane != event->lane || Note_IsJudged(index)) {
            continue;
        }

        uint32_t hitTime = chart[index].hitTime;
        uint32_t error = eventGameTime - hitTime;
        if (error > GOOD_WINDOW_MS) {
            error = hitTime - eventGameTime;
        }
        /* A strict improvement keeps the earlier note on a tie. */
        if (error < bestError) {
            bestError = error;
            bestIndex = index;
        }
    }

    if (bestIndex != NOTE_COUNT) {
        JudgeLed judgment = bestError <= PERFECT_WINDOW_MS ? JUDGE_LED_PERFECT : JUDGE_LED_GOOD;
        Judge_Record(bestIndex, judgment, timeSnapshot);
    }
}

static void Judge_ScanMisses(uint32_t currentGameTime, uint32_t timeSnapshot)
{
    while (nextMissIndex < NOTE_COUNT) {
        if (!Note_IsJudged(nextMissIndex)) {
            uint32_t hitTime = chart[nextMissIndex].hitTime;
            if (currentGameTime < hitTime || currentGameTime - hitTime <= MISS_TIMEOUT_MS) {
                break;
            }
            Judge_Record(nextMissIndex, JUDGE_LED_MISS, timeSnapshot);
        }
        ++nextMissIndex;
    }
}

static bool Music_ValidateChart(void)
{
    uint32_t previousEnd = 0;
    for (uint16_t i = 0; i < MUSIC_EVENT_COUNT; ++i) {
        if (music[i].duration == 0 || music[i].startTime < previousEnd ||
            music[i].startTime > 0x7FFFFFFFUL - music[i].duration) {
            return false;
        }
        previousEnd = music[i].startTime + music[i].duration;
    }
    return true;
}

static void Music_ClearActive(void)
{
    musicActive = false;
    musicEndTime = 0;
    musicActiveFrequency = 0;
}

static void Music_Update(uint32_t currentGameTime)
{
    if (!musicChartValid || (musicActive && currentGameTime < musicEndTime)) {
        return;
    }

    while (nextMusicIndex < MUSIC_EVENT_COUNT &&
           music[nextMusicIndex].startTime <= currentGameTime) {
        const MusicEvent *event = &music[nextMusicIndex];
        uint32_t endTime = event->startTime + event->duration;
        bool playable = currentGameTime < endTime &&
                        event->frequency >= AUDIO_MIN_FREQUENCY_HZ;

        /* Only an adjacent, playable event may inherit the active PWM. */
        if (musicActive && (!playable || event->startTime != musicEndTime)) {
            Audio_Stop();
            Music_ClearActive();
        }
        ++nextMusicIndex;
        if (!playable) {
            continue;
        }

        if (!musicActive || musicActiveFrequency != event->frequency) {
            Audio_Play(event->frequency);
        }
        musicActive = true;
        musicActiveFrequency = event->frequency;
        musicEndTime = endTime;
        return; /* Validated events cannot overlap. */
    }

    if (musicActive) {
        Audio_Stop();
        Music_ClearActive();
    }
}

static void Game_EnterState(GameState nextState, uint8_t *writeIndexSnapshot)
{
    uint8_t previousTimer0Enable = INTCONbits.TMR0IE;
    INTCONbits.TMR0IE = 0;
    buttonCaptureEnabled = false;
    Button_ClearQueue();
    /* Discard eligibility from the old round without rearming held keys. */
    for (uint8_t lane = 0; lane < BUTTON_LANE_COUNT; ++lane) {
        buttons[lane].captureAtPress = false;
    }
    state = nextState;
    buttonCaptureEnabled = (nextState == STATE_PLAYING);
    *writeIndexSnapshot = buttonWriteIndex;
    INTCONbits.TMR0IE = previousTimer0Enable;

    if (nextState == STATE_WAITING || nextState == STATE_FINISHED) {
        Audio_Stop();
        Music_ClearActive();
        Display_Clear();
        Judge_ClearLed();
    }
}

static void Game_ClearRound(void)
{
    nextMusicIndex = 0;
    Music_ClearActive();
    countdownStartGlobalTime = 0;
    gameStartGlobalTime = 0;
    lastDisplayUpdateTime = 0;
    countdownValue = 0;
    gameTime = 0;
    lastButtonEvent.timestamp = 0;
    lastButtonEvent.lane = 0;
    score = 0;
    combo = 0;
    maxCombo = 0;
    perfectCount = 0;
    goodCount = 0;
    missCount = 0;
    judgedNoteCount = 0;
    nextNoteIndex = 0;
    firstVisibleNoteIndex = 0;
    nextMissIndex = 0;
    Note_ClearJudged();
    Judge_ClearLed();
}

static void Game_GenerateNoteFrame(uint32_t currentGameTime, uint8_t frame[8])
{
    memset(frame, 0, 8u);

    /* The main loop advances nextNoteIndex only up to NOTE_COUNT. */
    while (firstVisibleNoteIndex < nextNoteIndex) {
        uint32_t hitTime = chart[firstVisibleNoteIndex].hitTime;
        if (currentGameTime < hitTime ||
            currentGameTime - hitTime <= NOTE_DISPLAY_HOLD_MS) {
            break;
        }
        ++firstVisibleNoteIndex;
    }

    uint32_t displayTime = currentGameTime + NOTE_LEAD_TIME_MS;
    for (uint16_t index = firstVisibleNoteIndex; index < nextNoteIndex; ++index) {
        uint32_t elapsed = displayTime - chart[index].hitTime;
        uint32_t row = elapsed / NOTE_ROW_TIME_MS;
        if (row >= 7u) {
            row = 7u;
        }

        /* Logical column 0 is bit 0. Display handles the physical mapping. */
        uint8_t columns = (uint8_t)(0x03u << (2u * chart[index].lane));
        frame[row] |= columns;
    }
}

static void Game_UpdateCountdown(uint32_t timeSnapshot, uint8_t *writeIndexSnapshot)
{
    /* Logical bit 0 is the leftmost column, as in the note frames. */
    static const uint8_t digits[3][8] = {
        {0x18, 0x1C, 0x1E, 0x18, 0x18, 0x18, 0x7E, 0x00}, /* 1 */
        {0x3C, 0x66, 0x60, 0x30, 0x18, 0x0C, 0x7E, 0x00}, /* 2 */
        {0x3C, 0x66, 0x60, 0x38, 0x60, 0x66, 0x3C, 0x00}  /* 3 */
    };
    uint32_t countdownElapsed = timeSnapshot - countdownStartGlobalTime;

    if (countdownElapsed >= COUNTDOWN_DURATION_MS) {
        gameStartGlobalTime = countdownStartGlobalTime + COUNTDOWN_DURATION_MS;
        /* The first PLAYING frame is due immediately. */
        lastDisplayUpdateTime = timeSnapshot - DISPLAY_UPDATE_INTERVAL_MS;
        countdownValue = 0;
        Game_EnterState(STATE_PLAYING, writeIndexSnapshot);
        return;
    }

    uint8_t digit = (countdownElapsed >= 2000UL) ? 1u :
                    (countdownElapsed >= 1000UL) ? 2u : 3u;
    if (countdownValue != digit) {
        countdownValue = digit;
        Display_Update(digits[digit - 1u]);
    }
}

static bool Game_IsComplete(void)
{
    bool chartDone = (nextNoteIndex == NOTE_COUNT) &&
                     (judgedNoteCount == NOTE_COUNT);
    bool displayDone = (firstVisibleNoteIndex == NOTE_COUNT);
    bool musicDone = (nextMusicIndex == MUSIC_EVENT_COUNT) && !musicActive;

    return chartDone && displayDone && musicDone;
}

static void Game_RunFrame(void)
{
    uint8_t writeIndexSnapshot;
    uint32_t timeSnapshot = Time_GetSnapshot(&writeIndexSnapshot);
    UART_SetEchoEnabled(state == STATE_WAITING);
    UART_Process();

    if (UART_ConsumeResetPending()) {
        UART_ClearPendingCommands();
        Game_EnterState(STATE_WAITING, &writeIndexSnapshot);
        Game_ClearRound();
        UART_Write_Text(UART_RESET_TEXT);
        return;
    }

    if (UART_ConsumeStartPending() && state == STATE_WAITING) {
        Game_ClearRound();
        countdownStartGlobalTime = timeSnapshot;
        Game_EnterState(STATE_COUNTDOWN, &writeIndexSnapshot);
    }

    if (state == STATE_COUNTDOWN) {
        Game_UpdateCountdown(timeSnapshot, &writeIndexSnapshot);
    } else if (state == STATE_FINISHED) {
        UART_Display_Result(score, maxCombo, perfectCount, goodCount, missCount);
        state = STATE_WAITING;
    }

    if (state == STATE_PLAYING) {
        ButtonEvent event;
        uint32_t currentGameTime = timeSnapshot - gameStartGlobalTime;
        gameTime = currentGameTime;
        while (nextNoteIndex < NOTE_COUNT &&
               chart[nextNoteIndex].hitTime <= currentGameTime + NOTE_LEAD_TIME_MS) {
            ++nextNoteIndex;
        }
        while (Button_PopEvent(writeIndexSnapshot, &event)) {
            lastButtonEvent = event;
            Judge_HandleButton(&event, timeSnapshot);
        }
        Judge_ScanMisses(currentGameTime, timeSnapshot);
        Music_Update(currentGameTime);
        if (activeJudgeLed != JUDGE_LED_NONE &&
            timeSnapshot - judgeLedStartTime >= JUDGE_LED_DURATION_MS) {
            Judge_ClearLed();
        }
        if (timeSnapshot - lastDisplayUpdateTime >= DISPLAY_UPDATE_INTERVAL_MS) {
            uint8_t frame[8];
            lastDisplayUpdateTime = timeSnapshot;
            Game_GenerateNoteFrame(currentGameTime, frame);
            Display_Update(frame);
        }
        if (Game_IsComplete()) {
            Game_EnterState(STATE_FINISHED, &writeIndexSnapshot);
        }
    }
}

void main(void)
{
    System_Init();
    UART_Init();
    Display_Init();
    Audio_Init();
    musicChartValid = Music_ValidateChart();
    Button_Init();
    Timer0_Init();

    INTCONbits.TMR0IE = 1;
    T0CONbits.TMR0ON = 1;
    INTCONbits.PEIE = 1;
    INTCONbits.GIE = 1;

    while (1) {
        Game_RunFrame();
    }
}
