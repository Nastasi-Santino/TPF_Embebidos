/***************************************************************************//**
  @file     ftm.h
  @brief    FlexTimer (FTM) driver (K64F), uC/OS-III aware
  @author   Grupo 2 (TP3 driver adapted to the TPF)
  @details  Per module: clock, prescaler, modulo, count mode, update mode and
            interrupt settings. Per channel: edge/center aligned PWM with its
            pin, software compare (no pin), input capture, and DMA requests.

            Update mode (how a new CnV / MOD reaches the counter logic):
              - FTM_UPDATE_PERIOD_END (FTMEN = 0, "TPM compatible"): a write
                takes effect when the counter wraps (end of the current PWM
                period), or immediately while the counter is stopped. This is
                what a DMA that writes one CnV per period needs: no software
                synchronization, the timing is set by the hardware.
              - FTM_UPDATE_SOFTWARE_SYNC (FTMEN = 1, as in TP3): writes stay in
                the buffer until FTM_set_value() issues a software sync; they
                are loaded at the next counter maximum.

            DMA: FTM_enable_dma_request() makes the channel event (CHF) request
            a DMA transfer instead of an interrupt. FTM_dma_request_source()
            gives the DMAMUX source and FTM_value_address() the CnV address to
            use as destination.

            RTOS: the module interrupt (overflow and capture callbacks) can be
            declared kernel-aware (os_aware) so the callbacks may post to a
            task. Read-modify-writes of registers shared with the interrupt
            (SC) are done with interrupts disabled. Configuration functions
            require the counter stopped and are meant for initialization;
            FTM_set_value(), FTM_enable()/FTM_disable(), FTM_clear_flag() may
            be used from tasks and ISRs.
 ******************************************************************************/

#ifndef FTM_H_
#define FTM_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdbool.h>
#include <stdint.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define FTM_COUNT       4U
#define FTM_NO_PIN      0xFFU   /**< Capture from a comparator: no pin to route */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    FTM_CLOCK_SYSTEM = 1,       /**< Bus clock (50 MHz) */
    FTM_CLOCK_FIXED,            /**< MCGFFCLK */
    FTM_CLOCK_EXTERNAL
} FTM_clock_t;

typedef enum
{
    FTM_PRESCALER_1 = 0,
    FTM_PRESCALER_2,
    FTM_PRESCALER_4,
    FTM_PRESCALER_8,
    FTM_PRESCALER_16,
    FTM_PRESCALER_32,
    FTM_PRESCALER_64,
    FTM_PRESCALER_128
} FTM_prescaler_t;

typedef enum
{
    FTM_COUNT_UP,               /**< Edge aligned: period = MOD + 1 ticks */
    FTM_COUNT_UP_DOWN           /**< Center aligned: period = 2 * MOD ticks */
} FTM_count_mode_t;

typedef enum
{
    FTM_UPDATE_PERIOD_END,      /**< FTMEN = 0: CnV/MOD writes apply at the end of the period */
    FTM_UPDATE_SOFTWARE_SYNC    /**< FTMEN = 1: CnV/MOD writes apply after a software sync */
} FTM_update_t;

typedef struct
{
    uint8_t          ftm_num;   /**< 0..3 */
    FTM_clock_t      clock;
    FTM_prescaler_t  prescaler;
    FTM_count_mode_t count_mode;
    uint16_t         modulo;    /**< MOD */
    FTM_update_t     update;
    uint8_t          irq_prio;  /**< NVIC priority of the module interrupt (0..15) */
    bool             os_aware;  /**< true: callbacks may call OS post services */
} FTM_config_t;

typedef enum
{
    FTM_PWM_HIGH_TRUE,          /**< High for CnV ticks, then low (idle level: low) */
    FTM_PWM_LOW_TRUE            /**< Low for CnV ticks, then high (idle level: high) */
} FTM_pwm_polarity_t;

typedef enum
{
    FTM_CAPTURE_RISING,
    FTM_CAPTURE_FALLING,
    FTM_CAPTURE_BOTH
} FTM_capture_edge_t;

