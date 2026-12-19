/***************************************************************************//**
  @file     pit.h
  @brief    Periodic Interrupt Timer (PIT) driver
 ******************************************************************************/

#ifndef PIT_H_
#define PIT_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include "hardware.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define PIT_CHANNELS        4U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/* Callback executed in interrupt context on every period */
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
 * @brief Configures a channel
 * @return False on invalid arguments
 */
bool pitInit(uint8_t ch, const pit_config_t *config);

/**
 * @brief Starts (or restarts from zero) a channel with its current period
 */
void pitStart(uint8_t ch);

/**
 * @brief Stops a channel and discards any pending timeout
 */
void pitStop(uint8_t ch);

/**
 * @brief Restarts the channel with a new period, counting from now
 */
void pitRestartUs(uint8_t ch, uint32_t period_us);

/**
 * @brief True if the channel is running
 */
bool pitIsRunning(uint8_t ch);

/**
 * @brief Starts a channel as a free-running 32-bit down-counter (LDVAL = 0xFFFFFFFF, no interrupt)
 * @return The counter frequency in Hz (bus clock), 0 on error
 */
uint32_t pitFreeRunStart(uint8_t ch);

/**
 * @brief Ticks elapsed since pitFreeRunStart() (wraps every 2^32 ticks)
 */
static inline uint32_t pitFreeRunCount(uint8_t ch)
{
    return ~PIT->CHANNEL[ch].CVAL;      /* The counter runs 0xFFFFFFFF .. 0 */
}

#endif /* PIT_H_ */
