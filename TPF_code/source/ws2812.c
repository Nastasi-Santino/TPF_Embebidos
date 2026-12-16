/***************************************************************************//**
  @file     ws2812.c
  @brief    WS2812B LED chain driver: FTM3 PWM + eDMA, for uC/OS-III
  @details  See ws2812.h. Timing of one frame (bus clock 50 MHz):
              1 lead + 1536 data (+ 24 probe) + 241 reset slots of 1.26 us
              = 2.24 ms (2.27 ms with the probe), one interrupt at the end.

            Synchronization:
              - mutex: serializes the API between tasks (frame buffer, LUT,
                FTM/DMA start-up sequence).
              - done_sem: posted by the DMA callback (kernel-aware ISR) when
                a frame ends; the task that needs the buffer pends on it.
              - busy: true while a frame is in flight. Set by the task before
                starting the DMA, cleared by the callback at the end or by
                the task when it aborts a frame (in a critical section); the
                callback ignores a frame that was already aborted.
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "ws2812.h"
#include "ftm.h"
#include "dma.h"
#include "gpio.h"
#include "hardware.h"
#include <os.h>
#include <string.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define MS_TO_TICKS(ms)     ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))

#define BITS_PER_LED        24U
#define CHANNELS            (WS2812_LED_COUNT * 3U)

/* Frame layout, in slots (one slot = one PWM period = one bit) */
#define LEAD_SLOTS          1U
#define DATA_SLOTS          (WS2812_LED_COUNT * BITS_PER_LED)
#ifdef WS2812_PIN_FEEDBACK
#define PROBE_SLOTS         24U         /**< Extra bits that only reach DOUT of the last LED */
#else
#define PROBE_SLOTS         0U
#endif
/* Computed with the nominal period; +1 covers a slightly shorter real one */
#define RESET_SLOTS         ((((WS2812_RESET_US * 1000U) + WS2812_T_BIT_NS - 1U) / WS2812_T_BIT_NS) + 1U)
#define FRAME_SLOTS         (LEAD_SLOTS + DATA_SLOTS + PROBE_SLOTS + RESET_SLOTS)

#define DATA_START          LEAD_SLOTS
#define PROBE_START         (DATA_START + DATA_SLOTS)
#define RESET_START         (PROBE_START + PROBE_SLOTS)

/* The DMA moves slots 1..FRAME_SLOTS-1 (slot 0 is loaded before starting).
 * CITER/BITER have 15 bits when channel linking is off. */
_Static_assert((FRAME_SLOTS - 1U) <= 32767U, "frame too long for one DMA major loop");

/* After an aborted frame the line must stay low for the reset time before
 * the next one: whole ticks, +1 because the first tick may be partial. */
#define GAP_TICKS           ((OS_TICK)((((WS2812_RESET_US * (uint32_t)OSCfg_TickRate_Hz) + 999999U) / 1000000U) + 1U))

#define PRESENCE_MISSES     2U          /**< Frames without probe bits before "absent" */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

#if WS2812_DMA_32BIT
typedef uint32_t slot_t;
#else
typedef uint16_t slot_t;
#endif

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static bool compute_timing(void);
static bool hardware_init(void);
static void build_lut(void);
static void encode(const ws2812_rgb_t *leds);
static bool start_frame(void);
static bool wait_idle(uint32_t timeout_ms);
static void abort_frame(void);
static void stop_line_low(void);
static void dma_callback(uint8_t channel, DMA_event_t event);
static uint16_t cycles_to_us(uint32_t cycles);
#ifdef WS2812_PIN_FEEDBACK
static void feedback_init(void);
static void feedback_clear(void);
static void feedback_update(void);
#endif

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

