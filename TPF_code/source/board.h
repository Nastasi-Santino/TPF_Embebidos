/***************************************************************************//**
  @file     board.h
  @brief    Board management: pin and hardware resource allocation
  @author   Nicolás Magliola (base), Grupo 2 (TP1 / TPF RTOS)
 ******************************************************************************/

#ifndef _BOARD_H_
#define _BOARD_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "gpio.h"  /**< General Purpose Input/Output driver interface */

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/* =========================================================================
 * ON-BOARD RGB LED (FRDM-K64F)
 * ========================================================================= */

#define PIN_LED_RED     PORTNUM2PIN(PB, 22) /**< Red LED (PTB22) */
#define PIN_LED_GREEN   PORTNUM2PIN(PE, 26) /**< Green LED (PTE26) */
#define PIN_LED_BLUE    PORTNUM2PIN(PB, 21) /**< Blue LED (PTB21) */

#define LED_ACTIVE      LOW                 /**< The RGB LED is active low */

/* =========================================================================
 * ON-BOARD USER SWITCHES (not used)
 * ========================================================================= */

#define PIN_SW2         PORTNUM2PIN(PC, 6)  /**< SW2 (PTC6) */
#define PIN_SW3         PORTNUM2PIN(PA, 4)  /**< SW3 (PTA4) */

#define SW_ACTIVE       LOW
#define SW_INPUT_TYPE   INPUT_PULLUP

/* =========================================================================
 * SERIAL_OUT (two 74HC595 in series, display board) - same wiring as TP1
 * ========================================================================= */

#define PIN_SERIAL      PORTNUM2PIN(PB, 11) /**< Serial data (PTB11) */
#define PIN_SCLK        PORTNUM2PIN(PB, 2)  /**< Shift register clock (PTB2) */
#define PIN_RCLK        PORTNUM2PIN(PB, 3)  /**< Storage register / latch clock (PTB3) */
#define PIN_OE          PORTNUM2PIN(PB, 10) /**< Output enable, active low (PTB10) */

/* =========================================================================
 * ENCODER - same wiring as TP1 (all lines active low, 10k pull-ups on the board)
 * ========================================================================= */

#define PIN_SW_ENCODER  PORTNUM2PIN(PC, 11) /**< Push-button (PTC11) */
#define PIN_A_ENCODER   PORTNUM2PIN(PB, 18) /**< Channel A (PTB18) */
#define PIN_B_ENCODER   PORTNUM2PIN(PC, 10) /**< Channel B (PTC10) */

/* =========================================================================
 * CARD READER - same wiring as TP1 (5 V outputs through 1k/1k5 dividers)
 * ========================================================================= */

#define PIN_CR_ENABLE   PORTNUM2PIN(PD, 1)  /**< Card present, active low (PTD1) */
#define PIN_CR_CLOCK    PORTNUM2PIN(PD, 3)  /**< Clock (PTD3) */
#define PIN_CR_DATA     PORTNUM2PIN(PD, 2)  /**< Data, active low (PTD2) */

/* =========================================================================
 * WS2812B 8x8 LED MATRIX
 * PTD0 (FTM3_CH0) -> 74HCT245 -> 470R -> DIN of the matrix
 * ========================================================================= */

#define PIN_WS2812              PORTNUM2PIN(PD, 0)  /**< DIN of the matrix (PTD0, PCB TP6) */
#define PIN_WS2812_MUX          4U                  /**< PTD0 ALT4 = FTM3_CH0 */
#define WS2812_FTM              3U                  /**< FlexTimer module */
#define WS2812_FTM_CH_PWM       0U                  /**< PWM channel on the pin */
#define WS2812_FTM_CH_TRIGGER   1U                  /**< Software compare: DMA trigger (no pin) */
#define WS2812_DMA_CH           0U                  /**< eDMA channel */

/* ---- Matrix geometry and wiring order ----
 * Logical coordinates: col 0..7 left to right, row 0..7 bottom to top.
 * FIRST_LED_TOP/RIGHT: corner of the first LED (DIN). LINES_ARE_COLUMNS:
 * the chain runs along columns. SERPENTINE: zigzag wiring. */
#define MATRIX_COLS                 8U
#define MATRIX_ROWS                 8U
#ifndef MATRIX_FIRST_LED_TOP
#define MATRIX_FIRST_LED_TOP        0
#endif
#ifndef MATRIX_FIRST_LED_RIGHT
#define MATRIX_FIRST_LED_RIGHT      1
#endif
#ifndef MATRIX_LINES_ARE_COLUMNS
#define MATRIX_LINES_ARE_COLUMNS    0
#endif
#ifndef MATRIX_SERPENTINE
#define MATRIX_SERPENTINE           0
#endif

