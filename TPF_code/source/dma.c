/***************************************************************************//**
  @file     dma.c
  @brief    eDMA + DMAMUX driver (K64F), uC/OS-III aware
  @author   Grupo 2 (TP3 driver adapted to the TPF)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "dma.h"
#include "hardware.h"
#include "isr_os.h"
#include "trace.h"

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** What the driver keeps of each channel */
typedef struct
{
    DMA_callback_t callback;
    uint32_t       minor_bytes;
    int16_t        source_offset;
    int16_t        destination_offset;
    uint8_t        transfer_size;
    uint8_t        source_modulo;       /**< 0: off, n: circular source of 2^n bytes (SLAST = 0) */
    uint8_t        destination_modulo;  /**< 0: off, n: circular destination (DLAST = 0) */
    bool           used;
    bool           os_aware;
    bool           half_irq;
    bool           one_shot;
    bool           debug_tp;
} dma_channel_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static bool address_ok(volatile const void *address, uint8_t transfer_size, uint8_t modulo);
static bool last_adjustments(const dma_channel_t *c, uint16_t major_count,
                             int32_t *slast, int32_t *dlast);
static bool channel_running(uint8_t channel);
static void channel_irq(uint8_t channel);
static void channel_service(uint8_t channel);

/* Interrupt vectors (declared weak in the startup file) */
void DMA0_IRQHandler(void);
void DMA1_IRQHandler(void);
void DMA2_IRQHandler(void);
void DMA3_IRQHandler(void);
void DMA4_IRQHandler(void);
void DMA5_IRQHandler(void);
void DMA6_IRQHandler(void);
void DMA7_IRQHandler(void);
void DMA8_IRQHandler(void);
void DMA9_IRQHandler(void);
void DMA10_IRQHandler(void);
void DMA11_IRQHandler(void);
void DMA12_IRQHandler(void);
void DMA13_IRQHandler(void);
void DMA14_IRQHandler(void);
void DMA15_IRQHandler(void);
void DMA_Error_IRQHandler(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static DMA_Type    * const dma    = DMA0;
static DMAMUX_Type * const dmamux = DMAMUX;

static const IRQn_Type dma_IRQn[][DMA_CHANNEL_COUNT] = DMA_CHN_IRQS;

static volatile bool     claimed;          /**< DMA_init() started (first caller) */
static volatile bool     initialized;      /**< DMA_init() finished */
static dma_channel_t     channels[DMA_CHANNEL_COUNT];
static volatile uint32_t last_error;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool DMA_init(uint8_t error_irq_prio)
{
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    if(claimed)
    {
        CPU_CRITICAL_EXIT();
        return initialized;                 /* done (true) or still being done by another task */
    }
    claimed = true;
    CPU_CRITICAL_EXIT();

    SIM->SCGC7 |= SIM_SCGC7_DMA_MASK;
    SIM->SCGC6 |= SIM_SCGC6_DMAMUX_MASK;

    for(uint8_t i = 0; i < DMA_CHANNEL_COUNT; i++)
    {
        dmamux->CHCFG[i] = 0;
    }

    dma->CERQ = DMA_CERQ_CAER_MASK;         /* no channel accepts requests */
    dma->CEEI = DMA_CEEI_CAEE_MASK;         /* no error interrupts yet */
    dma->CERR = DMA_CERR_CAEI_MASK;
    dma->CINT = DMA_CINT_CAIR_MASK;
    dma->CDNE = DMA_CDNE_CADN_MASK;

    dma->CR &= ~DMA_CR_EMLM_MASK;           /* NBYTES_MLNO: plain 32-bit minor count */

    NVIC_ClearPendingIRQ(DMA_Error_IRQn);
    NVIC_SetPriority(DMA_Error_IRQn, error_irq_prio);
    NVIC_EnableIRQ(DMA_Error_IRQn);

    initialized = true;                     /* channels can be configured from now on */

    return true;
}

bool DMA_configure_channel(uint8_t channel, const DMA_channel_config_t *config)
{
    const DMA_channel_config_t *cfg = config;

    if(!initialized || (channel >= DMA_CHANNEL_COUNT) || (cfg == (const DMA_channel_config_t *)0))
    {
        return false;
    }

    /* ----- validation (same rules as the TP3 driver) ----- */
    if((cfg->source == (volatile const void *)0) || (cfg->destination == (volatile void *)0))
    {
        return false;
    }
    if((cfg->transfer_size != 1U) && (cfg->transfer_size != 2U) && (cfg->transfer_size != 4U))
    {
        return false;
    }
    if((cfg->minor_bytes == 0U) || ((cfg->minor_bytes % cfg->transfer_size) != 0U))
    {
        return false;
    }
    if((cfg->major_count == 0U) || (cfg->major_count > 0x7FFFU))
    {
        return false;
    }
    if(cfg->half_irq && (cfg->major_count < 2U))
    {
        return false;
    }
    if(((cfg->source_offset % (int16_t)cfg->transfer_size) != 0) ||
       ((cfg->destination_offset % (int16_t)cfg->transfer_size) != 0))
    {
        return false;
    }
    if((cfg->source_modulo > 31U) || (cfg->destination_modulo > 31U) ||
       !address_ok(cfg->source, cfg->transfer_size, cfg->source_modulo) ||
       !address_ok(cfg->destination, cfg->transfer_size, cfg->destination_modulo))
    {
        return false;
    }
    if(cfg->irq_prio > 15U)
    {
        return false;
    }

    dma_channel_t c = {
        .callback           = cfg->callback,
        .minor_bytes        = cfg->minor_bytes,
        .source_offset      = cfg->source_offset,
        .destination_offset = cfg->destination_offset,
        .transfer_size      = cfg->transfer_size,
        .source_modulo      = cfg->source_modulo,
        .destination_modulo = cfg->destination_modulo,
        .used               = true,
        .os_aware           = cfg->os_aware,
        .half_irq           = cfg->half_irq,
        .one_shot           = cfg->one_shot,
        .debug_tp           = cfg->debug_tp && cfg->one_shot,
    };

    int32_t slast;
    int32_t dlast;
    if(!last_adjustments(&c, cfg->major_count, &slast, &dlast))
    {
        return false;
    }

    /* ----- allocation ----- */
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    if(channels[channel].used)
    {
        CPU_CRITICAL_EXIT();
        return false;
    }
    channels[channel] = c;
    CPU_CRITICAL_EXIT();

    /* ----- hardware (the channel is idle: ERQ was cleared in DMA_init) ----- */
    uint8_t size_code = (cfg->transfer_size == 1U) ? 0U : (cfg->transfer_size == 2U) ? 1U : 2U;

    dmamux->CHCFG[channel] = 0;             /* the source must be changed while disabled */

    dma->TCD[channel].CSR           = 0;
    dma->TCD[channel].SADDR         = (uint32_t)(uintptr_t)cfg->source;
    dma->TCD[channel].SOFF          = (uint16_t)cfg->source_offset;
    dma->TCD[channel].ATTR          = (uint16_t)(DMA_ATTR_SSIZE(size_code) | DMA_ATTR_SMOD(cfg->source_modulo) |
                                                 DMA_ATTR_DSIZE(size_code) | DMA_ATTR_DMOD(cfg->destination_modulo));
    dma->TCD[channel].NBYTES_MLNO   = cfg->minor_bytes;
    dma->TCD[channel].SLAST         = (uint32_t)slast;
    dma->TCD[channel].DADDR         = (uint32_t)(uintptr_t)cfg->destination;
    dma->TCD[channel].DOFF          = (uint16_t)cfg->destination_offset;
    dma->TCD[channel].CITER_ELINKNO = DMA_CITER_ELINKNO_CITER(cfg->major_count);
    dma->TCD[channel].BITER_ELINKNO = DMA_BITER_ELINKNO_BITER(cfg->major_count);
    dma->TCD[channel].DLAST_SGA     = (uint32_t)dlast;

    bool irq = (c.callback != (DMA_callback_t)0) || c.debug_tp;
    uint16_t csr = 0U;
    if(irq)
    {
        csr |= DMA_CSR_INTMAJOR_MASK;
        if(c.half_irq)
        {
            csr |= DMA_CSR_INTHALF_MASK;
        }
    }
    if(c.one_shot)
    {
        csr |= DMA_CSR_DREQ_MASK;
    }
    dma->TCD[channel].CSR = csr;

    dma->CDNE = DMA_CDNE_CDNE(channel);
    dma->CINT = DMA_CINT_CINT(channel);
    dma->CERR = DMA_CERR_CERR(channel);
    dma->SEEI = DMA_SEEI_SEEI(channel);     /* errors go to DMA_Error_IRQHandler */

    NVIC_ClearPendingIRQ(dma_IRQn[0][channel]);
    if(irq)
    {
        NVIC_SetPriority(dma_IRQn[0][channel], cfg->irq_prio);
        NVIC_EnableIRQ(dma_IRQn[0][channel]);
    } else
    {
        NVIC_DisableIRQ(dma_IRQn[0][channel]);
    }

    /* The request line is connected now; ERQ decides when it is served */
    dmamux->CHCFG[channel] = (uint8_t)(DMAMUX_CHCFG_SOURCE(cfg->request_source) | DMAMUX_CHCFG_ENBL_MASK);

    return true;
}

bool DMA_set_transfer(uint8_t channel, volatile const void *source,
                      volatile void *destination, uint16_t major_count)
{
    if((channel >= DMA_CHANNEL_COUNT) || !channels[channel].used || channel_running(channel))
    {
        return false;
    }

    const dma_channel_t *c = &channels[channel];

    if(major_count == 0U)
    {
        major_count = (uint16_t)(dma->TCD[channel].BITER_ELINKNO & DMA_BITER_ELINKNO_BITER_MASK);
    }
    if((major_count > 0x7FFFU) || (c->half_irq && (major_count < 2U)))
    {
        return false;
    }
    if(((source != (volatile const void *)0) && !address_ok(source, c->transfer_size, c->source_modulo)) ||
       ((destination != (volatile void *)0) && !address_ok(destination, c->transfer_size, c->destination_modulo)))
    {
        return false;
    }

    int32_t slast;
    int32_t dlast;
    if(!last_adjustments(c, major_count, &slast, &dlast))
    {
        return false;
    }

    if(source != (volatile const void *)0)
    {
        dma->TCD[channel].SADDR = (uint32_t)(uintptr_t)source;
    }
    if(destination != (volatile void *)0)
    {
        dma->TCD[channel].DADDR = (uint32_t)(uintptr_t)destination;
    }
    dma->TCD[channel].SLAST         = (uint32_t)slast;
    dma->TCD[channel].DLAST_SGA     = (uint32_t)dlast;
    dma->TCD[channel].CITER_ELINKNO = DMA_CITER_ELINKNO_CITER(major_count);
    dma->TCD[channel].BITER_ELINKNO = DMA_BITER_ELINKNO_BITER(major_count);

    return true;
}

bool DMA_start(uint8_t channel)
{
    if((channel >= DMA_CHANNEL_COUNT) || !channels[channel].used)
    {
        return false;
    }

    dma->CDNE = DMA_CDNE_CDNE(channel);     /* DONE of the previous major loop */
    dma->CINT = DMA_CINT_CINT(channel);
    if(channels[channel].debug_tp)
    {
        debug_tp_dma_begin();
        trace_dma(true, channel);       /* iteration 6: DMA row of the Gantt chart */
    }
    dma->SERQ = DMA_SERQ_SERQ(channel);

    return true;
}

bool DMA_stop(uint8_t channel)
{
    if((channel >= DMA_CHANNEL_COUNT) || !channels[channel].used)
    {
        return false;
    }

    dma->CERQ = DMA_CERQ_CERQ(channel);
    if(channels[channel].debug_tp)
    {
        debug_tp_dma_end();
        trace_dma(false, channel);
    }

    return true;
}

uint16_t DMA_get_CITER(uint8_t channel)
{
    if(channel >= DMA_CHANNEL_COUNT)
    {
        return 0U;
    }

    return (uint16_t)(dma->TCD[channel].CITER_ELINKNO & DMA_CITER_ELINKNO_CITER_MASK);
}

uint32_t DMA_get_last_error(void)
{
    return last_error;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief Alignment checks: the address must be aligned to the transfer size
 *        and, with modulo n, to the 2^n byte circular buffer.
 */
static bool address_ok(volatile const void *address, uint8_t transfer_size, uint8_t modulo)
{
    uintptr_t a = (uintptr_t)address;

    if((a % transfer_size) != 0U)
    {
        return false;
    }
    if((modulo != 0U) && ((a & ((1UL << modulo) - 1UL)) != 0U))
    {
        return false;
    }

    return true;
}

/**
 * @brief SLAST / DLAST_SGA: bring the addresses back to the start of the
 *        buffers at the end of the major loop (0 with a circular buffer).
 */
static bool last_adjustments(const dma_channel_t *c, uint16_t major_count,
                             int32_t *slast, int32_t *dlast)
{
    int64_t transfers = (int64_t)(c->minor_bytes / c->transfer_size) * (int64_t)major_count;
    int64_t s = (int64_t)c->source_offset * transfers;
    int64_t d = (int64_t)c->destination_offset * transfers;

    if((s > INT32_MAX) || (s < INT32_MIN) || (d > INT32_MAX) || (d < INT32_MIN))
    {
        return false;
    }

    *slast = (c->source_modulo != 0U) ? 0 : (int32_t)(-s);
    *dlast = (c->destination_modulo != 0U) ? 0 : (int32_t)(-d);

    return true;
}

/**
 * @brief true if the channel accepts requests or is moving data right now.
 *        Its TCD must not be rewritten in that case.
 */
static bool channel_running(uint8_t channel)
{
    return ((dma->ERQ & (1UL << channel)) != 0U) ||
           ((dma->TCD[channel].CSR & DMA_CSR_ACTIVE_MASK) != 0U);
}

/**
 * @brief Common body of the channel interrupts.
 */
static void channel_irq(uint8_t channel)
{
    if(channels[channel].os_aware)
    {
        ISR_OS_ENTER();
        channel_service(channel);
        ISR_OS_EXIT();
    } else
    {
        ISR_SHORT_ENTER();
        channel_service(channel);
        ISR_SHORT_EXIT();
    }
}

static void channel_service(uint8_t channel)
{
    const dma_channel_t *c = &channels[channel];
    DMA_event_t event = DMA_EVENT_MAJOR;

    dma->CINT = DMA_CINT_CINT(channel);

    if(c->half_irq)
    {
        /* INTHALF fires when CITER reaches BITER/2; after the major loop CITER
         * is reloaded with BITER. Both events share the INT flag. */
        uint16_t citer = (uint16_t)(dma->TCD[channel].CITER_ELINKNO & DMA_CITER_ELINKNO_CITER_MASK);
        uint16_t biter = (uint16_t)(dma->TCD[channel].BITER_ELINKNO & DMA_BITER_ELINKNO_BITER_MASK);

        if(citer <= (uint16_t)(biter / 2U))
        {
            event = DMA_EVENT_HALF;
        }
    }

    if((event == DMA_EVENT_MAJOR) && c->debug_tp)
    {
        debug_tp_dma_end();
        trace_dma(false, channel);
    }

    if(c->callback != (DMA_callback_t)0)
    {
        c->callback(channel, event);
    }
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES
 ******************************************************************************/

void DMA0_IRQHandler(void)  { channel_irq(0U);  }
void DMA1_IRQHandler(void)  { channel_irq(1U);  }
void DMA2_IRQHandler(void)  { channel_irq(2U);  }
void DMA3_IRQHandler(void)  { channel_irq(3U);  }
void DMA4_IRQHandler(void)  { channel_irq(4U);  }
void DMA5_IRQHandler(void)  { channel_irq(5U);  }
void DMA6_IRQHandler(void)  { channel_irq(6U);  }
void DMA7_IRQHandler(void)  { channel_irq(7U);  }
void DMA8_IRQHandler(void)  { channel_irq(8U);  }
void DMA9_IRQHandler(void)  { channel_irq(9U);  }
void DMA10_IRQHandler(void) { channel_irq(10U); }
void DMA11_IRQHandler(void) { channel_irq(11U); }
void DMA12_IRQHandler(void) { channel_irq(12U); }
void DMA13_IRQHandler(void) { channel_irq(13U); }
void DMA14_IRQHandler(void) { channel_irq(14U); }
void DMA15_IRQHandler(void) { channel_irq(15U); }

/**
 * @brief Shared error interrupt: stops every channel with an error and
 *        reports it (kernel-aware: the callbacks may post).
 */
void DMA_Error_IRQHandler(void)
{
    ISR_OS_ENTER();

    uint32_t errors = dma->ERR;
    last_error = dma->ES;

    for(uint8_t ch = 0; (ch < DMA_CHANNEL_COUNT) && (errors != 0U); ch++)
    {
        if((errors & (1UL << ch)) == 0U)
        {
            continue;
        }
        errors &= ~(1UL << ch);

        dma->CERQ = DMA_CERQ_CERQ(ch);
        dma->CERR = DMA_CERR_CERR(ch);

        if(channels[ch].debug_tp)
        {
            debug_tp_dma_end();
            trace_dma(false, ch);
        }
        if(channels[ch].callback != (DMA_callback_t)0)
        {
            channels[ch].callback(ch, DMA_EVENT_ERROR);
        }
    }

    ISR_OS_EXIT();
}