typedef enum
{
    FTM_CAPTURE_PIN,
    FTM_CAPTURE_CMP0,           /**< FTM1/FTM2 channel 0 only */
    FTM_CAPTURE_CMP1            /**< FTM1/FTM2 channel 0 only */
} FTM_capture_source_t;

/** Called in interrupt context with the captured counter value. */
typedef void (*FTM_capture_callback_t)(uint16_t timestamp);

/** Called in interrupt context every `periods` counter overflows. */
typedef void (*FTM_overflow_callback_t)(void);

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/* ---------------------------------------------------------------- module */

/**
 * @brief Configures a module. The counter is left stopped (FTM_enable()).
 * @return false on invalid arguments or if the module was already configured.
 */
bool FTM_init(const FTM_config_t *config);

/**
 * @brief Starts the counter (clock source selected in FTM_init()).
 */
bool FTM_enable(uint8_t ftm_num);

/**
 * @brief Stops the counter. The channel outputs keep their current level.
 */
bool FTM_disable(uint8_t ftm_num);

/**
 * @brief Loads the counter with CNTIN: the next period starts from scratch.
 */
bool FTM_reset_counter(uint8_t ftm_num);

/* --------------------------------------------------------------- channels */

/**
 * @brief Edge or center aligned PWM (per FTM_config_t.count_mode) on a pin.
 * @param pin   Pin (PORTNUM2PIN) where the channel is available.
 * @param mux   PORT mux alternative of the FTM channel on that pin.
 * @details The output is first initialized to its idle level (OUTINIT) and
 *          only then routed to the pin, so the pin never shows a glitch.
 * @note  The counter must be stopped.
 */
bool FTM_configure_pwm(uint8_t ftm_num, uint8_t channel, FTM_pwm_polarity_t polarity,
                       uint16_t initial_ticks, uint8_t pin, uint8_t mux);

/**
 * @brief Output compare used only as an internal event: CHF is set every
 *        time the counter reaches `ticks` (e.g. to pace a DMA). The channel
 *        pin is NOT routed to the FTM (it keeps its GPIO or other function).
 * @note  The counter must be stopped.
 */
bool FTM_configure_compare(uint8_t ftm_num, uint8_t channel, uint16_t ticks);

/**
 * @brief Input capture from a pin or (FTM1/FTM2 channel 0) a comparator.
 * @param pin   FTM_NO_PIN when the source is a comparator.
 * @note  The counter must be stopped and the module in FTM_COUNT_UP.
 */
bool FTM_configure_input_capture(uint8_t ftm_num, uint8_t channel, FTM_capture_source_t source,
                                 FTM_capture_edge_t edge, uint8_t pin, uint8_t mux);

/**
 * @brief Writes CnV (PWM duty in ticks, or compare value). It takes effect
 *        according to the update mode of the module (FTM_update_t).
 */
bool FTM_set_value(uint8_t ftm_num, uint8_t channel, uint16_t ticks);

/**
 * @brief Clears the channel flag (CHF). Needed before enabling a DMA paced by
 *        a channel that kept matching while no transfer was running.
 */
bool FTM_clear_flag(uint8_t ftm_num, uint8_t channel);

/**
 * @brief true: the channel event requests a DMA transfer (no interrupt).
 */
bool FTM_enable_dma_request(uint8_t ftm_num, uint8_t channel, bool enable);

/**
 * @brief DMAMUX request source of a channel (0 if invalid).
 */
uint8_t FTM_dma_request_source(uint8_t ftm_num, uint8_t channel);

/**
 * @brief Address of the channel CnV register (DMA destination), NULL if invalid.
 */
volatile uint32_t *FTM_value_address(uint8_t ftm_num, uint8_t channel);

/* -------------------------------------------------------------- callbacks */

/**
 * @brief Interrupt on every capture of the channel.
 */
bool FTM_set_capture_callback(uint8_t ftm_num, uint8_t channel, FTM_capture_callback_t callback);

/**
 * @brief Interrupt every `periods` overflows (1..32). More than 1 needs
 *        FTM_UPDATE_SOFTWARE_SYNC (as used in TP3).
 * @note  The counter must be stopped.
 */
bool FTM_set_overflow_callback(uint8_t ftm_num, uint8_t periods, FTM_overflow_callback_t callback);

#endif /* FTM_H_ */
