/***************************************************************************//**
  @file     vis.c
  @brief    Visualization thread
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "vis.h"
#include "led_rgb.h"
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define MS_TO_TICKS(ms)  ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))

#define MSG_PACK(ev, arg)   ((void *)(uintptr_t)(((uint32_t)(ev) & 0xFFU) | ((uint32_t)(arg) << 8)))
#define MSG_EVENT(msg)      ((vis_event_t)((uintptr_t)(msg) & 0xFFU))
#define MSG_ARG(msg)        ((uint8_t)(((uintptr_t)(msg) >> 8) & 0xFFU))

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** One step of a LED animation */
typedef struct
{
    led_color_t color;
    uint16_t    ms;
} vis_step_t;

/** A LED animation */
typedef struct
{
    const vis_step_t *steps;
    uint8_t           count;
} vis_pattern_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void handle_event(vis_event_t event, uint8_t arg);
static void start_pattern(const vis_pattern_t *pattern);
static void advance_pattern(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static OS_Q visQ;                       /**< App -> visualization events */

static const vis_step_t steps_granted[]  = { {LED_GREEN, 2000} };
static const vis_step_t steps_wrong[]    = { {LED_RED, 150}, {LED_OFF, 150}, {LED_RED, 150}, {LED_OFF, 150} };
static const vis_step_t steps_unknown[]  = { {LED_RED, 600} };
static const vis_step_t steps_card_bad[] = { {LED_YELLOW, 150}, {LED_OFF, 150}, {LED_YELLOW, 150} };
static const vis_step_t steps_blocked[]  = { {LED_RED, 2000} };
static const vis_step_t steps_ok[]       = { {LED_GREEN, 150}, {LED_OFF, 150}, {LED_GREEN, 150} };
static const vis_step_t steps_error[]    = { {LED_MAGENTA, 1000} };

#define PATTERN(s)  { (s), (uint8_t)(sizeof(s) / sizeof((s)[0])) }

static const vis_pattern_t pattern_granted  = PATTERN(steps_granted);
static const vis_pattern_t pattern_wrong    = PATTERN(steps_wrong);
static const vis_pattern_t pattern_unknown  = PATTERN(steps_unknown);
static const vis_pattern_t pattern_card_bad = PATTERN(steps_card_bad);
static const vis_pattern_t pattern_blocked  = PATTERN(steps_blocked);
static const vis_pattern_t pattern_ok       = PATTERN(steps_ok);
static const vis_pattern_t pattern_error    = PATTERN(steps_error);

/* Thread-private state */
static led_color_t          base_color = LED_OFF;   /**< Shown when no animation runs (blue in admin) */
static const vis_pattern_t *pattern;                /**< Animation in progress, or NULL */
static uint8_t              step;                   /**< Current step of the animation */
static OS_TICK              step_end;               /**< OS time at which the step ends */

static volatile uint32_t    dropped;                /**< Events lost because the queue was full */

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool Vis_Init(void)
{
    OS_ERR err;

    OSQCreate(&visQ, "Vis events", (OS_MSG_QTY)VIS_QUEUE_SIZE, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    led_rgb_INIT();

    /* TPF iteration 2: WS2812B matrix driver (DMA) initialization goes here */

    return true;
}

bool Vis_Post(vis_event_t event, uint8_t arg)
{
    OS_ERR err;

    OSQPost(&visQ, MSG_PACK(event, arg), (OS_MSG_SIZE)0u, OS_OPT_POST_FIFO, &err);
    if(err != OS_ERR_NONE)
    {
        dropped++;
        return false;
    }

    return true;
}

void Vis_Task(void *p_arg)
{
    (void)p_arg;

    while(1)
    {
        OS_ERR      err;
        OS_MSG_SIZE size;
        OS_TICK     timeout = 0u;           /* 0: wait forever */
        void       *msg;

        /* While an animation runs, wake up when the current step ends */
        if(pattern != (const vis_pattern_t *)0)
        {
            OS_TICK now  = OSTimeGet(&err);
            int32_t left = (int32_t)(step_end - now);

            if(left <= 0)
            {
                advance_pattern();
                continue;
            }
            timeout = (OS_TICK)left;
        }

        msg = OSQPend(&visQ, timeout, OS_OPT_PEND_BLOCKING, &size, (CPU_TS *)0, &err);

        if(err == OS_ERR_NONE)
        {
            handle_event(MSG_EVENT(msg), MSG_ARG(msg));
        } else if(err != OS_ERR_TIMEOUT)
        {
            /* Should never happen (queue not created?): do not hog the CPU */
            OSTimeDly(MS_TO_TICKS(100U), OS_OPT_TIME_DLY, &err);
        }
        /* OS_ERR_TIMEOUT: the loop advances the animation */
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static void handle_event(vis_event_t event, uint8_t arg)
{
    (void)arg;  /* floor / attempts: used by the matrix in iteration 2 */

    switch(event)
    {
        case VIS_EV_ACCESS_GRANTED: start_pattern(&pattern_granted);  break;
        case VIS_EV_WRONG_PIN:      start_pattern(&pattern_wrong);    break;
        case VIS_EV_ID_UNKNOWN:     start_pattern(&pattern_unknown);  break;
        case VIS_EV_CARD_INVALID:   start_pattern(&pattern_card_bad); break;
        case VIS_EV_USER_BLOCKED:   start_pattern(&pattern_blocked);  break;
        case VIS_EV_CONFIG_OK:      start_pattern(&pattern_ok);       break;
        case VIS_EV_ERROR:          start_pattern(&pattern_error);    break;

        case VIS_EV_ADMIN_ENTER:
            base_color = LED_BLUE;
            if(pattern == (const vis_pattern_t *)0)
            {
                led_rgb_set(base_color);
            }
            break;

        case VIS_EV_ADMIN_EXIT:
            base_color = LED_OFF;
            if(pattern == (const vis_pattern_t *)0)
            {
                led_rgb_set(base_color);
            }
            break;

        default:
            break;
    }
}

static void start_pattern(const vis_pattern_t *p)
{
    OS_ERR err;

    pattern  = p;
    step     = 0U;
    step_end = OSTimeGet(&err) + MS_TO_TICKS(p->steps[0].ms);
    led_rgb_set(p->steps[0].color);
}

static void advance_pattern(void)
{
    step++;

    if(step >= pattern->count)
    {
        pattern = (const vis_pattern_t *)0;
        led_rgb_set(base_color);
        return;
    }

    /* Measured from the previous deadline, so the steps do not drift */
    step_end += MS_TO_TICKS(pattern->steps[step].ms);
    led_rgb_set(pattern->steps[step].color);
}
