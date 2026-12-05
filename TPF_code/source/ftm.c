/***************************************************************************//**
  @file     ftm.c
  @brief    FlexTimer (FTM) driver (K64F), uC/OS-III aware
  @author   Grupo 2 (TP3 driver adapted to the TPF)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "ftm.h"
#include "hardware.h"
#include "gpio.h"
#include "isr_os.h"

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef struct
{
    FTM_capture_callback_t  capture[8];
    FTM_overflow_callback_t overflow;
    FTM_clock_t             clock;
    FTM_update_t            update;
    uint8_t                 capture_mask;   /**< Channels with a capture callback */
    uint8_t                 irq_prio;
    bool                    os_aware;
    bool                    initialized;
} ftm_state_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static bool    module_ready(uint8_t ftm_num);
static bool    channel_valid(uint8_t ftm_num, uint8_t channel);
static bool    counter_stopped(const FTM_Type *ftm);
static void    route_pin(uint8_t pin, uint8_t mux);
static void    enable_irq(uint8_t ftm_num);
static void    module_irq(uint8_t ftm_num);
static void    module_service(uint8_t ftm_num);

/* Interrupt vectors (declared weak in the startup file) */
void FTM0_IRQHandler(void);
void FTM1_IRQHandler(void);
void FTM2_IRQHandler(void);
void FTM3_IRQHandler(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static FTM_Type * const ftms[FTM_COUNT]   = FTM_BASE_PTRS;
static const IRQn_Type ftm_IRQn[FTM_COUNT] = FTM_IRQS;
static PORT_Type * const ports[]          = PORT_BASE_PTRS;

/** Number of channels of each module */
static const uint8_t channel_count[FTM_COUNT] = { 8U, 2U, 2U, 8U };

/** DMAMUX source of channel 0 of each module (MK64F12.h, dma_request_source_t) */
static const uint8_t dma_source_ch0[FTM_COUNT] = {
    (uint8_t)(kDmaRequestMux0FTM0Channel0 & 0xFFU),
    (uint8_t)(kDmaRequestMux0FTM1Channel0 & 0xFFU),
    (uint8_t)(kDmaRequestMux0FTM2Channel0 & 0xFFU),
    (uint8_t)(kDmaRequestMux0FTM3Channel0 & 0xFFU),
};

static ftm_state_t state[FTM_COUNT];

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

/* ======================================================================= */
/* MODULE                                                                  */
/* ======================================================================= */

bool FTM_init(const FTM_config_t *config)
{
    const FTM_config_t *cfg = config;

    if((cfg == (const FTM_config_t *)0) || (cfg->ftm_num >= FTM_COUNT) ||
       (cfg->clock < FTM_CLOCK_SYSTEM) || (cfg->clock > FTM_CLOCK_EXTERNAL) ||
       (cfg->prescaler > FTM_PRESCALER_128) || (cfg->count_mode > FTM_COUNT_UP_DOWN) ||
       (cfg->update > FTM_UPDATE_SOFTWARE_SYNC) || (cfg->irq_prio > 15U) || (cfg->modulo == 0U))
    {
        return false;
    }
    if((cfg->count_mode == FTM_COUNT_UP_DOWN) && (cfg->modulo > 0x7FFEU))
    {
        return false;
    }

    /* Claim the module (a second user of the same FTM gets false) */
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    if(state[cfg->ftm_num].initialized)
    {
        CPU_CRITICAL_EXIT();
        return false;
    }
    state[cfg->ftm_num].initialized = true;
    CPU_CRITICAL_EXIT();

    switch(cfg->ftm_num)
    {
        case 0:  SIM->SCGC6 |= SIM_SCGC6_FTM0_MASK; break;
        case 1:  SIM->SCGC6 |= SIM_SCGC6_FTM1_MASK; break;
        case 2:  SIM->SCGC6 |= SIM_SCGC6_FTM2_MASK; break;
        default: SIM->SCGC3 |= SIM_SCGC3_FTM3_MASK; break;
    }

    FTM_Type *ftm = ftms[cfg->ftm_num];

    ftm->SC   = 0;                          /* counter stopped, no interrupts */
    ftm->MODE = FTM_MODE_WPDIS_MASK;        /* write protection off (FTMEN is protected) */
    if(cfg->update == FTM_UPDATE_SOFTWARE_SYNC)
    {
        ftm->MODE = FTM_MODE_WPDIS_MASK | FTM_MODE_FTMEN_MASK;
        ftm->SYNC    = FTM_SYNC_CNTMAX_MASK;                                /* load at the counter maximum */
        ftm->SYNCONF = FTM_SYNCONF_SYNCMODE_MASK | FTM_SYNCONF_SWWRBUF_MASK; /* SWSYNC loads MOD/CNTIN/CnV */
    }

    ftm->SC    = FTM_SC_PS(cfg->prescaler) | (cfg->count_mode == FTM_COUNT_UP_DOWN ? FTM_SC_CPWMS_MASK : 0U);
    ftm->CNTIN = 0;
    ftm->MOD   = FTM_MOD_MOD(cfg->modulo);  /* counter stopped: loaded immediately */
    ftm->CNT   = 0;                         /* any write loads CNTIN */

    state[cfg->ftm_num].clock    = cfg->clock;
    state[cfg->ftm_num].update   = cfg->update;
    state[cfg->ftm_num].irq_prio = cfg->irq_prio;
    state[cfg->ftm_num].os_aware = cfg->os_aware;

    NVIC_DisableIRQ(ftm_IRQn[cfg->ftm_num]);   /* enabled when a callback is set */
    NVIC_ClearPendingIRQ(ftm_IRQn[cfg->ftm_num]);

    return true;
}

bool FTM_enable(uint8_t ftm_num)
{
    if(!module_ready(ftm_num))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    /* SC is shared with the ISR (TOF). Writing back the TOF value that was
     * read never clears it (TOF is cleared by writing 0 after reading 1). */
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    uint32_t sc = ftm->SC;
    ftm->SC = (sc & ~FTM_SC_CLKS_MASK) | FTM_SC_CLKS(state[ftm_num].clock);
    CPU_CRITICAL_EXIT();

    return true;
}

bool FTM_disable(uint8_t ftm_num)
{
    if(!module_ready(ftm_num))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    uint32_t sc = ftm->SC;
    ftm->SC = sc & ~FTM_SC_CLKS_MASK;
    CPU_CRITICAL_EXIT();

    return true;
}

bool FTM_reset_counter(uint8_t ftm_num)
{
    if(!module_ready(ftm_num))
    {
        return false;
    }

    ftms[ftm_num]->CNT = 0;                 /* any write loads CNTIN */

    return true;
}

/* ======================================================================= */
/* CHANNELS                                                                */
/* ======================================================================= */

bool FTM_configure_pwm(uint8_t ftm_num, uint8_t channel, FTM_pwm_polarity_t polarity,
                       uint16_t initial_ticks, uint8_t pin, uint8_t mux)
{
    if(!channel_valid(ftm_num, channel) || (polarity > FTM_PWM_LOW_TRUE) ||
       (pin == FTM_NO_PIN) || (mux > 7U))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    if(!counter_stopped(ftm))
    {
        return false;
    }

    uint32_t modulo = ftm->MOD & FTM_MOD_MOD_MASK;
    bool center_aligned = (ftm->SC & FTM_SC_CPWMS_MASK) != 0U;

    /* EPWM: CnV = MOD + 1 is 100 %. CPWM: CnV = MOD is 100 %. */
    if(initial_ticks > (center_aligned ? modulo : modulo + 1U))
    {
        return false;
    }

    uint32_t cnsc = FTM_CnSC_MSB_MASK |
                    ((polarity == FTM_PWM_HIGH_TRUE) ? FTM_CnSC_ELSB_MASK : FTM_CnSC_ELSA_MASK);

    ftm->CONTROLS[channel].CnSC = cnsc;
    ftm->CONTROLS[channel].CnV  = initial_ticks;    /* counter stopped: immediate */

    if(state[ftm_num].update == FTM_UPDATE_SOFTWARE_SYNC)
    {
        /* CnV of this channel pair loaded by the software sync */
        ftm->COMBINE |= (FTM_COMBINE_SYNCEN0_MASK << (8U * (channel / 2U)));
    }

    /* Idle level on the output before routing it to the pin */
    if(polarity == FTM_PWM_HIGH_TRUE)
    {
        ftm->OUTINIT &= ~(1UL << channel);
    } else
    {
        ftm->OUTINIT |= (1UL << channel);
    }
    ftm->MODE |= FTM_MODE_INIT_MASK;                /* outputs <- OUTINIT */

    route_pin(pin, mux);

    return true;
}

bool FTM_configure_compare(uint8_t ftm_num, uint8_t channel, uint16_t ticks)
{
    if(!channel_valid(ftm_num, channel))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    if(!counter_stopped(ftm) || (ticks > (ftm->MOD & FTM_MOD_MOD_MASK)))
    {
        return false;
    }

    /* Output compare, toggle on match (MSnB:MSnA = 01, ELSnB:ELSnA = 01).
     * Only the internal event (CHF) is used: the pin mux is not touched, so
     * the pin keeps whatever function it has (on the TPF PCB, FTM3_CH1 is
     * PTD1 = card reader ENABLE, which stays a GPIO input). */
    ftm->CONTROLS[channel].CnSC = FTM_CnSC_MSA_MASK | FTM_CnSC_ELSA_MASK;
    ftm->CONTROLS[channel].CnV  = ticks;

    if(state[ftm_num].update == FTM_UPDATE_SOFTWARE_SYNC)
    {
        ftm->COMBINE |= (FTM_COMBINE_SYNCEN0_MASK << (8U * (channel / 2U)));
    }

    return FTM_clear_flag(ftm_num, channel);
}

bool FTM_configure_input_capture(uint8_t ftm_num, uint8_t channel, FTM_capture_source_t source,
                                 FTM_capture_edge_t edge, uint8_t pin, uint8_t mux)
{
    if(!channel_valid(ftm_num, channel) || (source > FTM_CAPTURE_CMP1) || (edge > FTM_CAPTURE_BOTH))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    if(!counter_stopped(ftm) || ((ftm->SC & FTM_SC_CPWMS_MASK) != 0U))
    {
        return false;
    }

    if(source != FTM_CAPTURE_PIN)
    {
        /* Only FTM1/FTM2 channel 0 can take a comparator output */
        if(((ftm_num != 1U) && (ftm_num != 2U)) || (channel != 0U))
        {
            return false;
        }
    } else if((pin == FTM_NO_PIN) || (mux > 7U))
    {
        return false;
    }

    uint32_t source_sel = (source == FTM_CAPTURE_PIN) ? 0U : (source == FTM_CAPTURE_CMP0) ? 1U : 2U;

    if((ftm_num == 1U) && (channel == 0U))
    {
        SIM->SOPT4 = (SIM->SOPT4 & ~SIM_SOPT4_FTM1CH0SRC_MASK) | SIM_SOPT4_FTM1CH0SRC(source_sel);
    } else if((ftm_num == 2U) && (channel == 0U))
    {
        SIM->SOPT4 = (SIM->SOPT4 & ~SIM_SOPT4_FTM2CH0SRC_MASK) | SIM_SOPT4_FTM2CH0SRC(source_sel);
    }

    uint32_t cnsc = (edge == FTM_CAPTURE_RISING)  ? FTM_CnSC_ELSA_MASK :
                    (edge == FTM_CAPTURE_FALLING) ? FTM_CnSC_ELSB_MASK :
                                                    (FTM_CnSC_ELSA_MASK | FTM_CnSC_ELSB_MASK);

    ftm->CONTROLS[channel].CnSC = cnsc;

    if(source == FTM_CAPTURE_PIN)
    {
        route_pin(pin, mux);
    }

    return true;
}

bool FTM_set_value(uint8_t ftm_num, uint8_t channel, uint16_t ticks)
{
    if(!channel_valid(ftm_num, channel))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];
    uint32_t modulo = ftm->MOD & FTM_MOD_MOD_MASK;
    uint32_t cnsc = ftm->CONTROLS[channel].CnSC;
    bool epwm = ((cnsc & FTM_CnSC_MSB_MASK) != 0U) && ((ftm->SC & FTM_SC_CPWMS_MASK) == 0U);

    if(ticks > (epwm ? modulo + 1U : modulo))
    {
        return false;
    }

    ftm->CONTROLS[channel].CnV = ticks;

    if(state[ftm_num].update == FTM_UPDATE_SOFTWARE_SYNC)
    {
        CPU_SR_ALLOC();
        CPU_CRITICAL_ENTER();
        ftm->SYNC |= FTM_SYNC_SWSYNC_MASK;   /* loaded at the next counter maximum */
        CPU_CRITICAL_EXIT();
    }

    return true;
}

