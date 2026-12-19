/***************************************************************************//**
  @file     board.h
  @brief    Board management: pin and hardware resource allocation
  @author   Nicolás Magliola (base), Grupo 2 (TP1 / TPF RTOS)
  @details  TPF PCB (FRDM-K64F shield). Test points are named as on the PCB
            (TP1..TP10). Every on-chip resource used by a driver (PIT channel,
            FTM, DMA channel, NVIC priority) is assigned here, in one place.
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

#define PIN_LED_RED     PORTNUM2PIN(PB, 22) /**< Red LED   (PTB22) */
#define PIN_LED_GREEN   PORTNUM2PIN(PE, 26) /**< Green LED (PTE26) */
#define PIN_LED_BLUE    PORTNUM2PIN(PB, 21) /**< Blue LED  (PTB21) */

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
#define PIN_A_ENCODER   PORTNUM2PIN(PB, 18) /**< Channel A   (PTB18) */
#define PIN_B_ENCODER   PORTNUM2PIN(PC, 10) /**< Channel B   (PTC10) */

/* =========================================================================
 * CARD READER - same wiring as TP1 (5 V outputs through 1k/1k5 dividers)
 * ========================================================================= */

#define PIN_CR_ENABLE   PORTNUM2PIN(PD, 1)  /**< Card present, active low (PTD1) */
#define PIN_CR_CLOCK    PORTNUM2PIN(PD, 3)  /**< Clock (PTD3) */
#define PIN_CR_DATA     PORTNUM2PIN(PD, 2)  /**< Data, active low (PTD2) */

/* =========================================================================
 * WS2812B 8x8 LED MATRIX (TPF)
 *   PTD0 (FTM3_CH0) -> 74HCT245 B1 (pin 18, 4k7 pull-down) -> A1 (pin 2, 5 V)
 *   -> 470R -> DIN of the matrix (J4). DIR and /OE tied to GND.
 *
 *   FTM3 runs in edge-aligned PWM at ~800 kHz (1.26 us per bit):
 *     - WS2812_FTM_CH_PWM drives the pin: one PWM period per bit, the duty
 *       cycle (CnV) encodes the bit (T0H / T1H).
 *     - WS2812_FTM_CH_TRIGGER is a software compare (it does NOT use its pin,
 *       PTD1 stays the card reader GPIO). Its match early in every period
 *       requests the DMA, which writes the next bit's CnV. Because the
 *       request happens in every period, zero-duty periods (the reset at the
 *       end of the frame) also keep the DMA running.
 *   Alternative (if PTD0 failed on the PCB): TP10 = PTC1 = FTM0_CH0 (ALT4).
 *   Bridge TP10 to U3 pin 18 and use WS2812_FTM 0, PWM ch 0, trigger ch 1.
 * ========================================================================= */

#define PIN_WS2812              PORTNUM2PIN(PD, 0)  /**< DIN of the matrix (PTD0, PCB TP6) */
#define PIN_WS2812_MUX          4U                  /**< PTD0 ALT4 = FTM3_CH0 */
#define WS2812_FTM              3U                  /**< FlexTimer module */
#define WS2812_FTM_CH_PWM       0U                  /**< PWM channel on the pin */
#define WS2812_FTM_CH_TRIGGER   1U                  /**< Software compare: DMA trigger (no pin) */
#define WS2812_DMA_CH           0U                  /**< eDMA channel */

/* ---- Matrix geometry and wiring order --------------------------------------
 * The firmware draws in logical coordinates: column 0..7 from LEFT to RIGHT
 * (TPF columns 1..8) and row 0..7 from BOTTOM to TOP (occupancy grows
 * upwards). These four switches describe how the LED chain runs on the
 * module; they are set once in the lab with the boot self-test (LEEME):
 *   MATRIX_FIRST_LED_TOP     1: the first LED (DIN) is on the top edge
 *   MATRIX_FIRST_LED_RIGHT   1: the first LED is on the right edge
 *   MATRIX_LINES_ARE_COLUMNS 1: consecutive LEDs run along a column
 *                            0: consecutive LEDs run along a row
 *   MATRIX_SERPENTINE        1: every other line runs backwards (zigzag)
 *                            0: every line starts on the same side
 */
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

/* ---- Matrix power ------------------------------------------------------------
 * J6 selects the supply of the matrix: +5 V of the FRDM (USB) or the
 * external supply (J5). The driver estimates the current of every frame and
 * dims the whole frame if it would exceed WS2812_CURRENT_LIMIT_MA (LEDs plus
 * the quiescent current of the 64 controllers).
 *   MATRIX_SUPPLY_EXTERNAL 0: FRDM 5 V from USB (shared with the board): 300 mA
 *   MATRIX_SUPPLY_EXTERNAL 1: external 5 V supply (J5, >= 2 A): 2000 mA
 */
#ifndef MATRIX_SUPPLY_EXTERNAL
#define MATRIX_SUPPLY_EXTERNAL      0
#endif
#if MATRIX_SUPPLY_EXTERNAL
#define WS2812_CURRENT_LIMIT_MA     2000U
#else
#define WS2812_CURRENT_LIMIT_MA     300U
#endif

/* ---- Protocol ------------------------------------------------------------------
 * Low time that latches the frame. The WS2812B datasheet of the course asks
 * for >= 50 us; newer WS2812B (V5) and WS2813 need >= 280 us. 300 us works
 * with all of them and only adds 0.25 ms to each 2 ms frame.
 */
