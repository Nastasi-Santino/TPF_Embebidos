/***************************************************************************//**
  @file     timestamp.c
  @brief    Free-running time stamps (iteration 6)
 ******************************************************************************/

#include "timestamp.h"

static uint32_t hz = 50000000U;         /**< Replaced by the real bus clock in ts_init() */
static uint32_t ticks_per_us = 50U;

void ts_init(void)
{
    uint32_t f = pitFreeRunStart(PIT_CH_TIMESTAMP);

    if(f >= 1000000U)
    {
        hz = f;
        ticks_per_us = f / 1000000U;
    }
}

uint32_t ts_hz(void)
{
    return hz;
}

uint32_t ts_to_us(uint32_t ticks)
{
    return ticks / ticks_per_us;
}
