/***************************************************************************//**
  @file     uart.h
  @brief    UART driver (TP2 of the group) adapted to uC/OS-III (iteration 6)
  @details  Same API as the TP2 driver (UART_init with UART_config_t,
            UART_write, UART_read, UART_words_received, UART_tx_busy), same
            register handling and the same circular buffers. What changes:

            RTOS ADAPTATION
              - The ISR is kernel-aware (ISR_OS_ENTER/EXIT) and signals the
                tasks: rx semaphore when bytes arrive, tx semaphore when
                there is room again in the transmit buffer.
              - Waiting blocks the TASK, never the CPU: UART_read() pends on
                the rx semaphore with a timeout; UART_write() pends when the
                transmit buffer is full instead of overwriting it.
              - UART_write() is thread-safe: a mutex per UART keeps the text
                of two tasks from interleaving.
              - UART_rx_semaphore() lets a task wait on the UART and on
                other kernel objects at once (OSPendMulti), like the console.
              - UART_init() creates kernel objects: call it from a task
                (after OSInit()).

            BUGS OF THE TP2 VERSION FIXED HERE
              1. Baud rate fraction: BRFA was computed as 4*clk/baud - 32*SBR;
                 the fine adjust is in 1/32 of the divider, so it is
                 2*clk/baud - 32*SBR (at 115200 baud the error went from
                 -0.45 % to +0.006 %; it worked by luck).
              2. UART_write() did not check for room: more than 100 pending
                 bytes overwrote data not yet sent.
              3. Index update in two steps (++ then wrap): for an instant the
                 ISR could see load == LENGTH and send the whole buffer again
                 (non-FIFO mode). Now every index is written once.
              4. TX FIFO depth hard-coded to 8 (UART2..5 have a 1-entry
                 FIFO): now read from PFIFO.TXFIFOSIZE.
              5. RX: with the FIFO, one byte was left in it on purpose and the
                 idle-line interrupt read the rest; reading D with the FIFO
                 empty sets RXUF and the IDLE flag was not cleared (interrupt
                 storm). Now RWFIFO = 1 (one interrupt as soon as a byte
                 arrives; at 115200 baud a byte every 87 us, irrelevant for
                 the CPU) and no idle-line interrupt.
              6. RX buffer overflow and line errors (OR, FE, NF, PF) are
                 counted instead of silently corrupting the buffer.
              7. UART_tx_busy() looked only at TIE: the last bytes could
                 still be in the FIFO or the shifter. Now it checks TC.
              8. The baud rate uses the real clocks (SystemCoreClock and the
                 bus divider) instead of the __CORE_CLOCK__ constant.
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

/** Counters (for the console and for debugging) */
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
 * @brief Configures a UART, its pins and (non-blocking modes) its interrupt
 *        and kernel objects.
 * @note  Call from a task (after OSInit()).
 * @return false if the arguments are invalid, it was already initialized or
 *         a kernel object could not be created.
 */
bool UART_init(UART_config_t config);

/**
 * @brief Queues bytes for transmission.
 * @details Non-blocking mode: copies into the transmit buffer and returns;
 *          if the buffer is full the TASK waits (up to 1 s each time) until
 *          the ISR makes room. Thread-safe.
 * @return true if every byte was queued (false: timeout or not initialized).
 */
bool UART_write(uint8_t UART_num, const uint8_t * words, uint16_t length);

/**
 * @brief Reads up to `length` received bytes.
 * @param timeout Ticks to wait for the first byte (0 = forever) if none is
 *        waiting. Non-blocking mode only; the polled mode waits for all of them.
 * @return Number of bytes copied (0 on timeout).
 */
uint16_t UART_read(uint8_t UART_num, uint8_t * words, uint16_t length, OS_TICK timeout);

/**
 * @brief Bytes waiting in the receive buffer.
 */
uint16_t UART_words_received(uint8_t UART_num);

/**
 * @brief true while something is still being transmitted (buffer, FIFO or shifter).
 */
bool UART_tx_busy(uint8_t UART_num);

/**
 * @brief Waits (blocking the task) until everything was transmitted.
 * @param timeout Ticks (0 = forever).
 * @return false on timeout.
 */
bool UART_flush(uint8_t UART_num, OS_TICK timeout);

/**
 * @brief Semaphore posted by the ISR when bytes arrive (for OSPendMulti).
 */
OS_SEM *UART_rx_semaphore(uint8_t UART_num);

/**
 * @brief Copy of the counters.
 */
void UART_stats(uint8_t UART_num, UART_stats_t *stats);

#endif /* UART_H_ */
