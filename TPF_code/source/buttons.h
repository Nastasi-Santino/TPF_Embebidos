/***************************************************************************//**
  @file     buttons.h
  @brief    SW2 and SW3 of the FRDM-K64F
 ******************************************************************************/

#ifndef BUTTONS_H_
#define BUTTONS_H_

#include <stdbool.h>

/**
 * @brief Makes PTA4 a GPIO (no NMI)
 */
void buttons_early_init(void);

/**
 * @brief Pins and interrupts
 */
bool buttons_INIT(void);

#endif /* BUTTONS_H_ */
