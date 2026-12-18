#include "uart_cmd.h"

static const char kStartWord[] = "START";
static const char kResetWord[] = "RESET";

static bool line_is(const UartLine *line, const char *word, uint8_t wordLen)
{
    uint8_t i;

    if (line->len != wordLen)
    {
        return false;
    }
    for (i = 0u; i < wordLen; i++)
    {
        if (line->text[i] != word[i])
        {
            return false;
        }
    }
    return true;
}

void UartCmd_Init(UartLine *line)
{
    line->len = 0u;
    line->invalid = false;
}

UartCmd UartCmd_Feed(UartLine *line, uint8_t c)
{
    UartCmd result;

    if (c == '\r' || c == '\n')
    {
        // CR, LF and CRLF all end a line. In CRLF the LF arrives as an empty line and is ignored,
        // which is what keeps one Enter key press from producing two commands.
        if (line->invalid)
        {
            result = UART_CMD_UNKNOWN;
        }
        else if (line->len == 0u)
        {
            result = UART_CMD_NONE;
        }
        else if (line_is(line, kStartWord, (uint8_t)(sizeof(kStartWord) - 1u)))
        {
            result = UART_CMD_START;
        }
        else if (line_is(line, kResetWord, (uint8_t)(sizeof(kResetWord) - 1u)))
        {
            result = UART_CMD_RESET;
        }
        else
        {
            result = UART_CMD_UNKNOWN;
        }
        UartCmd_Init(line);
        return result;
    }

    if (line->len < UART_LINE_MAX)
    {
        if (c >= 'a' && c <= 'z')
        {
            c = (uint8_t)(c - 'a' + 'A');   // commands are case-insensitive
        }
        line->text[line->len] = (char)c;
        line->len++;
    }
    else
    {
        line->invalid = true;               // too long: swallow the rest up to the terminator
    }
    return UART_CMD_NONE;
}

void UartCmd_MarkDamaged(UartLine *line)
{
    if (line->len > 0u)                     // nothing to damage when no line is in progress
    {
        line->invalid = true;
    }
}
