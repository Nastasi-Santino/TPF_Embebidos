/***************************************************************************//**
  @file     gpio.c
  @brief    Simple GPIO Pin services driver implementation for Kinetis MCU
  @details  RTOS version: the PORTx interrupt handlers are kernel-aware
            (OSIntEnter/OSIntExit), so the registered callbacks may post to
            uC/OS-III objects (semaphores, queues).
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "gpio.h"
#include "hardware.h"
#include "isr_os.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define GPIO_PORT_COUNT     5U
#define GPIO_PINS_PER_PORT  32U

/*******************************************************************************
 * FUNCTION PROTOTYPES (interrupt vectors, declared weak in the startup file)
 ******************************************************************************/

void PORTA_IRQHandler(void);
void PORTB_IRQHandler(void);
void PORTC_IRQHandler(void);
void PORTD_IRQHandler(void);
void PORTE_IRQHandler(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

/** Base pointers array for GPIO peripheral instances (GPIOA, GPIOB, etc.) */
static GPIO_Type * const gpios[] = GPIO_BASE_PTRS;

/** Base pointers array for PORT control peripheral instances (PORTA, PORTB, etc.) */
static PORT_Type * const ports[] = PORT_BASE_PTRS;

/** NVIC Interrupt Vector numbers for each Port module */
static const IRQn_Type portsIRQn[GPIO_PORT_COUNT] = {
    PORTA_IRQn, PORTB_IRQn, PORTC_IRQn, PORTD_IRQn, PORTE_IRQn
};

/** Registered callback function pointers array indexed by Port [0..4] and Pin [0..31] */
static pinIrqFun_t portHandler[GPIO_PORT_COUNT][GPIO_PINS_PER_PORT];

/** Counter of active interrupt handlers registered per port */
static uint8_t portIrqCounters[GPIO_PORT_COUNT];

/** List of active pin numbers configured with IRQ per port */
static uint8_t activeHandlers[GPIO_PORT_COUNT][GPIO_PINS_PER_PORT];

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void gpioMode (pin_t pin, uint8_t mode)
{
    GPIO_Type * gpio = gpios[PIN2PORT(pin)];
    PORT_Type * port = ports[PIN2PORT(pin)];
    uint32_t pcr = port->PCR[PIN2NUM(pin)];

    /* Pin MUX = ALT1 (GPIO), pull resistor disabled */
    pcr &= ~(PORT_PCR_MUX_MASK | PORT_PCR_PE_MASK | PORT_PCR_PS_MASK | PORT_PCR_ISF_MASK);
    pcr |= PORT_PCR_MUX(1);

    if(mode == OUTPUT)
    {
        gpio->PDDR |= ((uint32_t)1 << PIN2NUM(pin));
    } else
    {
        gpio->PDDR &= ~((uint32_t)1 << PIN2NUM(pin));

        if(mode == INPUT_PULLUP)
        {
            pcr |= PORT_PCR_PE_MASK | PORT_PCR_PS_MASK;
        } else if(mode == INPUT_PULLDOWN)
        {
            pcr |= PORT_PCR_PE_MASK;
        }
    }

    port->PCR[PIN2NUM(pin)] = pcr;
}

bool gpioIRQ(pin_t pin, uint8_t irqMode, pinIrqFun_t irqFun)
{
    uint8_t portNum = PIN2PORT(pin);
    uint8_t pinNum  = PIN2NUM(pin);
    bool    already = false;

    if((irqFun == (pinIrqFun_t)0) || (irqMode >= GPIO_IRQ_CANT_MODES) || (portNum >= GPIO_PORT_COUNT))
    {
        return false;
    }

    PORT_Type * port = ports[portNum];

    /* Other pins of this port may already be interrupting: the dispatcher
     * tables are updated with interrupts disabled (a few cycles). */
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();

    /* Disable this pin IRQ while the tables are updated */
    port->PCR[pinNum] = (port->PCR[pinNum] & ~(PORT_PCR_IRQC_MASK | PORT_PCR_ISF_MASK));
    port->ISFR = (1UL << pinNum);

    portHandler[portNum][pinNum] = irqFun;

    for(uint8_t i = 0; i < portIrqCounters[portNum]; i++)
    {
        if(activeHandlers[portNum][i] == pinNum)
        {
            already = true;
        }
    }
    if(!already)
    {
        activeHandlers[portNum][portIrqCounters[portNum]] = pinNum;
        portIrqCounters[portNum]++;
    }

    /* IRQC: 0 disabled, 9 rising, 10 falling, 11 either edge */
    port->PCR[pinNum] = (port->PCR[pinNum] & ~(PORT_PCR_IRQC_MASK | PORT_PCR_ISF_MASK)) |
                        PORT_PCR_IRQC(irqMode ? (irqMode + 8U) : 0U);

    CPU_CRITICAL_EXIT();

    NVIC_ClearPendingIRQ(portsIRQn[portNum]);
    NVIC_EnableIRQ(portsIRQn[portNum]);

    return true;
}

void gpioIRQPriority(pin_t pin, uint8_t priority)
{
    NVIC_SetPriority(portsIRQn[PIN2PORT(pin)], priority);
}

void gpioWrite(pin_t pin, bool value)
{
    GPIO_Type * gpio = gpios[PIN2PORT(pin)];

    /* PSOR/PCOR are write-only set/clear registers: atomic, safe from any context */
    if(value)
    {
        gpio->PSOR = ((uint32_t)1 << PIN2NUM(pin));
    } else
    {
        gpio->PCOR = ((uint32_t)1 << PIN2NUM(pin));
    }
}

void gpioToggle(pin_t pin)
{
    GPIO_Type * gpio = gpios[PIN2PORT(pin)];

    gpio->PTOR = ((uint32_t)1 << PIN2NUM(pin));
}

bool gpioRead(pin_t pin)
{
    GPIO_Type * gpio = gpios[PIN2PORT(pin)];

    return (gpio->PDIR & ((uint32_t)1 << PIN2NUM(pin))) != 0U;
}

bool gpioDigitalFilter(pin_t pin, bool clk, uint32_t count)
{
    if(count > 31U)
    {
        return false;
    }

    PORT_Type * port = ports[PIN2PORT(pin)];

    port->DFWR = PORT_DFWR_FILT(count);

    /* DFCR[CS]: 0 = bus clock, 1 = 1 kHz LPO */
    if(clk)
    {
        port->DFCR &= ~PORT_DFCR_CS_MASK;
    } else
    {
        port->DFCR |= PORT_DFCR_CS_MASK;
    }

    port->DFER |= (1UL << PIN2NUM(pin));

    return true;
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES & LOCAL FUNCTIONS
 ******************************************************************************/

/**
 * @brief Generic dispatcher handling Port pin interrupts.
 * @param portNum Index corresponding to target Port (PA - PE).
 */
static void gpioPortIRQHandler(uint8_t portNum)
{
    PORT_Type * port = ports[portNum];

    for(uint8_t i = 0; i < portIrqCounters[portNum]; i++)
    {
        uint8_t  pinNum = activeHandlers[portNum][i];
        uint32_t mask   = 1UL << pinNum;

        if((port->ISFR & mask) != 0U)
        {
            port->ISFR = mask;                 /* w1c */
            portHandler[portNum][pinNum]();
        }
    }
}

void PORTA_IRQHandler(void)
{
    ISR_OS_ENTER();
    gpioPortIRQHandler(PA);
    ISR_OS_EXIT();
}

void PORTB_IRQHandler(void)
{
    ISR_OS_ENTER();
    gpioPortIRQHandler(PB);
    ISR_OS_EXIT();
}

void PORTC_IRQHandler(void)
{
    ISR_OS_ENTER();
    gpioPortIRQHandler(PC);
    ISR_OS_EXIT();
}

void PORTD_IRQHandler(void)
{
    ISR_OS_ENTER();
    gpioPortIRQHandler(PD);
    ISR_OS_EXIT();
}

void PORTE_IRQHandler(void)
{
    ISR_OS_ENTER();
    gpioPortIRQHandler(PE);
    ISR_OS_EXIT();
}