bool FTM_clear_flag(uint8_t ftm_num, uint8_t channel)
{
    if(!channel_valid(ftm_num, channel))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    /* CHF: read it as 1, then write 0 */
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    uint32_t cnsc = ftm->CONTROLS[channel].CnSC;
    if((cnsc & FTM_CnSC_CHF_MASK) != 0U)
    {
        ftm->CONTROLS[channel].CnSC = cnsc & ~FTM_CnSC_CHF_MASK;
    }
    CPU_CRITICAL_EXIT();

    return true;
}

bool FTM_enable_dma_request(uint8_t ftm_num, uint8_t channel, bool enable)
{
    if(!channel_valid(ftm_num, channel) ||
       ((state[ftm_num].capture_mask & (1U << channel)) != 0U))   /* it has an interrupt callback */
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    /* CHIE = 1 and DMA = 1: the channel event requests a DMA transfer and no
     * interrupt; the DMA clears CHF when the transfer is done. */
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    uint32_t cnsc = ftm->CONTROLS[channel].CnSC | FTM_CnSC_CHF_MASK;   /* 1: keeps CHF untouched */
    if(enable)
    {
        cnsc |= FTM_CnSC_DMA_MASK | FTM_CnSC_CHIE_MASK;
    } else
    {
        cnsc &= ~(FTM_CnSC_DMA_MASK | FTM_CnSC_CHIE_MASK);
    }
    ftm->CONTROLS[channel].CnSC = cnsc;
    CPU_CRITICAL_EXIT();

    return true;
}

