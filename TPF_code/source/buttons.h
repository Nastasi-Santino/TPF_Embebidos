/***************************************************************************//**
  @file     buttons.h
  @brief    SW2 and SW3 of the FRDM-K64F (iteration 6)
  @details  SW2 (PTC6): starts or stops the demo mode.
            SW3 (PTA4): puts the system to rest at once (display off, matrix
            dimmed) without waiting for the inactivity time.
            Falling edge interrupt (the PORT dispatcher is kernel-aware); the
            bounces are ignored for 250 ms after a press. Each press posts a
            request to the application thread (App_Request()).
            PTA4 is also NMI_b and EZP_CS_b: after a reset it is the NMI
            input until the firmware makes it a GPIO (main(), first lines).
 ******************************************************************************/

#ifndef BUTTONS_H_
#define BUTTONS_H_

#include <stdbool.h>

/**
 * @brief Makes PTA4 a GPIO (no NMI). Call first thing in main().
 */
void buttons_early_init(void);

/**
 * @brief Pins and interrupts. Call from the start task (after App_Init()).
 */
bool buttons_INIT(void);

#endif /* BUTTONS_H_ */
