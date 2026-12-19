/***************************************************************************//**
  @file     timestamp.h
  @brief    Free-running time stamps
 ******************************************************************************/

#ifndef TIMESTAMP_H_
#define TIMESTAMP_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include "pit.h"
#include "board.h"

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Starts the counter
 */
void ts_init(void);

/**
 * @brief Counter frequency in Hz (the bus clock, 50 MHz)
 */
uint32_t ts_hz(void);

/**
 * @brief Ticks to microseconds (up to 2^32 ticks)
 */
uint32_t ts_to_us(uint32_t ticks);

/**
 * @brief Current time stamp (one 32-bit read of the PIT: atomic, ISR safe)
 */
static inline uint32_t ts_now(void)
{
    return pitFreeRunCount(PIT_CH_TIMESTAMP);
}

#endif /* TIMESTAMP_H_ */
