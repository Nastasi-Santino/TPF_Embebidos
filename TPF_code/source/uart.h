/***************************************************************************//**
  @file     uart.h
  @brief    UART driver (TP2 of the group) adapted to uC/OS-III
 ******************************************************************************/

#ifndef UART_H_
#define UART_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdbool.h>
#include <stdint.h>
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define UART_COUNT              6U
#define UART_TX_BUFFER_SIZE     512U    /**< Power of 2 */
#define UART_RX_BUFFER_SIZE     128U    /**< Power of 2 */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

enum{
    UART_0,
    UART_1,
    UART_2,
    UART_3,
    UART_4,
    UART_5
};

enum{
    RECEIVE,
    TRANSMIT,
    RECEIVE_AND_TRANSMIT
};

enum{
    EIGHT_BIT_DATA,
    NINE_BIT_DATA
};

enum{
    ONE_BIT_STOP,
    TWO_BIT_STOP
};

enum{
    NO_PARITY,
    ODD_PARITY,
    EVEN_PARITY
};

enum{
    LSB_FIRST,
    MSB_FIRST
};

enum{
    BLOCKING_UART,          /**< Polled: busy-waits on the flags (only for code without the RTOS) */
    NON_BLOCKING_UART       /**< Interrupts + buffers + kernel objects (the RTOS way) */
};

typedef struct{
    uint8_t UART_num;
    uint8_t mode;
    uint8_t data_length;
    uint8_t stop_length;
    uint8_t parity;
    uint8_t first_bit;
    uint32_t baudrate;
    bool use_hw_fifo;
    bool receive_blocking;
    bool transmit_blocking;
    uint8_t irq_priority;   /**< New: NVIC priority of the RX/TX interrupt (0..15) */
}UART_config_t;

/* Counters (for the console and for debugging) */
typedef struct{
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t rx_overflows;  /**< Bytes lost: receive buffer full */
    uint32_t overruns;      /**< S1.OR: hardware FIFO full (the ISR was late) */
    uint32_t framing;       /**< S1.FE */
    uint32_t noise;         /**< S1.NF */
    uint32_t parity;        /**< S1.PF */
}UART_stats_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Configures a UART, its pins, interrupt and kernel objects
 * @return false if the arguments are invalid or init failed
 */
bool UART_init(UART_config_t config);

/**
 * @brief Queues bytes for transmission
 * @return True if every byte was queued (false: timeout or not initialized)
 */
bool UART_write(uint8_t UART_num, const uint8_t * words, uint16_t length);

/**
 * @brief Reads up to `length` received bytes
 * @param timeout Ticks to wait for the first byte (0 = forever) if none is waiting
 * @return Number of bytes copied (0 on timeout)
 */
uint16_t UART_read(uint8_t UART_num, uint8_t * words, uint16_t length, OS_TICK timeout);

/**
 * @brief Bytes waiting in the receive buffer
 */
uint16_t UART_words_received(uint8_t UART_num);

/**
 * @brief True while something is still being transmitted (buffer, FIFO or shifter)
 */
bool UART_tx_busy(uint8_t UART_num);

/**
 * @brief Waits (blocking the task) until everything was transmitted
 * @param timeout Ticks (0 = forever)
 * @return False on timeout
 */
bool UART_flush(uint8_t UART_num, OS_TICK timeout);

/**
 * @brief Semaphore posted by the ISR when bytes arrive (for OSPendMulti)
 */
OS_SEM *UART_rx_semaphore(uint8_t UART_num);

/**
 * @brief Copy of the counters
 */
void UART_stats(uint8_t UART_num, UART_stats_t *stats);

#endif /* UART_H_ */
