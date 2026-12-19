/***************************************************************************//**
  @file     encoder.h
  @brief    Rotary encoder and push-button driver (RTOS)
 ******************************************************************************/

#ifndef ENCODER_H_
#define ENCODER_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define ENCODER_VALIDATION_MS   3U    /**< A/B edge validation window (TP1 value) */
#define BUTTON_DEBOUNCE_MS      20U   /**< Button level must be stable this long */
#define ENCODER_QUEUE_SIZE      16U   /**< Pending events before they are dropped */

/**
 * @brief Rotation directions (kept from TP1 for the application logic)
 */
enum {
    IS_LEFT,  /**< Counter-clockwise rotation */
    IS_RIGHT  /**< Clockwise rotation */
};

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief Events posted to the queue
 */
typedef enum
{
    ENC_EV_NONE = 0,
    ENC_EV_LEFT,        /**< One detent counter-clockwise */
    ENC_EV_RIGHT,       /**< One detent clockwise */
    ENC_EV_PRESS        /**< Button pressed (debounced) */
} encoder_event_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Configures pins, edge interrupts, the debounce timer and the event queue
 * @return True on success
 */
bool encoder_INIT(void);

/**
 * @brief Queue where the events are posted (for OSPendMulti())
 */
OS_Q *encoder_EventQueue(void);

/**
 * @brief Converts a message received from the queue into an event
 */
static inline encoder_event_t encoder_EventFromMsg(const void *msg)
{
    return (encoder_event_t)(uintptr_t)msg;
}

/**
 * @brief Blocks until an event arrives or the timeout expires
 * @param timeout_ticks OS ticks to wait (0 = forever)
 * @return The event, or ENC_EV_NONE on timeout
 */
encoder_event_t encoder_WaitEvent(OS_TICK timeout_ticks);

/**
 * @brief Debounced state of the button
 */
bool encoder_ButtonIsPressed(void);

/**
 * @brief Events lost because the queue was full (diagnostics)
 */
uint32_t encoder_LostEvents(void);

#endif /* ENCODER_H_ */