#define WS2812_RESET_US             300U

/* ---- Optional presence detection (hotplug, TPF desirable 3.3.e) ------------
 * Needs one wire: DOUT of the LAST LED of the module -> divider 10k / 20k
 * (5 V -> 3.3 V) -> the pin below. The driver sends 24 extra bits after the
 * 64 LEDs; if the matrix is there, they come out of DOUT and set the port
 * flag of the pin (no interrupt). Leave it undefined without the wire.
 */
/* #define WS2812_PIN_FEEDBACK      PIN_TP_SPARE2 */    /* TP9 = PTB19 */

/* =========================================================================
 * TEST POINTS (PCB TP1..TP10)
 *   TP1 TP_ISR : high while any instrumented ISR runs (nesting aware).
 *   TP2 TP_CPU : high while the CPU is NOT idle (any ISR or any task other
 *                than the OS idle task). Its duty cycle is the CPU usage.
 *   TP3 TP_APP : high while the App thread is the running task.
 *   TP4 TP_VIS : high while the Vis thread is the running task.
 *   TP5 TP_DMA : high while a frame for the matrix is being transferred.
 *   TP6        : PTD0 net (FTM3_CH0, 3.3 V), no GPIO.
 *   TP7        : 74HCT245 output A1 (5 V, before the 470R), no GPIO.
 *   TP8..TP10  : spare GPIOs, configured as outputs at low level.
 * ========================================================================= */

#define PIN_TP_ISR      PORTNUM2PIN(PB, 23) /**< TP1  (PTB23) */
#define PIN_TP_CPU      PORTNUM2PIN(PC, 9)  /**< TP2  (PTC9) */
#define PIN_TP_APP      PORTNUM2PIN(PC, 0)  /**< TP3  (PTC0) */
#define PIN_TP_VIS      PORTNUM2PIN(PC, 7)  /**< TP4  (PTC7) */
#define PIN_TP_DMA      PORTNUM2PIN(PC, 5)  /**< TP5  (PTC5) */
#define PIN_TP_SPARE1   PORTNUM2PIN(PB, 9)  /**< TP8  (PTB9) */
#define PIN_TP_SPARE2   PORTNUM2PIN(PB, 19) /**< TP9  (PTB19)  FTM2_CH1 capable */
#define PIN_TP_SPARE3   PORTNUM2PIN(PC, 1)  /**< TP10 (PTC1) FTM0_CH0: matrix fallback */

/* =========================================================================
 * PIT CHANNELS (SysTick belongs to uC/OS-III, so the TP1 PISR is replaced)
 * ========================================================================= */

#define PIT_CH_DISPLAY      0U  /**< 7-segment multiplexing and brightness PWM */
#define PIT_CH_INPUT        1U  /**< 1 ms encoder/button debounce, only while needed */
#define PIT_CH_TIMESTAMP    2U  /**< Iteration 6: free-running 32-bit counter (bus clock), no IRQ.
                                     Time stamps of the trace and of the CPU/sleep accounting:
                                     it keeps counting while the core sleeps (WFI), the DWT does not */

/* =========================================================================
 * NVIC PRIORITIES (0 = highest, 15 = lowest). SysTick uses 0 (OS port) and
 * PendSV uses the lowest level (OS port). The OS disables ALL interrupts in
 * its critical sections (PRIMASK), so any of these may call OS post services.
 *
 * The bits of the matrix are paced by hardware (FTM + DMA, no CPU), so its
 * interrupts only report the end of a frame: lowest application level.
 * ========================================================================= */

#define IRQ_PRIO_CARD_READER    1U  /**< PORTD: card clock edges must not be missed */
#define IRQ_PRIO_DISPLAY        2U  /**< PIT0: display refresh (no OS calls) */
#define IRQ_PRIO_INPUT          3U  /**< PORTB, PORTC and PIT1: SAME level on purpose,
                                         so encoder ISRs never preempt each other */
#define IRQ_PRIO_FLASH          4U  /**< FTFE command complete */
#define IRQ_PRIO_DMA            5U  /**< DMA major loop complete (end of a matrix frame) */
#define IRQ_PRIO_DMA_ERROR      5U  /**< DMA configuration or bus error */
#define IRQ_PRIO_FTM            5U  /**< FTM overflow/capture (not used by the matrix) */
#define IRQ_PRIO_UART           6U  /**< Iteration 6: UART0 console (RX/TX FIFO): human speed */
#define IRQ_PRIO_WATCHDOG       0U  /**< Iteration 6: WDOG "breadcrumb" interrupt, ~5 us before the
                                         watchdog reset. Highest level: it must preempt any ISR
                                         that hangs (it never calls the OS) */

/* =========================================================================
 * ITERATION 6: CONSOLE (UART0 -> OpenSDA -> virtual COM port over the same
 * USB cable used to debug). PTB16 = UART0_RX, PTB17 = UART0_TX (ALT3).
 * Terminal: 115200 8N1, no flow control, local echo off.
 * ========================================================================= */

#define CONSOLE_UART            0U
#define CONSOLE_BAUDRATE        115200U


/*******************************************************************************
 ******************************************************************************/

#endif /* _BOARD_H_ */
