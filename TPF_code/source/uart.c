/***************************************************************************//**
  @file     uart.c
  @brief    UART driver (TP2 of the group) adapted to uC/OS-III (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "uart.h"
#include "hardware.h"
#include "isr_os.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define UART_HAL_DEFAULT_BAUDRATE 9600U

#define TX_MASK             (UART_TX_BUFFER_SIZE - 1U)
#define RX_MASK             (UART_RX_BUFFER_SIZE - 1U)

#define FIFO_TX_WATERMARK   2U      /**< TDRE (refill) when 2 or fewer bytes are left in the TX FIFO */
#define FIFO_RX_WATERMARK   1U      /**< RDRF as soon as one byte is in the RX FIFO */

#define TX_WAIT_MS          1000U   /**< Longest wait for room in the transmit buffer */

#define MS_TO_TICKS(ms)     ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))

_Static_assert((UART_TX_BUFFER_SIZE & TX_MASK) == 0U, "TX buffer size must be a power of 2");
_Static_assert((UART_RX_BUFFER_SIZE & RX_MASK) == 0U, "RX buffer size must be a power of 2");

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief State of one UART. The circular buffers are single-producer /
 *        single-consumer: each index is written by one side only, with a
 *        single store (TP2 incremented and then wrapped: two stores).
 */
typedef struct{
    bool              yainit;
    bool              receivingInterrupt;
    bool              transmitingInterrupt;
    bool              usingFIFO;
    uint8_t           tx_fifo_depth;
    volatile bool     tx_waiting;       /**< A writer waits for room (the ISR posts tx_sem) */
    volatile uint16_t tx_read;          /**< Written by the ISR */
    volatile uint16_t tx_load;          /**< Written by the task (mutex) */
    volatile uint16_t rx_read;          /**< Written by the task */
    volatile uint16_t rx_load;          /**< Written by the ISR */
    OS_SEM            rx_sem;           /**< "bytes arrived" (posted when the buffer stops being empty) */
    OS_SEM            tx_sem;           /**< "room in the transmit buffer" */
    OS_MUTEX          tx_mutex;         /**< One writer at a time */
    UART_stats_t      stats;
}uart_state_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void clock_PIN_Enable(uint8_t UART_num);
static void set_PIN_alt3(PORT_Type * port, uint8_t pin);
static void UART_setBaudrate(UART_Type * uart, uint32_t clock, uint32_t baudrate);
static uint32_t module_clock(uint8_t UART_num);
static void TX_RX_handler(uint8_t UART_num);

