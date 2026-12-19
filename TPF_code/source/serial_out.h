/***************************************************************************//**
  @file     serial_out.h
  @brief    Two 74HC595 shift registers in series (display board)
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

/* Minimum time for each half of the shift clock, in CPU cycles (100 MHz) */
#ifndef SERIAL_OUT_HALF_PERIOD_CYCLES
#define SERIAL_OUT_HALF_PERIOD_CYCLES   40U
#endif

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Initializes the GPIO lines of the shift registers
 * @return True on success
 */
bool serial_out_INIT(void);

/**
 * @brief Shifts out one frame and latches it on the outputs
 * @param seg 7-segment bitmask (bit0 = a ... bit6 = g, bit7 = dp)
 * @param sel Active digit (0..3)
 * @param status Status LED code (0 = none, 1..3 = D1..D3)
 */
void serial_out(uint8_t seg, uint8_t sel, uint8_t status);

#endif /* SERIAL_OUT_H_ */