#if WS2812_GAMMA
/** round(255 * (v / 255)^2.2) */
static const uint8_t gamma22[256] = {
      0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   1,
      1,   1,   1,   1,   1,   1,   1,   1,   1,   2,   2,   2,   2,   2,   2,   2,
      3,   3,   3,   3,   3,   4,   4,   4,   4,   5,   5,   5,   5,   6,   6,   6,
      6,   7,   7,   7,   8,   8,   8,   9,   9,   9,  10,  10,  11,  11,  11,  12,
     12,  13,  13,  13,  14,  14,  15,  15,  16,  16,  17,  17,  18,  18,  19,  19,
     20,  20,  21,  22,  22,  23,  23,  24,  25,  25,  26,  26,  27,  28,  28,  29,
     30,  30,  31,  32,  33,  33,  34,  35,  35,  36,  37,  38,  39,  39,  40,  41,
     42,  43,  43,  44,  45,  46,  47,  48,  49,  49,  50,  51,  52,  53,  54,  55,
     56,  57,  58,  59,  60,  61,  62,  63,  64,  65,  66,  67,  68,  69,  70,  71,
     73,  74,  75,  76,  77,  78,  79,  81,  82,  83,  84,  85,  87,  88,  89,  90,
     91,  93,  94,  95,  97,  98,  99, 100, 102, 103, 105, 106, 107, 109, 110, 111,
    113, 114, 116, 117, 119, 120, 121, 123, 124, 126, 127, 129, 130, 132, 133, 135,
    137, 138, 140, 141, 143, 145, 146, 148, 149, 151, 153, 154, 156, 158, 159, 161,
    163, 165, 166, 168, 170, 172, 173, 175, 177, 179, 181, 182, 184, 186, 188, 190,
    192, 194, 196, 197, 199, 201, 203, 205, 207, 209, 211, 213, 215, 217, 219, 221,
    223, 225, 227, 229, 231, 234, 236, 238, 240, 242, 244, 246, 248, 251, 253, 255,
};
#endif

/* Owned by the holder of the mutex while no frame is in flight */
static slot_t   frame[FRAME_SLOTS];     /**< One duty cycle (CnV) per bit, read by the DMA */
static uint8_t  level[CHANNELS];        /**< Channel values after LUT and limiter (G, R, B) */
static uint8_t  lut[256];               /**< gamma + brightness */
static slot_t   t0h_ticks;
static slot_t   t1h_ticks;
static uint16_t period_ticks;
static uint32_t stop_cycles;            /**< CPU cycles of 2 bit periods (stop_line_low()) */

static OS_MUTEX mutex;
static OS_SEM   done_sem;
static bool     initialized;

static volatile bool    busy;           /**< A frame is in flight */
static volatile bool    need_gap;       /**< The last frame ended abnormally */
static volatile bool    lut_dirty = true;
static volatile uint8_t brightness = WS2812_DEFAULT_BRIGHTNESS;

static volatile ws2812_status_t stats;  /**< Counters (some written by the ISR) */