#define WS2812_LED_COUNT            (MATRIX_COLS * MATRIX_ROWS)

/* ---- Matrix power ---- */
#ifndef MATRIX_SUPPLY_EXTERNAL
#define MATRIX_SUPPLY_EXTERNAL      0
#endif
#if MATRIX_SUPPLY_EXTERNAL
#define WS2812_CURRENT_LIMIT_MA     2000U
#else
#define WS2812_CURRENT_LIMIT_MA     300U
#endif

/* ---- Protocol ---- */
#define WS2812_RESET_US             300U

/* ---- Optional presence detection (hotplug, TPF desirable 3.3.e) ---- */
/* #define WS2812_PIN_FEEDBACK PIN_TP_SPARE2 */    /* TP9 = PTB19 */

/* =========================================================================
 * TEST POINTS (PCB TP1..TP10)
 *   TP1 TP_ISR : any instrumented ISR running
 *   TP2 TP_CPU : CPU not idle (duty cycle = CPU usage)
 *   TP3 TP_APP : App thread running
 *   TP4 TP_VIS : Vis thread running
 *   TP5 TP_DMA : matrix frame in progress
 *   TP6 / TP7  : matrix data at 3.3 V / 5 V (no GPIO)
 * ========================================================================= */

#define PIN_TP_ISR      PORTNUM2PIN(PB, 23) /**< TP1 (PTB23) */
#define PIN_TP_CPU      PORTNUM2PIN(PC, 9)  /**< TP2 (PTC9) */
#define PIN_TP_APP      PORTNUM2PIN(PC, 0)  /**< TP3 (PTC0) */
#define PIN_TP_VIS      PORTNUM2PIN(PC, 7)  /**< TP4 (PTC7) */
#define PIN_TP_DMA      PORTNUM2PIN(PC, 5)  /**< TP5 (PTC5) */
#define PIN_TP_SPARE1   PORTNUM2PIN(PB, 9)  /**< TP8 (PTB9) */
#define PIN_TP_SPARE2   PORTNUM2PIN(PB, 19) /**< TP9 (PTB19) FTM2_CH1 capable */
#define PIN_TP_SPARE3   PORTNUM2PIN(PC, 1)  /**< TP10 (PTC1) FTM0_CH0: matrix fallback */

/* =========================================================================
 * PIT CHANNELS (SysTick belongs to uC/OS-III, so the TP1 PISR is replaced)
 * ========================================================================= */

#define PIT_CH_DISPLAY      0U  /**< 7-segment multiplexing and brightness PWM */
#define PIT_CH_INPUT        1U  /**< 1 ms encoder/button debounce, only while needed */
#define PIT_CH_TIMESTAMP    2U  /**< Free-running counter for time stamps (keeps counting during WFI) */

/* =========================================================================
 * NVIC PRIORITIES (0 = highest, 15 = lowest)
 * SysTick and PendSV are set by the OS port
 * ========================================================================= */

#define IRQ_PRIO_CARD_READER    1U  /**< PORTD: card clock edges must not be missed */
#define IRQ_PRIO_DISPLAY        2U  /**< PIT0: display refresh (no OS calls) */
#define IRQ_PRIO_INPUT          3U  /**< PORTB, PORTC, PIT1: same level, so the encoder ISRs never nest */
#define IRQ_PRIO_FLASH          4U  /**< FTFE command complete */
#define IRQ_PRIO_DMA            5U  /**< DMA major loop complete (end of a matrix frame) */
#define IRQ_PRIO_DMA_ERROR      5U  /**< DMA configuration or bus error */
#define IRQ_PRIO_FTM            5U  /**< FTM overflow/capture (not used by the matrix) */
#define IRQ_PRIO_UART           6U  /**< UART0 console (RX/TX FIFO): human speed */
#define IRQ_PRIO_WATCHDOG       0U  /**< WDOG "breadcrumb" interrupt, ~5 us before the watchdog reset */

/* =========================================================================
 * CONSOLE (UART0 -> OpenSDA virtual COM port, 115200 8N1)
 * ========================================================================= */

#define CONSOLE_UART            0U
#define CONSOLE_BAUDRATE        115200U


/*******************************************************************************
 ******************************************************************************/

#endif /* _BOARD_H_ */
