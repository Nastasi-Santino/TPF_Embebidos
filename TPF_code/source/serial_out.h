/***************************************************************************//**
  @file     serial_out.h
  @brief    Two 74HC595 shift registers in series (display board)
  @details  RTOS version: the TP1 implementation waited for a software clock
            toggled by the PISR (a busy-wait of ~1.7 ms per column). Here the
            14-bit frame is bit-banged directly with short, fixed delays
            (~15 us per frame), so it can be called from the display ISR.
            The frame format and the latch sequence are the same as in TP1.
 ******************************************************************************/

#ifndef SERIAL_OUT_H_
#define SERIAL_OUT_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/**
 * Minimum time for each half of the shift clock, in CPU cycles (100 MHz).
 * 74HC595 at 3.3 V needs ~0.1 us; the default (40 cycles = 0.4 us) leaves
 * margin for the wiring. Increase it if the display shows random segments.
 */
#ifndef SERIAL_OUT_HALF_PERIOD_CYCLES
#define SERIAL_OUT_HALF_PERIOD_CYCLES   40U
#endif

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Initializes the GPIO lines of the shift registers.
 * @return true on success.
 */
bool serial_out_INIT(void);

/**
 * @brief Shifts out one frame and latches it on the outputs.
 * @details Not reentrant: it must be called from a single context (the display ISR).
 * @param seg 7-segment bitmask (bit0 = a ... bit6 = g, bit7 = dp).
 * @param sel Active digit (0..3).
 * @param status Status LED code (0 = none, 1..3 = D1..D3).
 */
void serial_out(uint8_t seg, uint8_t sel, uint8_t status);

#endif /* SERIAL_OUT_H_ */