void UART0_RX_TX_IRQHandler(void);
void UART1_RX_TX_IRQHandler(void);
void UART2_RX_TX_IRQHandler(void);
void UART3_RX_TX_IRQHandler(void);
void UART4_RX_TX_IRQHandler(void);
void UART5_RX_TX_IRQHandler(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static UART_Type * const uarts[] = UART_BASE_PTRS;
static const IRQn_Type uarts_RX_TX_IRQn[] = UART_RX_TX_IRQS;

static uart_state_t st[UART_COUNT];
static uint8_t tx_buffers[UART_COUNT][UART_TX_BUFFER_SIZE];
static uint8_t rx_buffers[UART_COUNT][UART_RX_BUFFER_SIZE];

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool UART_init(UART_config_t config)
{
    OS_ERR err;

    if((config.UART_num >= UART_COUNT) || (config.parity > EVEN_PARITY) || (config.mode > RECEIVE_AND_TRANSMIT))
    {
        return false;
    }

    uart_state_t *s = &st[config.UART_num];

    if(s->yainit)
    {
        return false;
    }

    /* Kernel objects first: the interrupt may post as soon as it is enabled */
    if((config.receive_blocking == NON_BLOCKING_UART) || (config.transmit_blocking == NON_BLOCKING_UART))
    {
        OSSemCreate(&s->rx_sem, (CPU_CHAR *)"UART rx", (OS_SEM_CTR)0, &err);
        if(err != OS_ERR_NONE)
        {
            return false;
        }
        OSSemCreate(&s->tx_sem, (CPU_CHAR *)"UART tx", (OS_SEM_CTR)0, &err);
        if(err != OS_ERR_NONE)
        {
            return false;
        }
        OSMutexCreate(&s->tx_mutex, (CPU_CHAR *)"UART tx", &err);
        if(err != OS_ERR_NONE)
        {
            return false;
        }
    }

    s->yainit = true;

    clock_PIN_Enable(config.UART_num);

    UART_Type * uart = uarts[config.UART_num];

    /* Transmitter and receiver off while configuring */
    uart->C2 = 0U;

    if(config.stop_length == TWO_BIT_STOP)
    {
        uart->BDH |= UART_BDH_SBNS_MASK;
    }

    UART_setBaudrate(uart, module_clock(config.UART_num), config.baudrate);

    if(config.data_length == NINE_BIT_DATA)
    {
        uart->C1 |= UART_C1_M_MASK;
    }

    if(config.parity != NO_PARITY)
    {
        uart->C1 |= UART_C1_PE_MASK;
        if(config.parity == ODD_PARITY)
        {
            uart->C1 |= UART_C1_PT_MASK;
        }
    }

    if(config.first_bit == MSB_FIRST)
    {
        uart->S2 |= UART_S2_MSBF_MASK;
    }

    /* FIFOs (TP2: depth hard-coded to 8; UART2..5 only have one entry) */
    s->tx_fifo_depth = 1U;
    if(config.use_hw_fifo)
    {
        static const uint8_t depth[8] = { 1U, 4U, 8U, 16U, 32U, 64U, 128U, 1U };

        s->usingFIFO = true;
        s->tx_fifo_depth = depth[(uart->PFIFO & UART_PFIFO_TXFIFOSIZE_MASK) >> UART_PFIFO_TXFIFOSIZE_SHIFT];
        uart->PFIFO |= UART_PFIFO_TXFE_MASK | UART_PFIFO_RXFE_MASK;   /* only while TE = RE = 0 */
        uart->CFIFO  = UART_CFIFO_RXFLUSH_MASK | UART_CFIFO_TXFLUSH_MASK;
        uart->RWFIFO = FIFO_RX_WATERMARK;
        uart->TWFIFO = (s->tx_fifo_depth > FIFO_TX_WATERMARK) ? FIFO_TX_WATERMARK : 0U;
    }

    s->tx_read = s->tx_load = 0U;
    s->rx_read = s->rx_load = 0U;

    if((config.receive_blocking == NON_BLOCKING_UART) || (config.transmit_blocking == NON_BLOCKING_UART))
    {
        NVIC_SetPriority(uarts_RX_TX_IRQn[config.UART_num], config.irq_priority);
        NVIC_ClearPendingIRQ(uarts_RX_TX_IRQn[config.UART_num]);
        NVIC_EnableIRQ(uarts_RX_TX_IRQn[config.UART_num]);
        s->receivingInterrupt   = (config.receive_blocking == NON_BLOCKING_UART);
        s->transmitingInterrupt = (config.transmit_blocking == NON_BLOCKING_UART);
    }

    switch(config.mode)
    {
    case RECEIVE:
        uart->C2 |= UART_C2_RE_MASK;
        break;
    case TRANSMIT:
        uart->C2 |= UART_C2_TE_MASK;
        break;
    default:
        uart->C2 |= UART_C2_RE_MASK | UART_C2_TE_MASK;
        break;
    }

    if(s->receivingInterrupt && (config.mode != TRANSMIT))
    {
        uart->C2 |= UART_C2_RIE_MASK;           /* TX interrupts only while there is data */
    }

    return true;
}

bool UART_write(uint8_t UART_num, const uint8_t * words, uint16_t length)
{
    OS_ERR err;
    bool   ok = true;

    if((UART_num >= UART_COUNT) || !st[UART_num].yainit || (words == (const uint8_t *)0))
    {
        return false;
    }

    uart_state_t *s = &st[UART_num];
    UART_Type * uart = uarts[UART_num];

    if(!s->transmitingInterrupt)
    {
        /* Polled (TP2 blocking mode): busy-waits, only for code without the RTOS */
        for(uint16_t i = 0; i < length; i++)
        {
            while((uart->S1 & UART_S1_TDRE_MASK) == 0U)
            {
            }
            uart->D = words[i];
        }
        s->stats.tx_bytes += length;
        return true;
    }

    OSMutexPend(&s->tx_mutex, (OS_TICK)0, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);

    while(length != 0U)
    {
        uint16_t room;
        uint16_t load;
        CPU_SR_ALLOC();

        CPU_CRITICAL_ENTER();
        load = s->tx_load;
        room = (uint16_t)((UART_TX_BUFFER_SIZE - 1U) - ((uint16_t)(load - s->tx_read) & TX_MASK));
        if(room == 0U)
        {
            /* Full: the ISR posts tx_sem when it sends something. The flag is
             * set inside the critical section, so the post cannot be missed. */
            s->tx_waiting = true;
        }
        CPU_CRITICAL_EXIT();

        if(room == 0U)
        {
            OSSemPend(&s->tx_sem, MS_TO_TICKS(TX_WAIT_MS), OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);
            if(err != OS_ERR_NONE)
            {
                ok = false;                 /* the transmitter is stuck: give up */
                break;
            }
            continue;
        }

        if(room > length)
        {
            room = length;
        }

        for(uint16_t i = 0; i < room; i++)
        {
            tx_buffers[UART_num][(load + i) & TX_MASK] = words[i];
        }
        s->tx_load = (uint16_t)((load + room) & TX_MASK);  /* one store: then the ISR may send it */
        words  += room;
        length = (uint16_t)(length - room);

        CPU_CRITICAL_ENTER();
        s->stats.tx_bytes += room;
        uart->C2 |= UART_C2_TIE_MASK;                       /* the ISR clears it when the buffer empties */
        CPU_CRITICAL_EXIT();
    }

    OSMutexPost(&s->tx_mutex, OS_OPT_POST_NONE, &err);

    return ok;
}

uint16_t UART_read(uint8_t UART_num, uint8_t * words, uint16_t length, OS_TICK timeout)
{
    OS_ERR err;

    if((UART_num >= UART_COUNT) || !st[UART_num].yainit || (words == (uint8_t *)0) || (length == 0U))
    {
        return 0U;
    }

    uart_state_t *s = &st[UART_num];
    UART_Type * uart = uarts[UART_num];

    if(!s->receivingInterrupt)
    {
        /* Polled (TP2 blocking mode) */
        for(uint16_t i = 0; i < length; i++)
        {
            while((uart->S1 & UART_S1_RDRF_MASK) == 0U)
            {
            }
            words[i] = uart->D;
        }
        return length;
    }

    /* The task waits, the CPU does not */
    while(UART_words_received(UART_num) == 0U)
    {
        OSSemPend(&s->rx_sem, timeout, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);
        if(err != OS_ERR_NONE)
        {
            return 0U;
        }
    }

    uint16_t n    = UART_words_received(UART_num);
    uint16_t read = s->rx_read;

    if(n > length)
    {
        n = length;
    }
    for(uint16_t i = 0; i < n; i++)
    {
        words[i] = rx_buffers[UART_num][(read + i) & RX_MASK];
    }
    s->rx_read = (uint16_t)((read + n) & RX_MASK);           /* one store */

    return n;
}

uint16_t UART_words_received(uint8_t UART_num)
{
    if(UART_num >= UART_COUNT)
    {
        return 0U;
    }
    return (uint16_t)((uint16_t)(st[UART_num].rx_load - st[UART_num].rx_read) & RX_MASK);
}

bool UART_tx_busy(uint8_t UART_num)
{
    if((UART_num >= UART_COUNT) || !st[UART_num].yainit)
    {
        return false;
    }
    /* TP2 looked only at TIE; the last bytes may still be in the FIFO/shifter */
    return (st[UART_num].tx_read != st[UART_num].tx_load) ||
           ((uarts[UART_num]->S1 & UART_S1_TC_MASK) == 0U);
}

bool UART_flush(uint8_t UART_num, OS_TICK timeout)
{
    OS_ERR  err;
    OS_TICK waited = 0u;

    while(UART_tx_busy(UART_num))
    {
        if((timeout != 0u) && (waited >= timeout))
        {
            return false;
        }
        OSTimeDly(1u, OS_OPT_TIME_DLY, &err);
        waited++;
    }
    return true;
}

OS_SEM *UART_rx_semaphore(uint8_t UART_num)
{
    return (UART_num < UART_COUNT) ? &st[UART_num].rx_sem : (OS_SEM *)0;
}

void UART_stats(uint8_t UART_num, UART_stats_t *stats)
{
    CPU_SR_ALLOC();

    if((UART_num < UART_COUNT) && (stats != (UART_stats_t *)0))
    {
        CPU_CRITICAL_ENTER();
        *stats = st[UART_num].stats;
        CPU_CRITICAL_EXIT();
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static void clock_PIN_Enable(uint8_t UART_num)
{
    switch(UART_num)
    {
    case 0:
        SIM->SCGC4 |= SIM_SCGC4_UART0_MASK;
        set_PIN_alt3(PORTB, 16);            /* FRDM-K64F: OpenSDA virtual COM port */
        set_PIN_alt3(PORTB, 17);
        break;
    case 1:
        SIM->SCGC4 |= SIM_SCGC4_UART1_MASK;
        set_PIN_alt3(PORTC, 3);
        set_PIN_alt3(PORTC, 4);
        break;
    case 2:
        SIM->SCGC4 |= SIM_SCGC4_UART2_MASK;
        set_PIN_alt3(PORTD, 2);
        set_PIN_alt3(PORTD, 3);
        break;
    case 3:
        SIM->SCGC4 |= SIM_SCGC4_UART3_MASK;
        set_PIN_alt3(PORTC, 16);
        set_PIN_alt3(PORTC, 17);
        break;
    case 4:
        SIM->SCGC1 |= SIM_SCGC1_UART4_MASK;
        set_PIN_alt3(PORTC, 14);
        set_PIN_alt3(PORTC, 15);
        break;
    case 5:
        SIM->SCGC1 |= SIM_SCGC1_UART5_MASK;
        set_PIN_alt3(PORTD, 8);
        set_PIN_alt3(PORTD, 9);
        break;
    default:
        break;
    }
}

static void set_PIN_alt3(PORT_Type * port, uint8_t pin)
{
    port->PCR[pin] = (port->PCR[pin] & ~PORT_PCR_MUX_MASK) | PORT_PCR_MUX(3);
}

/**
 * @brief UART0 and UART1 run from the core/system clock, the others from the
 *        bus clock (K64 RM, chapter 5).
 */
static uint32_t module_clock(uint8_t UART_num)
{
    uint32_t outdiv2 = (SIM->CLKDIV1 & SIM_CLKDIV1_OUTDIV2_MASK) >> SIM_CLKDIV1_OUTDIV2_SHIFT;

    return (UART_num <= 1U) ? SystemCoreClock : (SystemCoreClock / (outdiv2 + 1U));
}

/**
 * @brief baud = clock / (16 * (SBR + BRFA/32)).
 *        SBR  = clock / (16 baud)                 (integer part)
 *        BRFA = 32 * clock / (16 baud) - 32 SBR = 2 clock / baud - 32 SBR
 *        (TP2 used 4 clock / baud: the fraction was wrong).
 */
static void UART_setBaudrate(UART_Type * uart, uint32_t clock, uint32_t baudrate)
{
    uint32_t sbr, brfa;

    baudrate = (baudrate == 0U) ? UART_HAL_DEFAULT_BAUDRATE : baudrate;

    sbr  = clock / (baudrate << 4);
    if(sbr == 0U)
    {
        sbr = 1U;
    }
    if(sbr > 0x1FFFU)
    {
        sbr = 0x1FFFU;
    }
    brfa = ((clock << 1) / baudrate) - (sbr << 5);
    if(brfa > 31U)
    {
        brfa = 31U;
    }

    /* BDH first: the new divider is used when BDL is written */
    uart->BDH = (uint8_t)((uart->BDH & ~UART_BDH_SBR_MASK) | UART_BDH_SBR(sbr >> 8));
    uart->BDL = (uint8_t)UART_BDL_SBR(sbr);
    uart->C4  = (uint8_t)((uart->C4 & ~UART_C4_BRFA_MASK) | UART_C4_BRFA(brfa));
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES
 ******************************************************************************/

/**
 * @brief Common RX/TX handler (kernel-aware: it posts the semaphores).
 */
static void TX_RX_handler(uint8_t UART_num)
{
    OS_ERR err;
    UART_Type * uart = uarts[UART_num];
    uart_state_t *s = &st[UART_num];
    uint8_t s1 = uart->S1;              /* first half of the flag clearing sequence */

    /* ---- Receive: everything in the FIFO goes to the buffer ---- */
    if((s1 & (UART_S1_RDRF_MASK | UART_S1_OR_MASK)) != 0U)
    {
        uint32_t avail = s->usingFIFO ? uart->RCFIFO : 1U;
        uint16_t load  = s->rx_load;
        bool     was_empty = (load == s->rx_read);
        bool     got = false;

        if((s1 & UART_S1_OR_MASK) != 0U) { s->stats.overruns++; }
        if((s1 & UART_S1_FE_MASK) != 0U) { s->stats.framing++;  }
        if((s1 & UART_S1_NF_MASK) != 0U) { s->stats.noise++;    }
        if((s1 & UART_S1_PF_MASK) != 0U) { s->stats.parity++;   }

        if(avail == 0U)
        {
            avail = 1U;                 /* OR alone: reading D clears it */
        }

        while(avail-- != 0U)
        {
            uint8_t  data = uart->D;    /* second half: S1 was read above */
            uint16_t next = (uint16_t)((load + 1U) & RX_MASK);

            if(next == s->rx_read)
            {
                s->stats.rx_overflows++;    /* buffer full: the byte is lost (TP2 overwrote) */
            } else
            {
                rx_buffers[UART_num][load] = data;
                load = next;
                got = true;
                s->stats.rx_bytes++;
            }
            if(s->usingFIFO && (uart->RCFIFO == 0U))
            {
                break;
            }
        }
        s->rx_load = load;              /* one store */

        if(got && was_empty)
        {
            OSSemPost(&s->rx_sem, OS_OPT_POST_1, &err);
        }
    }

    /* ---- Transmit: refill the FIFO from the buffer ---- */
    if(((uart->C2 & UART_C2_TIE_MASK) != 0U) && ((s1 & UART_S1_TDRE_MASK) != 0U))
    {
        uint32_t room = s->usingFIFO ? (uint32_t)(s->tx_fifo_depth - uart->TCFIFO) : 1U;
        uint16_t read = s->tx_read;
        uint16_t load = s->tx_load;

        while((room != 0U) && (read != load))
        {
            uart->D = tx_buffers[UART_num][read];
            read = (uint16_t)((read + 1U) & TX_MASK);
            room--;
        }
        s->tx_read = read;              /* one store */

        if(read == load)
        {
            uart->C2 &= (uint8_t)~UART_C2_TIE_MASK;     /* nothing else to send */
        }

        if(s->tx_waiting)
        {
            s->tx_waiting = false;
            OSSemPost(&s->tx_sem, OS_OPT_POST_1, &err);
        }
    }
}

void UART0_RX_TX_IRQHandler(void)
{
    ISR_OS_ENTER();
    TX_RX_handler(0U);
    ISR_OS_EXIT();
}

void UART1_RX_TX_IRQHandler(void)
{
    ISR_OS_ENTER();
    TX_RX_handler(1U);
    ISR_OS_EXIT();
}

void UART2_RX_TX_IRQHandler(void)
{
    ISR_OS_ENTER();
    TX_RX_handler(2U);
    ISR_OS_EXIT();
}

void UART3_RX_TX_IRQHandler(void)
{
    ISR_OS_ENTER();
    TX_RX_handler(3U);
    ISR_OS_EXIT();
}

void UART4_RX_TX_IRQHandler(void)
{
    ISR_OS_ENTER();
    TX_RX_handler(4U);
    ISR_OS_EXIT();
}

void UART5_RX_TX_IRQHandler(void)
{
    ISR_OS_ENTER();
    TX_RX_handler(5U);
    ISR_OS_EXIT();
}
