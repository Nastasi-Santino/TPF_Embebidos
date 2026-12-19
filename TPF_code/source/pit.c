/***************************************************************************//**
  @file     pit.c
  @brief    Periodic Interrupt Timer (PIT) driver
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "pit.h"
#include "hardware.h"
#include "isr_os.h"

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static const IRQn_Type pitIRQn[PIT_CHANNELS] = { PIT0_IRQn, PIT1_IRQn, PIT2_IRQn, PIT3_IRQn };

static pit_callback_t callbacks[PIT_CHANNELS];
static bool           osAware[PIT_CHANNELS];
static uint32_t       periodTicks[PIT_CHANNELS];
static uint32_t       ticksPerUs;           /**< PIT clock (bus clock) in MHz */

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void pitModuleInit(void);
static uint32_t usToTicks(uint32_t us);
static void pitChannelIRQ(uint8_t ch);

/* Interrupt vectors (declared weak in the startup file) */
void PIT0_IRQHandler(void);
void PIT1_IRQHandler(void);
void PIT2_IRQHandler(void);
void PIT3_IRQHandler(void);

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool pitInit(uint8_t ch, const pit_config_t *config)
{
    if((ch >= PIT_CHANNELS) || (config == (const pit_config_t *)0) ||
       (config->callback == (pit_callback_t)0) || (config->period_us == 0U))
    {
        return false;
    }

    pitModuleInit();

    pitStop(ch);

    callbacks[ch]   = config->callback;
    osAware[ch]     = config->os_aware;
    periodTicks[ch] = usToTicks(config->period_us);

    PIT->CHANNEL[ch].LDVAL = periodTicks[ch];

    NVIC_SetPriority(pitIRQn[ch], config->irq_prio);
    NVIC_ClearPendingIRQ(pitIRQn[ch]);
    NVIC_EnableIRQ(pitIRQn[ch]);

    return true;
}

void pitStart(uint8_t ch)
{
    PIT->CHANNEL[ch].TCTRL = 0U;                        /* stop: next start reloads LDVAL */
    PIT->CHANNEL[ch].LDVAL = periodTicks[ch];
    PIT->CHANNEL[ch].TFLG  = PIT_TFLG_TIF_MASK;         /* w1c */
    PIT->CHANNEL[ch].TCTRL = PIT_TCTRL_TIE_MASK | PIT_TCTRL_TEN_MASK;
}

void pitStop(uint8_t ch)
{
    PIT->CHANNEL[ch].TCTRL = 0U;
    PIT->CHANNEL[ch].TFLG  = PIT_TFLG_TIF_MASK;
    NVIC_ClearPendingIRQ(pitIRQn[ch]);
}

void pitRestartUs(uint8_t ch, uint32_t period_us)
{
    /* Disabling and re-enabling the channel loads LDVAL immediately
     * (writing LDVAL alone only takes effect after the current period). */
    PIT->CHANNEL[ch].TCTRL = 0U;
    PIT->CHANNEL[ch].LDVAL = usToTicks(period_us);
    PIT->CHANNEL[ch].TFLG  = PIT_TFLG_TIF_MASK;
    PIT->CHANNEL[ch].TCTRL = PIT_TCTRL_TIE_MASK | PIT_TCTRL_TEN_MASK;
}

bool pitIsRunning(uint8_t ch)
{
    return (PIT->CHANNEL[ch].TCTRL & PIT_TCTRL_TEN_MASK) != 0U;
}

uint32_t pitFreeRunStart(uint8_t ch)
{
    if(ch >= PIT_CHANNELS)
    {
        return 0U;
    }

    pitModuleInit();

    PIT->CHANNEL[ch].TCTRL = 0U;
    PIT->CHANNEL[ch].LDVAL = 0xFFFFFFFFU;
    PIT->CHANNEL[ch].TFLG  = PIT_TFLG_TIF_MASK;
    PIT->CHANNEL[ch].TCTRL = PIT_TCTRL_TEN_MASK;        /* no TIE: never interrupts */

    return ticksPerUs * 1000000U;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static void pitModuleInit(void)
{
    static bool yaInit = false;

    if(!yaInit)
    {
        yaInit = true;

        SIM->SCGC6 |= SIM_SCGC6_PIT_MASK;
        PIT->MCR = PIT_MCR_FRZ_MASK;        /* MDIS = 0 (module on), timers freeze in debug halt */

        /* PIT clock = bus clock = core clock / (OUTDIV2 + 1) */
        uint32_t outdiv2 = (SIM->CLKDIV1 & SIM_CLKDIV1_OUTDIV2_MASK) >> SIM_CLKDIV1_OUTDIV2_SHIFT;
        ticksPerUs = (SystemCoreClock / (outdiv2 + 1U)) / 1000000U;
        if(ticksPerUs == 0U)
        {
            ticksPerUs = 1U;
        }
    }
}

static uint32_t usToTicks(uint32_t us)
{
    uint32_t ticks = us * ticksPerUs;
    return (ticks > 0U) ? (ticks - 1U) : 0U;    /* the counter runs LDVAL..0 */
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES
 ******************************************************************************/

/**
 * @brief Common channel handler. The flag is cleared before the callback, so
 *        a callback that restarts its own channel never loses the new timeout.
 */
static void pitChannelIRQ(uint8_t ch)
{
    PIT->CHANNEL[ch].TFLG = PIT_TFLG_TIF_MASK;
    (void)PIT->CHANNEL[ch].TFLG;    /* read back: the w1c completes before the ISR returns */

    if(osAware[ch])
    {
        ISR_OS_ENTER();
        callbacks[ch]();
        ISR_OS_EXIT();
    } else
    {
        ISR_SHORT_ENTER();
        callbacks[ch]();
        ISR_SHORT_EXIT();
    }
}

void PIT0_IRQHandler(void) { pitChannelIRQ(0U); }
void PIT1_IRQHandler(void) { pitChannelIRQ(1U); }
void PIT2_IRQHandler(void) { pitChannelIRQ(2U); }
void PIT3_IRQHandler(void) { pitChannelIRQ(3U); }