uint8_t FTM_dma_request_source(uint8_t ftm_num, uint8_t channel)
{
    if((ftm_num >= FTM_COUNT) || (channel >= channel_count[ftm_num]))
    {
        return 0U;
    }

    return (uint8_t)(dma_source_ch0[ftm_num] + channel);
}

volatile uint32_t *FTM_value_address(uint8_t ftm_num, uint8_t channel)
{
    if((ftm_num >= FTM_COUNT) || (channel >= channel_count[ftm_num]))
    {
        return (volatile uint32_t *)0;
    }

    return &ftms[ftm_num]->CONTROLS[channel].CnV;
}

/* ======================================================================= */
/* CALLBACKS                                                               */
/* ======================================================================= */

bool FTM_set_capture_callback(uint8_t ftm_num, uint8_t channel, FTM_capture_callback_t callback)
{
    if(!channel_valid(ftm_num, channel) || (callback == (FTM_capture_callback_t)0))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];
    uint32_t cnsc = ftm->CONTROLS[channel].CnSC;

    /* Input capture only: MSnB:MSnA = 00 with some edge selected, no DMA */
    if(((cnsc & (FTM_CnSC_MSB_MASK | FTM_CnSC_MSA_MASK)) != 0U) ||
       ((cnsc & (FTM_CnSC_ELSA_MASK | FTM_CnSC_ELSB_MASK)) == 0U) ||
       ((cnsc & FTM_CnSC_DMA_MASK) != 0U) ||
       ((ftm->SC & FTM_SC_CPWMS_MASK) != 0U))
    {
        return false;
    }

    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    state[ftm_num].capture[channel] = callback;
    state[ftm_num].capture_mask |= (uint8_t)(1U << channel);
    ftm->CONTROLS[channel].CnSC = (cnsc & ~FTM_CnSC_CHF_MASK) | FTM_CnSC_CHIE_MASK;
    CPU_CRITICAL_EXIT();

    enable_irq(ftm_num);

    return true;
}

