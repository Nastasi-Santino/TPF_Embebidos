/***************************************************************************//**
  @file     pit.h
  @brief    Periodic Interrupt Timer (PIT) driver
  @details  Replaces the TP1 PISR: SysTick is now the uC/OS-III tick, so the
            hardware timing needed by the drivers (display multiplexing and
            encoder debouncing) comes from the PIT. Each channel has its own
            interrupt line and NVIC priority. The channel may be declared
            kernel-aware (its callback is allowed to call OSxxxPost()) or not
            (short ISR, no OS calls, minimum latency).
 ******************************************************************************/

#ifndef PIT_H_
#define PIT_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define PIT_CHANNELS        4U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** Callback executed in interrupt context on every period */
typedef void (*pit_callback_t)(void);

typedef struct
{
    uint32_t       period_us;   /**< Initial period in microseconds */
    pit_callback_t callback;    /**< Function executed on every timeout */
    uint8_t        irq_prio;    /**< NVIC priority (0..15) */
    bool           os_aware;    /**< true: ISR wrapped with OSIntEnter()/OSIntExit() */
} pit_config_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Configures a channel. The channel is left stopped.
 * @return false on invalid arguments.
 */
bool pitInit(uint8_t ch, const pit_config_t *config);

/**
 * @brief Starts (or restarts from zero) a channel with its current period.
 */
void pitStart(uint8_t ch);

/**
 * @brief Stops a channel and discards any pending timeout.
 */
void pitStop(uint8_t ch);

/**
 * @brief Restarts the channel with a new period, counting from now.
 * @details Intended to be called from the channel's own callback to schedule
 *          the next event with a variable delay.
 */
void pitRestartUs(uint8_t ch, uint32_t period_us);

/**
 * @brief true if the channel is running.
 */
bool pitIsRunning(uint8_t ch);

#endif /* PIT_H_ */
