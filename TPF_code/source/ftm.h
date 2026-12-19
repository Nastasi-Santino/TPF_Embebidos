/***************************************************************************//**
  @file     ftm.h
  @brief    FlexTimer (FTM) driver (K64F), uC/OS-III aware
  @author   Grupo 2 (TP3 driver adapted to the TPF)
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

/* Called in interrupt context with the captured counter value */
typedef void (*FTM_capture_callback_t)(uint16_t timestamp);

/* Called in interrupt context every `periods` counter overflows */
typedef void (*FTM_overflow_callback_t)(void);

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/* ---------------------------------------------------------------- module */

/**
 * @brief Configures a module
 * @return False on invalid arguments or if the module was already configured
 */
bool FTM_init(const FTM_config_t *config);

/**
 * @brief Starts the counter (clock source selected in FTM_init())
 */
bool FTM_enable(uint8_t ftm_num);

/**
 * @brief Stops the counter
 */
bool FTM_disable(uint8_t ftm_num);

/**
 * @brief Loads the counter with CNTIN: the next period starts from scratch
 */
bool FTM_reset_counter(uint8_t ftm_num);

/* --------------------------------------------------------------- channels */

/**
 * @brief Edge or center aligned PWM (per FTM_config_t.count_mode) on a pin
 * @param pin Pin (PORTNUM2PIN) where the channel is available
 * @param mux PORT mux alternative of the FTM channel on that pin
 */
bool FTM_configure_pwm(uint8_t ftm_num, uint8_t channel, FTM_pwm_polarity_t polarity,
                       uint16_t initial_ticks, uint8_t pin, uint8_t mux);

/**
 * @brief Output compare used as an internal event (e.g. to pace a DMA)
 */
bool FTM_configure_compare(uint8_t ftm_num, uint8_t channel, uint16_t ticks);

/**
 * @brief Input capture from a pin or (FTM1/FTM2 channel 0) a comparator
 * @param pin FTM_NO_PIN when the source is a comparator
 */
bool FTM_configure_input_capture(uint8_t ftm_num, uint8_t channel, FTM_capture_source_t source,
                                 FTM_capture_edge_t edge, uint8_t pin, uint8_t mux);

/**
 * @brief Writes CnV (PWM duty in ticks, or compare value)
 */
bool FTM_set_value(uint8_t ftm_num, uint8_t channel, uint16_t ticks);

/**
 * @brief Clears the channel flag (CHF)
 */
bool FTM_clear_flag(uint8_t ftm_num, uint8_t channel);

/**
 * @brief true: the channel event requests a DMA transfer (no interrupt)
 */
bool FTM_enable_dma_request(uint8_t ftm_num, uint8_t channel, bool enable);

/**
 * @brief DMAMUX request source of a channel (0 if invalid)
 */
uint8_t FTM_dma_request_source(uint8_t ftm_num, uint8_t channel);

/**
 * @brief Address of the channel CnV register (DMA destination), NULL if invalid
 */
volatile uint32_t *FTM_value_address(uint8_t ftm_num, uint8_t channel);

/* -------------------------------------------------------------- callbacks */

/**
 * @brief Interrupt on every capture of the channel
 */
bool FTM_set_capture_callback(uint8_t ftm_num, uint8_t channel, FTM_capture_callback_t callback);

/**
 * @brief Interrupt every `periods` overflows (1..32)
 */
bool FTM_set_overflow_callback(uint8_t ftm_num, uint8_t periods, FTM_overflow_callback_t callback);

#endif /* FTM_H_ */