#ifdef WS2812_PIN_FEEDBACK
static PORT_Type * const ports[] = PORT_BASE_PTRS;
static uint8_t           misses;        /**< Consecutive frames without probe bits */
#endif

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool ws2812_init(void)
{
    static ws2812_rgb_t off[WS2812_LED_COUNT];      /* zero: every LED off */
    OS_ERR err;

    if(initialized)
    {
        return true;
    }

    if(!compute_timing())
    {
        return false;
    }

    OSMutexCreate(&mutex, (CPU_CHAR *)"WS2812", &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }
    OSSemCreate(&done_sem, (CPU_CHAR *)"WS2812 done", (OS_SEM_CTR)0, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    /* Constant parts of the frame: lead and reset low, probe bits = '0' */
    memset(frame, 0, sizeof(frame));
    for(uint32_t i = PROBE_START; i < RESET_START; i++)
    {
        frame[i] = t0h_ticks;
    }

    if(!hardware_init())
    {
        return false;
    }

    stats.presence = WS2812_PRESENCE_UNKNOWN;
    initialized = true;

    /* Dark matrix from the start. It also proves the whole path: if this
     * frame does not go out, the frame is aborted (DMA stopped, line low)
     * and the caller learns that the matrix is not working. */
    if(!ws2812_show(off) || !ws2812_wait(WS2812_TIMEOUT_MS))
    {
        if(busy)
        {
            abort_frame();
        }
        return false;
    }

    return stats.dma_errors == 0U;
}

bool ws2812_show(const ws2812_rgb_t leds[WS2812_LED_COUNT])
{
    OS_ERR err;
    bool   ok;

    if(!initialized || (leds == (const ws2812_rgb_t *)0))
    {
        return false;
    }

    OSMutexPend(&mutex, (OS_TICK)0, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    /* The buffer is in use until the previous frame has gone out */
    if(!wait_idle(WS2812_TIMEOUT_MS))
    {
        abort_frame();
    }

    if(need_gap)
    {
        /* Abnormal end (abort or DMA error): the line is low again, keep it
         * low for the reset time so the LEDs do not join two frames */
        OSTimeDly(GAP_TICKS, OS_OPT_TIME_DLY, &err);
        need_gap = false;
    }

    encode(leds);
    ok = start_frame();

    OSMutexPost(&mutex, OS_OPT_POST_NONE, &err);

    return ok;
}

bool ws2812_wait(uint32_t timeout_ms)
{
    OS_ERR err;
    bool   idle;

    if(!initialized)
    {
        return false;
    }

    OSMutexPend(&mutex, (OS_TICK)0, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }
    idle = wait_idle(timeout_ms);
    OSMutexPost(&mutex, OS_OPT_POST_NONE, &err);

    return idle;
}

void ws2812_set_brightness(uint8_t value)
{
    brightness = value;     /* 8-bit store: atomic */
    lut_dirty  = true;      /* rebuilt by the next ws2812_show() */
}

uint8_t ws2812_get_brightness(void)
{
    return brightness;
}

ws2812_presence_t ws2812_get_presence(void)
{
    return stats.presence;
}

void ws2812_get_status(ws2812_status_t *status)
{
    if(status == (ws2812_status_t *)0)
    {
        return;
    }

    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();                           /* consistent snapshot */
    status->frames           = stats.frames;
    status->dma_errors       = stats.dma_errors;
    status->timeouts         = stats.timeouts;
    status->limited_frames   = stats.limited_frames;
    status->current_ma       = stats.current_ma;
    status->bit_ns           = stats.bit_ns;
    status->encode_us_last   = stats.encode_us_last;
    status->encode_us_max    = stats.encode_us_max;
    status->presence         = stats.presence;
    status->presence_changes = stats.presence_changes;
    CPU_CRITICAL_EXIT();
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief Bit timing in FTM ticks from the bus clock, checked against the
 *        datasheet tolerances.
 */
static bool compute_timing(void)
{
    uint32_t outdiv2 = (SIM->CLKDIV1 & SIM_CLKDIV1_OUTDIV2_MASK) >> SIM_CLKDIV1_OUTDIV2_SHIFT;
    uint32_t bus_khz = (SystemCoreClock / (outdiv2 + 1U)) / 1000U;

    if(bus_khz == 0U)
    {
        return false;
    }

    /* ticks = round(f * t) */
    uint32_t period = ((bus_khz * WS2812_T_BIT_NS) + 500000U) / 1000000U;
    uint32_t t0h    = ((bus_khz * WS2812_T0H_NS) + 500000U) / 1000000U;
    uint32_t t1h    = ((bus_khz * WS2812_T1H_NS) + 500000U) / 1000000U;

    /* back to ns, to check the tolerances */
    uint32_t period_ns = (period * 1000000U) / bus_khz;
    uint32_t t0h_ns    = (t0h * 1000000U) / bus_khz;
    uint32_t t1h_ns    = (t1h * 1000000U) / bus_khz;

    if((period > 0xFFFFU) || (WS2812_TRIGGER_TICK == 0U) || (WS2812_TRIGGER_TICK >= t0h) ||
       (t1h >= period) ||
       (period_ns + 600U < WS2812_T_BIT_NS) || (period_ns > WS2812_T_BIT_NS + 600U) ||
       (t0h_ns + 150U < WS2812_T0H_NS) || (t0h_ns > WS2812_T0H_NS + 150U) ||
       (t1h_ns + 150U < WS2812_T1H_NS) || (t1h_ns > WS2812_T1H_NS + 150U))
    {
        return false;
    }

    period_ticks = (uint16_t)period;
    t0h_ticks    = (slot_t)t0h;
    t1h_ticks    = (slot_t)t1h;
    stats.bit_ns = (uint16_t)period_ns;
    stop_cycles  = ((2U * period_ns * (SystemCoreClock / 1000000U)) / 1000U) + 16U;

    return true;
}

/**
 * @brief FTM3 (PWM + trigger), DMA channel and feedback pin.
 */
static bool hardware_init(void)
{
    const FTM_config_t ftm_cfg = {
        .ftm_num    = WS2812_FTM,
        .clock      = FTM_CLOCK_SYSTEM,         /* bus clock */
        .prescaler  = FTM_PRESCALER_1,
        .count_mode = FTM_COUNT_UP,             /* edge aligned */
        .modulo     = (uint16_t)(period_ticks - 1U),
        .update     = FTM_UPDATE_PERIOD_END,    /* each CnV lasts exactly one period */
        .irq_prio   = IRQ_PRIO_FTM,
        .os_aware   = false,                    /* no FTM interrupts are used */
    };

    const DMA_channel_config_t dma_cfg = {
        .request_source     = FTM_dma_request_source(WS2812_FTM, WS2812_FTM_CH_TRIGGER),
        .source             = &frame[1],
        .destination        = FTM_value_address(WS2812_FTM, WS2812_FTM_CH_PWM),
        .transfer_size      = (uint8_t)sizeof(slot_t),
        .minor_bytes        = (uint8_t)sizeof(slot_t),
        .source_offset      = (int16_t)sizeof(slot_t),
        .destination_offset = 0,                /* always the same CnV */
        .major_count        = (uint16_t)(FRAME_SLOTS - 1U),
        .one_shot           = true,             /* the channel stops at the end of the frame */
        .half_irq           = false,
        .callback           = dma_callback,
        .irq_prio           = IRQ_PRIO_DMA,
        .os_aware           = true,             /* the callback posts done_sem */
        .debug_tp           = true,             /* TP5 high while a frame is sent */
    };

    if(!FTM_init(&ftm_cfg) ||
       !FTM_configure_pwm(WS2812_FTM, WS2812_FTM_CH_PWM, FTM_PWM_HIGH_TRUE, 0U,
                          PIN_WS2812, PIN_WS2812_MUX) ||
       !FTM_configure_compare(WS2812_FTM, WS2812_FTM_CH_TRIGGER, (uint16_t)WS2812_TRIGGER_TICK) ||
       !FTM_enable_dma_request(WS2812_FTM, WS2812_FTM_CH_TRIGGER, true))
    {
        return false;
    }

    if(!DMA_init(IRQ_PRIO_DMA_ERROR) || !DMA_configure_channel(WS2812_DMA_CH, &dma_cfg))
    {
        return false;
    }

#ifdef WS2812_PIN_FEEDBACK
    feedback_init();
#endif

    return true;
}

/**
 * @brief lut[v] = gamma(v) scaled by the brightness. A non-zero color never
 *        becomes 0 because of the brightness (it would vanish at low levels).
 */
static void build_lut(void)
{
    uint32_t b = brightness;

    for(uint32_t v = 0; v < 256U; v++)
    {
#if WS2812_GAMMA
        uint32_t x = gamma22[v];
#else
        uint32_t x = v;
#endif
        uint32_t y = ((x * b) + 127U) / 255U;

        if((y == 0U) && (v != 0U) && (b != 0U))
        {
            y = 1U;
        }
        lut[v] = (uint8_t)y;
    }
}

/**
 * @brief Colors -> LUT -> current limiter -> one duty cycle per bit.
 *        Runs with the frame buffer free (previous frame finished).
 */
static void encode(const ws2812_rgb_t *leds)
{
    uint32_t start = DWT->CYCCNT;
    uint32_t sum   = 0U;
    uint32_t i;

    if(lut_dirty)
    {
        lut_dirty = false;      /* a change during the build just rebuilds next time */
        build_lut();
    }

    /* 1. LUT, in transmission order (G, R, B) */
    for(i = 0; i < WS2812_LED_COUNT; i++)
    {
        uint8_t g = lut[leds[i].g];
        uint8_t r = lut[leds[i].r];
        uint8_t b = lut[leds[i].b];

#if WS2812_ORDER_RGB
        level[(3U * i) + 0U] = r;
        level[(3U * i) + 1U] = g;
#else
        level[(3U * i) + 0U] = g;
        level[(3U * i) + 1U] = r;
#endif
        level[(3U * i) + 2U] = b;
        sum += (uint32_t)g + r + b;
    }

    /* 2. Current limiter: scale the whole frame (keeps the colors) */
    const uint32_t idle_ma = WS2812_LED_COUNT * WS2812_IDLE_MA_PER_LED;
    uint32_t led_ma = ((sum * WS2812_MA_PER_CHANNEL) + 254U) / 255U;    /* rounded up */
    bool     limited = false;

    if((idle_ma + led_ma) > WS2812_CURRENT_LIMIT_MA)
    {
        uint32_t avail = (WS2812_CURRENT_LIMIT_MA > idle_ma) ? (WS2812_CURRENT_LIMIT_MA - idle_ma) : 0U;
        uint32_t scale = (avail * 256U) / led_ma;                       /* 8.8 fixed point, < 256 */

        sum = 0U;
        for(i = 0; i < CHANNELS; i++)
        {
            uint32_t v = level[i];

            if(v != 0U)
            {
                v = (v * scale) >> 8;
                if((v == 0U) && (avail != 0U))
                {
                    v = 1U;
                }
                level[i] = (uint8_t)v;
                sum += v;
            }
        }
        led_ma  = ((sum * WS2812_MA_PER_CHANNEL) + 254U) / 255U;
        limited = true;
    }

    /* 3. Bits, MSB first: one duty cycle per PWM period */
    slot_t       *p   = &frame[DATA_START];
    const slot_t  one = t1h_ticks;
    const slot_t  zero = t0h_ticks;

    for(i = 0; i < CHANNELS; i++)
    {
        uint32_t v = level[i];

        p[0] = (v & 0x80U) ? one : zero;
        p[1] = (v & 0x40U) ? one : zero;
        p[2] = (v & 0x20U) ? one : zero;
        p[3] = (v & 0x10U) ? one : zero;
        p[4] = (v & 0x08U) ? one : zero;
        p[5] = (v & 0x04U) ? one : zero;
        p[6] = (v & 0x02U) ? one : zero;
        p[7] = (v & 0x01U) ? one : zero;
        p += 8;
    }

    /* Statistics (the ISR does not touch these fields) */
    uint16_t us = cycles_to_us(DWT->CYCCNT - start);

    stats.current_ma     = (uint16_t)(idle_ma + led_ma);
    stats.encode_us_last = us;
    if(us > stats.encode_us_max)
    {
        stats.encode_us_max = us;
    }
    if(limited)
    {
        stats.limited_frames++;
    }
}

/**
 * @brief Starts the frame: FTM stopped -> first bit loaded by hand -> DMA
 *        armed -> FTM running. With FTMEN = 0 the value the DMA writes in
 *        period k is used in period k+1, hence slot 0 is loaded here.
 */
static bool start_frame(void)
{
    OS_ERR err;

    FTM_disable(WS2812_FTM);
    FTM_reset_counter(WS2812_FTM);
    FTM_set_value(WS2812_FTM, WS2812_FTM_CH_PWM, (uint16_t)frame[0]);  /* stopped: applied now */
    FTM_clear_flag(WS2812_FTM, WS2812_FTM_CH_TRIGGER);                 /* stale DMA request */
#ifdef WS2812_PIN_FEEDBACK
    feedback_clear();
#endif

    OSSemSet(&done_sem, (OS_SEM_CTR)0, &err);   /* no transfer in flight: drop stale posts */
    busy = true;

    if(!DMA_set_transfer(WS2812_DMA_CH, &frame[1], (volatile void *)0, (uint16_t)(FRAME_SLOTS - 1U)) ||
       !DMA_start(WS2812_DMA_CH))
    {
        busy = false;
        return false;
    }

    if(!FTM_enable(WS2812_FTM))
    {
        DMA_stop(WS2812_DMA_CH);
        busy = false;
        return false;
    }

    return true;
}

/**
 * @brief Blocks until no frame is in flight.
 * @return false if the frame did not end in time.
 */
static bool wait_idle(uint32_t timeout_ms)
{
    OS_ERR  err;
    OS_TICK ticks = MS_TO_TICKS(timeout_ms);

    if(ticks < 2u)
    {
        ticks = 2u;     /* 1 tick may expire right away */
    }

    while(busy)
    {
        (void)OSSemPend(&done_sem, ticks, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);
        if(err != OS_ERR_NONE)
        {
            return !busy;   /* timeout (or a post just after it) */
        }
        /* a post from an earlier frame: check busy again */
    }

    return true;
}

/**
 * @brief Gives up a frame that never ended: DMA stopped, line low, FTM
 *        stopped.
 */
static void abort_frame(void)
{
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    busy = false;           /* a late callback will ignore this frame */
    CPU_CRITICAL_EXIT();

    DMA_stop(WS2812_DMA_CH);
    stop_line_low();

    stats.timeouts++;
    need_gap = true;
}

/**
 * @brief Leaves DIN low and the FTM stopped after a frame cut halfway (the
 *        line may be in the middle of a high pulse). CnV = 0 is loaded at
 *        the end of the current period, so after two periods the line is
 *        low for sure; then the counter can stop (the pin keeps its level).
 *        Waits ~2.5 us: only on the error paths (abort, DMA error).
 */
static void stop_line_low(void)
{
    uint32_t start = DWT->CYCCNT;

    FTM_set_value(WS2812_FTM, WS2812_FTM_CH_PWM, 0U);
    while((DWT->CYCCNT - start) < stop_cycles)
    {
        /* two bit periods */
    }
    FTM_disable(WS2812_FTM);
}

/**
 * @brief DMA callback (kernel-aware ISR, priority IRQ_PRIO_DMA).
 */
static void dma_callback(uint8_t channel, DMA_event_t event)
{
    OS_ERR err;

    (void)channel;

    if(!busy)
    {
        return;             /* frame already aborted by the task */
    }

    if(event == DMA_EVENT_MAJOR)
    {
        /* The reset slots already kept the line low for WS2812_RESET_US */
        FTM_disable(WS2812_FTM);
        stats.frames++;
#ifdef WS2812_PIN_FEEDBACK
        feedback_update();
#endif
    } else
    {
        /* DMA error (the driver already stopped the channel) */
        stop_line_low();
        stats.dma_errors++;
        need_gap = true;
    }

    busy = false;
    OSSemPost(&done_sem, OS_OPT_POST_1, &err);
}

static uint16_t cycles_to_us(uint32_t cycles)
{
    uint32_t mhz = SystemCoreClock / 1000000U;
    uint32_t us  = (mhz != 0U) ? ((cycles + mhz - 1U) / mhz) : 0U;

    return (us > 0xFFFFU) ? 0xFFFFU : (uint16_t)us;
}

#ifdef WS2812_PIN_FEEDBACK
/**
 * @brief Feedback pin: input with pull-down (no wire = no edges = absent).
 *        IRQC = 0001 sets the port flag on a rising edge WITHOUT interrupt
 *        (it would also request a DMA, but no channel listens to this port).
 */
static void feedback_init(void)
{
    PORT_Type *port = ports[PIN2PORT(WS2812_PIN_FEEDBACK)];
    uint32_t   n    = PIN2NUM(WS2812_PIN_FEEDBACK);

    gpioMode(WS2812_PIN_FEEDBACK, INPUT_PULLDOWN);
    port->PCR[n] = (port->PCR[n] & ~(PORT_PCR_IRQC_MASK | PORT_PCR_ISF_MASK)) | PORT_PCR_IRQC(1U);
    port->ISFR   = 1UL << n;
}

static void feedback_clear(void)
{
    ports[PIN2PORT(WS2812_PIN_FEEDBACK)]->ISFR = 1UL << PIN2NUM(WS2812_PIN_FEEDBACK);
}

/**
 * @brief End of a frame: the probe bits went out of DOUT of the last LED
 *        if, and only if, the whole chain is there. Called from the ISR.
 */
static void feedback_update(void)
{
    PORT_Type *port = ports[PIN2PORT(WS2812_PIN_FEEDBACK)];
    uint32_t   mask = 1UL << PIN2NUM(WS2812_PIN_FEEDBACK);
    bool       seen = (port->ISFR & mask) != 0U;

    port->ISFR = mask;

    if(seen)
    {
        misses = 0U;
        if(stats.presence != WS2812_PRESENCE_PRESENT)
        {
            stats.presence = WS2812_PRESENCE_PRESENT;
            stats.presence_changes++;
        }
    } else if(misses < PRESENCE_MISSES)
    {
        misses++;
        if((misses >= PRESENCE_MISSES) && (stats.presence != WS2812_PRESENCE_ABSENT))
        {
            stats.presence = WS2812_PRESENCE_ABSENT;
            stats.presence_changes++;
        }
    }
}
#endif
