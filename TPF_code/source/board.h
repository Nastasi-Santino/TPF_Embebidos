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
 * SERIAL_OUT (two 74HC595 in series) - same wiring as TP1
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
 * CARD READER - same wiring as TP1
 * ========================================================================= */

#define PIN_CR_ENABLE   PORTNUM2PIN(PD, 1)  /**< Card present, active low (PTD1) */
#define PIN_CR_CLOCK    PORTNUM2PIN(PD, 3)  /**< Clock (PTD3) */
#define PIN_CR_DATA     PORTNUM2PIN(PD, 2)  /**< Data, active low (PTD2) */

/* =========================================================================
 * TEST POINTS (same pins as TP1, new meaning)
 *   TP_ISR: high while any instrumented ISR runs (nesting aware).
 *   TP_CPU: high while the CPU is NOT idle: any ISR or any task other than
 *           the OS idle task. Its duty cycle on the scope is the CPU usage.
 * ========================================================================= */

#define PIN_TP_ISR      PORTNUM2PIN(PB, 23) /**< TP1 pin "PISR" in TP1 (PTB23) */
#define PIN_TP_CPU      PORTNUM2PIN(PC, 9)  /**< TP1 pin "GPIO" in TP1 (PTC9)  */

/* =========================================================================
 * PIT CHANNELS (SysTick belongs to uC/OS-III, so the TP1 PISR is replaced)
 * ========================================================================= */

#define PIT_CH_DISPLAY      0U  /**< 7-segment multiplexing and brightness PWM */
#define PIT_CH_INPUT        1U  /**< 1 ms encoder/button debounce, only while needed */

/* =========================================================================
 * NVIC PRIORITIES (0 = highest, 15 = lowest). SysTick uses 0 (OS port) and
 * PendSV uses the lowest level (OS port). The OS disables ALL interrupts in
 * its critical sections (PRIMASK), so any of these may call OS post services.
 * ========================================================================= */

#define IRQ_PRIO_CARD_READER    1U  /**< PORTD: card clock edges must not be missed */
#define IRQ_PRIO_DISPLAY        2U  /**< PIT0: display refresh (no OS calls) */
#define IRQ_PRIO_INPUT          3U  /**< PORTB, PORTC and PIT1: SAME level on purpose,
                                         so encoder ISRs never preempt each other */
#define IRQ_PRIO_FLASH          4U  /**< FTFE command complete */

/*******************************************************************************
 ******************************************************************************/

#endif /* _BOARD_H_ */
