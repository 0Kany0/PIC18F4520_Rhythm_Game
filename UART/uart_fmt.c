#include "uart_fmt.h"

static const uint16_t kPow10U16[5] = { 10000u, 1000u, 100u, 10u, 1u };
static const uint32_t kPow10U32[10] = {
    1000000000UL, 100000000UL, 10000000UL, 1000000UL, 100000UL,
    10000UL, 1000UL, 100UL, 10UL, 1UL
};

uint8_t UartFmt_U16(uint16_t value, uint8_t width, char *out)
{
    char    digits[5];
    uint8_t count = 0u;
    uint8_t written = 0u;
    uint8_t i;
    uint8_t d;

    for (i = 0u; i < 5u; i++)
    {
        d = 0u;
        while (value >= kPow10U16[i])       // subtract instead of dividing: division is slow on an 8-bit core
        {
            value = (uint16_t)(value - kPow10U16[i]);
            d++;
        }
        if (d != 0u || count != 0u || i == 4u)  // skip leading zeros, but always emit the last digit
        {
            digits[count] = (char)('0' + d);
            count++;
        }
    }

    while ((uint8_t)(written + count) < width)
    {
        out[written] = ' ';
        written++;
    }
    for (i = 0u; i < count; i++)
    {
        out[written] = digits[i];
        written++;
    }
    return written;
}

uint8_t UartFmt_U32(uint32_t value, char *out)
{
    uint8_t written = 0u;
    uint8_t i;
    uint8_t d;

    for (i = 0u; i < 10u; i++)
    {
        d = 0u;
        while (value >= kPow10U32[i])
        {
            value -= kPow10U32[i];
            d++;
        }
        if (d != 0u || written != 0u || i == 9u)
        {
            out[written] = (char)('0' + d);
            written++;
        }
    }
    return written;
}