bool FTM_set_overflow_callback(uint8_t ftm_num, uint8_t periods, FTM_overflow_callback_t callback)
{
    if(!module_ready(ftm_num) || (periods == 0U) || (periods > 32U) ||
       (callback == (FTM_overflow_callback_t)0))
    {
        return false;
    }

    FTM_Type *ftm = ftms[ftm_num];

    if(!counter_stopped(ftm))
    {
        return false;
    }
    if((periods > 1U) && (state[ftm_num].update != FTM_UPDATE_SOFTWARE_SYNC))
    {
        return false;                       /* NUMTOF used as in TP3 (FTMEN = 1) */
    }

    ftm->CONF = (ftm->CONF & ~FTM_CONF_NUMTOF_MASK) | FTM_CONF_NUMTOF((uint32_t)periods - 1U);

    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    state[ftm_num].overflow = callback;
    uint32_t sc = ftm->SC;
    ftm->SC = (sc & ~FTM_SC_TOF_MASK) | FTM_SC_TOIE_MASK;
    CPU_CRITICAL_EXIT();

    ftm->CNT = 0;

    enable_irq(ftm_num);

    return true;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static bool module_ready(uint8_t ftm_num)
{
    return (ftm_num < FTM_COUNT) && state[ftm_num].initialized;
}

static bool channel_valid(uint8_t ftm_num, uint8_t channel)
{
    return module_ready(ftm_num) && (channel < channel_count[ftm_num]);
}

static bool counter_stopped(const FTM_Type *ftm)
{
    return (ftm->SC & FTM_SC_CLKS_MASK) == 0U;
}

static void route_pin(uint8_t pin, uint8_t mux)
{
    PORT_Type *port = ports[PIN2PORT(pin)];

    /* Only the mux changes: no pull resistors, no pin interrupt */
    port->PCR[PIN2NUM(pin)] = PORT_PCR_MUX(mux);
}

static void enable_irq(uint8_t ftm_num)
{
    NVIC_SetPriority(ftm_IRQn[ftm_num], state[ftm_num].irq_prio);
    NVIC_EnableIRQ(ftm_IRQn[ftm_num]);
}

static void module_irq(uint8_t ftm_num)
{
    if(state[ftm_num].os_aware)
    {
        ISR_OS_ENTER();
        module_service(ftm_num);
        ISR_OS_EXIT();
    } else
    {
        ISR_SHORT_ENTER();
        module_service(ftm_num);
        ISR_SHORT_EXIT();
    }
}

static void module_service(uint8_t ftm_num)
{
    FTM_Type *ftm = ftms[ftm_num];
    ftm_state_t *s = &state[ftm_num];

    /* Only the channels with a capture callback (DMA-paced channels never
     * interrupt and their CHF belongs to the DMA). */
    uint8_t mask = s->capture_mask;

    for(uint8_t ch = 0; mask != 0U; ch++, mask = (uint8_t)(mask >> 1))
    {
        if((mask & 1U) == 0U)
        {
            continue;
        }

        uint32_t cnsc = ftm->CONTROLS[ch].CnSC;

        if((cnsc & FTM_CnSC_CHF_MASK) != 0U)
        {
            uint16_t timestamp = (uint16_t)ftm->CONTROLS[ch].CnV;

            ftm->CONTROLS[ch].CnSC = cnsc & ~FTM_CnSC_CHF_MASK;

            if(s->capture[ch] != (FTM_capture_callback_t)0)
            {
                s->capture[ch](timestamp);
            }
        }
    }

    uint32_t sc = ftm->SC;

    if((sc & (FTM_SC_TOF_MASK | FTM_SC_TOIE_MASK)) == (FTM_SC_TOF_MASK | FTM_SC_TOIE_MASK))
    {
        ftm->SC = sc & ~FTM_SC_TOF_MASK;

        if(s->overflow != (FTM_overflow_callback_t)0)
        {
            s->overflow();
        }
    }
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES
 ******************************************************************************/

void FTM0_IRQHandler(void) { module_irq(0U); }
void FTM1_IRQHandler(void) { module_irq(1U); }
void FTM2_IRQHandler(void) { module_irq(2U); }
void FTM3_IRQHandler(void) { module_irq(3U); }
