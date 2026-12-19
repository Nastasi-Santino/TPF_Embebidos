/***************************************************************************//**
  @file     vis.c
  @brief    Visualization thread
  @details  The thread sleeps on its queue with a timeout equal to the next
            deadline (feedback step, self-test step, animation frame or
            periodic refresh), so it never polls: it wakes up for an event
            or for a deadline.

            The whole frame is drawn from the thread state every time
            (render()): occupancy bars, system columns, animations. An
            animation is not a list of frames but a function of the time
            elapsed since it started (draw_floor()), so a late frame never
            makes it slower or out of step: it just shows the right moment.
            The next frame is due exactly when the picture of an animated
            floor changes (floor_deadline()): a person falling one row per
            40 ms costs one frame per row, not a fixed frame rate. A full
            floor breathes at VIS_PULSE_FRAME_MS; otherwise frames are sent
            on changes and every VIS_REFRESH_MS.

            Iteration 5: exit animation (ANIM_LEAVE), bars filled from the
            bottom (ANIM_FILL: occupancy restored from flash, shown when the
            self-test ends), brightness chosen by the administrator, and the
            hotplug detection with the optional feedback wire (VIS_HOTPLUG).
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "vis.h"
#include "monitor.h"
#include "fault_inject.h"
#include "led_rgb.h"
#include "matrix.h"
#include "ws2812.h"
#include "board.h"
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define MS_TO_TICKS(ms)     ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))
#define TICKS_TO_MS(t)      ((uint32_t)(((uint32_t)(t) * 1000U) / (uint32_t)OSCfg_TickRate_Hz))

#define MSG_PACK(ev, arg)   ((void *)(uintptr_t)(((uint32_t)(ev) & 0xFFU) | ((uint32_t)(arg) << 8)))
#define MSG_EVENT(msg)      ((vis_event_t)((uintptr_t)(msg) & 0xFFU))
#define MSG_ARG(msg)        ((uint8_t)(((uintptr_t)(msg) >> 8) & 0xFFU))

#define VIS_REFRESH_MS      250U    /**< Resend period without changes (hotplug recovery) */
#define VIS_REST_REFRESH_MS 1000U   /**< Iteration 6: the same in rest mode (fewer wake-ups) */
#define VIS_PULSE_FRAME_MS  40U     /**< Frame period while only full floors breathe (25/s) */
#define VIS_SELFTEST        1       /**< 1: matrix self-test at boot (~3.8 s) */
#define VIS_FULL_PULSE      1       /**< 1: full floors breathe (50 % .. 100 %) */

/* Hotplug detection (TPF 3.3.e): only with the feedback wire (board.h) */
#ifdef WS2812_PIN_FEEDBACK
#define VIS_HOTPLUG         1
#else
#define VIS_HOTPLUG         0
#endif
#define VIS_PROBE_MS        100U    /**< Frame period while the matrix is missing (detects the reconnection) */
#define VIS_PRESENCE_MS     3U      /**< After each frame (2.3 ms long): look at its probe bits */

/* Matrix areas, in logical columns (0 = TPF column 1) */
#define FLOOR_WIDTH         2U      /**< Columns 1-2, 3-4, 5-6 */
#define ROWS_PER_PERSON     2U
#define SYS_COL             6U      /**< Columns 7-8: system indicators */
#define SYS_WIDTH           2U

_Static_assert((VIS_FLOORS * FLOOR_WIDTH) + SYS_WIDTH == MATRIX_COLS, "matrix columns");
_Static_assert(VIS_FLOOR_CAPACITY * ROWS_PER_PERSON == MATRIX_ROWS, "matrix rows");

/* Occupancy animations (ms) */
#define DROP_STEP_MS        40U     /**< The new person falls one row per step */
#define FLASH_MS            100U    /**< White flash when it lands */
#define BLINK_MS            150U    /**< A floor that becomes full blinks... */
#define FULL_BLINKS         3U      /**< ...this many times */
#define DENIED_BLINK_MS     100U    /**< Access refused (floor full): red blinks */
#define DENIED_BLINKS       4U
#define DRAIN_STEP_MS       60U     /**< Reset: one row per step, from the top */
#define FILL_STEP_MS        60U     /**< Restored at start-up: one row per step, from the bottom */
#define PULSE_PERIOD_MS     2000U   /**< Breathing of a full floor */
#define PULSE_MIN           128U    /**< Lowest brightness of the breathing (of 255) */

/* Self-test: chain sweep, orientation, colors (see draw_selftest()) */
#define ST_SWEEP_MS         20U     /**< Per LED: 64 x 20 ms */
#define ST_AXES_MS          1200U
#define ST_FILL_MS          200U    /**< Per person */
#define ST_HOLD_MS          500U

#define ST_STEP_AXES        WS2812_LED_COUNT
#define ST_STEP_FILL        (ST_STEP_AXES + 1U)
#define ST_STEP_HOLD        (ST_STEP_FILL + VIS_FLOOR_CAPACITY)
#define ST_STEPS            (ST_STEP_HOLD + 1U)

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** One step of a feedback animation (RGB LED + columns 7-8) */
typedef struct
{
    led_color_t color;
    uint16_t    ms;
} vis_step_t;

/** A feedback animation */
typedef struct
{
    const vis_step_t *steps;
    uint8_t           count;
} vis_pattern_t;

/** Animation of one floor */
typedef enum
{
    ANIM_NONE = 0,
    ANIM_ARRIVE,            /**< A person falls to its place, flash, (full: blinks) */
    ANIM_LEAVE,             /**< A person flashes and rises out of the top */
    ANIM_DENIED,            /**< Floor full and someone tried to enter: red blinks */
    ANIM_DRAIN,             /**< Fewer persons (reset): rows go off from the top */
    ANIM_FILL               /**< More persons at once (restored from flash): rows light up from the bottom */
} anim_t;

/** What Vis shows for one floor */
typedef struct
{
    uint8_t count;          /**< Persons, as sent by the application thread */
    uint8_t from;           /**< Persons before a leave, drain or fill */
    anim_t  anim;
    OS_TICK t0;             /**< Start of the animation (at rest: when it ended) */
} floor_view_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void handle_event(vis_event_t event, uint8_t arg);
static void set_feedback(led_color_t color);
static void start_pattern(const vis_pattern_t *pattern);
static void advance_pattern(void);
static void set_occupancy(uint8_t floor, uint8_t count, uint8_t how);
static void refuse(uint8_t floor);
static OS_TICK next_frame(OS_TICK now);
static OS_TICK floor_deadline(const floor_view_t *v);
static uint32_t fall_ms(const floor_view_t *v);
static uint32_t leave_bottom(const floor_view_t *v);
static void render(void);
static void update_floors(OS_TICK now);
static uint32_t anim_length_ms(const floor_view_t *v);
static void draw_floor(uint8_t f, OS_TICK now);
static void draw_blocks(uint8_t f, uint8_t blocks, uint8_t level, uint8_t factor, uint8_t rows);
static void draw_block_at(uint8_t f, uint8_t bottom_row, rgb_t left, rgb_t right);
static rgb_t bar_color(uint8_t f, uint8_t level, uint8_t side);
static uint8_t pulse_factor(OS_TICK since);
static rgb_t led_to_rgb(led_color_t color);
static OS_TICK ticks_until(OS_TICK deadline, OS_TICK now);
#if VIS_HOTPLUG
static void check_presence(void);
#endif
#if VIS_SELFTEST
static void start_selftest(void);
static void advance_selftest(void);
static void end_selftest(void);
static bool keeps_selftest(vis_event_t event, uint8_t arg);
static uint16_t selftest_ms(uint8_t st);
static void draw_selftest(void);
#endif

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
static const vis_step_t steps_full[]     = { {LED_RED, 150}, {LED_YELLOW, 150}, {LED_RED, 150},
                                             {LED_YELLOW, 150}, {LED_RED, 600} };
#if VIS_HOTPLUG
static const vis_step_t steps_unplugged[] = { {LED_MAGENTA, 150}, {LED_OFF, 150}, {LED_MAGENTA, 150},
                                              {LED_OFF, 150}, {LED_MAGENTA, 150} };
#endif

#define PATTERN(s)  { (s), (uint8_t)(sizeof(s) / sizeof((s)[0])) }

static const vis_pattern_t pattern_granted  = PATTERN(steps_granted);
static const vis_pattern_t pattern_wrong    = PATTERN(steps_wrong);
static const vis_pattern_t pattern_unknown  = PATTERN(steps_unknown);
static const vis_pattern_t pattern_card_bad = PATTERN(steps_card_bad);
static const vis_pattern_t pattern_blocked  = PATTERN(steps_blocked);
static const vis_pattern_t pattern_ok       = PATTERN(steps_ok);
static const vis_pattern_t pattern_error    = PATTERN(steps_error);
static const vis_pattern_t pattern_full     = PATTERN(steps_full);
#if VIS_HOTPLUG
static const vis_pattern_t pattern_unplugged = PATTERN(steps_unplugged);
#endif

/** Brightness level -> ws2812 brightness (about x1.6 per level) */
static const uint8_t brightness_table[VIS_BRIGHTNESS_MAX + 1U] = { 0, 4, 8, 14, 24, 40, 64, 100, 160 };

/** Floor colors (TPF 3.1.a): cool colors, so they never look like a level */
static const rgb_t floor_color[VIS_FLOORS] = {
    { 0,   220, 255 },      /* floor 1: cyan   */
    { 0,   40,  255 },      /* floor 2: blue   */
    { 200, 0,   255 },      /* floor 3: violet */
};

/** Occupancy level colors (TPF 3.1.b): 1, 2, 3, 4 persons (with gamma 2.2) */
static const rgb_t level_color[VIS_FLOOR_CAPACITY] = {
    { 0,   255, 0 },        /* 1: green  */
    { 255, 210, 0 },        /* 2: yellow */
    { 255, 110, 0 },        /* 3: orange */
    { 255, 0,   0 },        /* 4: red (full) */
};

/* Thread-private state (only Vis_Task and the functions it calls use it) */
static bool                 matrix_ok;              /**< The matrix driver initialized */
static bool                 dirty;                  /**< The frame must be redrawn */
static OS_TICK              last_frame;             /**< When the last frame was drawn */
static led_color_t          feedback = LED_OFF;     /**< On the RGB LED and on columns 7-8 */
static led_color_t          base_color = LED_OFF;   /**< Shown when no feedback runs (blue in admin) */
static const vis_pattern_t *pattern;                /**< Feedback in progress, or NULL */
static uint8_t              step;                   /**< Current step of the feedback */
static OS_TICK              step_end;               /**< OS time at which the step ends */
static floor_view_t         floors[VIS_FLOORS];
static vis_colors_t         color_mode = VIS_COLORS_DEFAULT;
static bool                 resting;                /**< Iteration 6: rest mode */
static uint8_t              brightness = VIS_BRIGHTNESS_DEFAULT;    /**< Level (index of brightness_table) */
#if VIS_HOTPLUG
static ws2812_presence_t    presence = WS2812_PRESENCE_UNKNOWN;    /**< As last seen by this thread */
static bool                 presence_due;           /**< A frame was sent: check its probe bits */
#endif
#if VIS_SELFTEST
static bool                 selftest;               /**< Self-test running */
static uint8_t              st_step;
static OS_TICK              st_end;
#endif

/* For the debugger */
static volatile uint32_t    dropped;                /**< Events lost because the queue was full */
static volatile uint32_t    frames_sent;            /**< matrix_show() calls that started a frame */
static volatile uint32_t    frames_failed;          /**< matrix_show() calls that failed */

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool Vis_Init(void)
{
    OS_ERR err;

    OSQCreate(&visQ, (CPU_CHAR *)"Vis events", (OS_MSG_QTY)VIS_QUEUE_SIZE, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    led_rgb_INIT();

    matrix_ok = matrix_init();      /* FTM3 + DMA; leaves every LED off */
    if(matrix_ok)
    {
        matrix_set_brightness(brightness_table[VIS_BRIGHTNESS_DEFAULT]);
    }
    dirty = true;

    return matrix_ok;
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
    OS_ERR err;

    (void)p_arg;

    last_frame = OSTimeGet(&err);
#if VIS_SELFTEST
    if(matrix_ok)
    {
        start_selftest();
    }
#endif

    while(1)
    {
        OS_MSG_SIZE size;
        OS_TICK     now = OSTimeGet(&err);
        OS_TICK     timeout;
        void       *msg;

        sup_checkin(SUP_VIS);           /* iteration 6: alive (the loop runs at least every 250 ms) */

        /* 1. Deadlines that already passed (and the matrix plugged/unplugged) */
#if VIS_HOTPLUG
        if(presence_due && (ticks_until(last_frame + MS_TO_TICKS(VIS_PRESENCE_MS), now) == 0u))
        {
            presence_due = false;
            check_presence();
        }
#endif
        if((pattern != (const vis_pattern_t *)0) && (ticks_until(step_end, now) == 0u))
        {
            advance_pattern();
            continue;
        }
#if VIS_SELFTEST
        if(selftest && (ticks_until(st_end, now) == 0u))
        {
            advance_selftest();
            continue;
        }
#endif

        /* 2. Redraw on change, while something moves, and periodically */
        if(dirty || (ticks_until(next_frame(now), now) == 0u))
        {
            render();
            now = OSTimeGet(&err);
        }

        /* 3. Sleep until an event or the next deadline */
        timeout = ticks_until(next_frame(now), now);
        if(pattern != (const vis_pattern_t *)0)
        {
            OS_TICK t = ticks_until(step_end, now);
            timeout = (t < timeout) ? t : timeout;
        }
#if VIS_SELFTEST
        if(selftest)
        {
            OS_TICK t = ticks_until(st_end, now);
            timeout = (t < timeout) ? t : timeout;
        }
#endif
#if VIS_HOTPLUG
        if(presence_due)
        {
            OS_TICK t = ticks_until(last_frame + MS_TO_TICKS(VIS_PRESENCE_MS), now);
            timeout = (t < timeout) ? t : timeout;
        }
#endif
        if(timeout == 0u)
        {
            timeout = 1u;       /* 0 would mean "forever" */
        }

        msg = OSQPend(&visQ, timeout, OS_OPT_PEND_BLOCKING, &size, (CPU_TS *)0, &err);
        if(err == OS_ERR_TIMEOUT)
        {
            /* Iteration 6: the time-out made this task ready, but a higher
             * priority task (App, busy with PBKDF2 for a few ms) may have
             * posted events before Vis got the CPU. Take them now, or the
             * periodic refresh would send one stale frame first. */
            msg = OSQPend(&visQ, 0u, OS_OPT_PEND_NON_BLOCKING, &size, (CPU_TS *)0, &err);
        }

        /* The event, and every other one already queued (the application
         * posts in bursts: access granted + occupancy, or the 3 floors of a
         * reset), so the next frame shows all of them at once */
        while(err == OS_ERR_NONE)
        {
            handle_event(MSG_EVENT(msg), MSG_ARG(msg));
            msg = OSQPend(&visQ, 0u, OS_OPT_PEND_NON_BLOCKING, &size, (CPU_TS *)0, &err);
        }

        if((err != OS_ERR_TIMEOUT) && (err != OS_ERR_PEND_WOULD_BLOCK))
        {
            /* Should never happen (queue not created?): do not hog the CPU */
            OSTimeDly(MS_TO_TICKS(100U), OS_OPT_TIME_DLY, &err);
        }
        /* OS_ERR_TIMEOUT / OS_ERR_PEND_WOULD_BLOCK: the loop handles the deadlines */
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static void handle_event(vis_event_t event, uint8_t arg)
{
#if VIS_SELFTEST
    if(selftest && !keeps_selftest(event, arg))
    {
        end_selftest();         /* the user is using the system: show its state */
    }
#endif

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
                set_feedback(base_color);
            }
            break;

        case VIS_EV_ADMIN_EXIT:
            base_color = LED_OFF;
            if(pattern == (const vis_pattern_t *)0)
            {
                set_feedback(base_color);
            }
            break;

        case VIS_EV_BRIGHTNESS:
            if(arg > VIS_BRIGHTNESS_MAX)
            {
                arg = VIS_BRIGHTNESS_MAX;
            }
            if(arg != brightness)
            {
                brightness = arg;   /* the same level (e.g. the one restored at start-up): nothing to redraw */
                if(!resting)
                {
                    matrix_set_brightness(brightness_table[brightness]);
                }
                dirty = true;
            }
            break;

        case VIS_EV_REST:
            /* Iteration 6: the occupancy stays visible, at the lowest level */
            resting = (arg != 0U);
            matrix_set_brightness(brightness_table[resting ? VIS_BRIGHTNESS_MIN : brightness]);
            if(resting)
            {
                pattern = (const vis_pattern_t *)0;
                feedback = LED_OFF;
                led_rgb_set(LED_OFF);
            }
            dirty = true;
            break;

        case VIS_EV_FAULT:
            fault_block_forever();      /* never returns: the monitor will notice */
            break;

        case VIS_EV_OCCUPANCY:
            set_occupancy((uint8_t)((arg >> 4) & 0x03U), (uint8_t)(arg & 0x0FU), (uint8_t)(arg >> 6));
            break;

        case VIS_EV_FLOOR_FULL:
            refuse(arg);
            start_pattern(&pattern_full);
            break;

        case VIS_EV_COLOR_MODE:
            if((arg < (uint8_t)VIS_COLORS_COUNT) && ((vis_colors_t)arg != color_mode))
            {
                color_mode = (vis_colors_t)arg;
                dirty = true;
            }
            break;

        default:
            break;
    }
}

/**
 * @brief Same color on the RGB LED and on the system columns of the matrix.
 */
static void set_feedback(led_color_t color)
{
    led_rgb_set(color);
    feedback = color;
    dirty    = true;
}

static void start_pattern(const vis_pattern_t *p)
{
    OS_ERR err;

    pattern  = p;
    step     = 0U;
    step_end = OSTimeGet(&err) + MS_TO_TICKS(p->steps[0].ms);
    set_feedback(p->steps[0].color);
}

static void advance_pattern(void)
{
    step++;

    if(step >= pattern->count)
    {
        pattern = (const vis_pattern_t *)0;
        set_feedback(base_color);
        return;
    }

    /* Measured from the previous deadline, so the steps do not drift */
    step_end += MS_TO_TICKS(pattern->steps[step].ms);
    set_feedback(pattern->steps[step].color);
}

/**
 * @brief New occupancy of a floor (absolute count from the application)
 *        and its cause:
 *          entry, one more person:   the person falls to its place;
 *          exit, one person less:    the top person rises out of the matrix;
 *          anything else (reset, restored from flash): the bar drains from
 *          the top or fills from the bottom to the new count.
 *        During the self-test the count is only stored: the bars fill when
 *        it ends (start-up with the occupancy restored from flash).
 */
static void set_occupancy(uint8_t floor, uint8_t count, uint8_t how)
{
    OS_ERR        err;
    floor_view_t *v;

    if((floor < 1U) || (floor > VIS_FLOORS))
    {
        return;
    }
    if(count > VIS_FLOOR_CAPACITY)
    {
        count = VIS_FLOOR_CAPACITY;
    }

    v = &floors[floor - 1U];
    if(count == v->count)
    {
        return;
    }

#if VIS_SELFTEST
    if(selftest)
    {
        v->count = count;
        v->anim  = ANIM_NONE;
        return;
    }
#endif

    v->from = v->count;                 /* a running animation of this floor is replaced */

    if((how == VIS_OCC_IN) && (count == (uint8_t)(v->count + 1U)))
    {
        v->anim = ANIM_ARRIVE;
    } else if((how == VIS_OCC_OUT) && ((uint8_t)(count + 1U) == v->count))
    {
        v->anim = ANIM_LEAVE;
    } else if(count < v->count)
    {
        v->anim = ANIM_DRAIN;
    } else
    {
        v->anim = ANIM_FILL;
    }

    v->count = count;
    v->t0    = OSTimeGet(&err);
    dirty    = true;
}

/**
 * @brief Somebody of this floor could not enter (full): the bar blinks red.
 */
static void refuse(uint8_t floor)
{
    OS_ERR err;

    if((floor < 1U) || (floor > VIS_FLOORS))
    {
        return;
    }

    floors[floor - 1U].anim = ANIM_DENIED;
    floors[floor - 1U].t0   = OSTimeGet(&err);
    dirty = true;
}

/**
 * @brief When the next frame is due: the next change of an animated floor,
 *        the next breathing frame of a full floor, or the refresh.
 */
static OS_TICK next_frame(OS_TICK now)
{
    OS_TICK next = last_frame + (resting ? MS_TO_TICKS(VIS_REST_REFRESH_MS) : MS_TO_TICKS(VIS_REFRESH_MS));
    bool    full = false;

#if VIS_HOTPLUG
    if(presence == WS2812_PRESENCE_ABSENT)
    {
        next = last_frame + MS_TO_TICKS(VIS_PROBE_MS);     /* probe more often */
    }
#endif

#if VIS_SELFTEST
    if(selftest)
    {
        return next;                            /* the self-test has its own deadlines */
    }
#endif

    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        const floor_view_t *v = &floors[f];

        if(v->anim != ANIM_NONE)
        {
            OS_TICK d = floor_deadline(v);

            if(ticks_until(d, now) < ticks_until(next, now))
            {
                next = d;
            }
        } else if(v->count == VIS_FLOOR_CAPACITY)
        {
            full = true;
        }
    }

    if(VIS_FULL_PULSE && full)
    {
        OS_TICK d = last_frame + MS_TO_TICKS(VIS_PULSE_FRAME_MS);

        if(ticks_until(d, now) < ticks_until(next, now))
        {
            next = d;
        }
    }

    return next;
}

/**
 * @brief OS time of the first change of the picture of an animated floor
 *        after the last frame (the steps of draw_floor(); the last one is
 *        the end of the animation). Measured from the last frame, not from
 *        now: once that moment arrives the deadline stays in the past until
 *        the frame is drawn.
 */
static OS_TICK floor_deadline(const floor_view_t *v)
{
    int32_t  drawn = (int32_t)(last_frame - v->t0);         /* animation time of the last frame */
    uint32_t e     = (drawn > 0) ? TICKS_TO_MS((OS_TICK)drawn) : 0U;
    uint32_t next;

    switch(v->anim)
    {
        case ANIM_ARRIVE:
        {
            uint32_t fall = fall_ms(v);

            if(e < fall)
            {
                next = ((e / DROP_STEP_MS) + 1U) * DROP_STEP_MS;                 /* one row down */
            } else if(e < (fall + FLASH_MS))
            {
                next = fall + FLASH_MS;                                         /* end of the flash */
            } else
            {
                next = fall + FLASH_MS + ((((e - fall - FLASH_MS) / BLINK_MS) + 1U) * BLINK_MS);
            }
            break;
        }

        case ANIM_LEAVE:
            if(e < FLASH_MS)
            {
                next = FLASH_MS;                                                /* end of the flash */
            } else
            {
                next = FLASH_MS + ((((e - FLASH_MS) / DROP_STEP_MS) + 1U) * DROP_STEP_MS);  /* one row up */
            }
            break;

        case ANIM_DENIED:
            next = ((e / DENIED_BLINK_MS) + 1U) * DENIED_BLINK_MS;
            break;

        case ANIM_DRAIN:
            next = ((e / DRAIN_STEP_MS) + 1U) * DRAIN_STEP_MS;
            break;

        case ANIM_FILL:
            next = ((e / FILL_STEP_MS) + 1U) * FILL_STEP_MS;
            break;

        default:
            next = e + VIS_REFRESH_MS;
            break;
    }

    return v->t0 + MS_TO_TICKS(next);
}

/**
 * @brief Duration of the fall of the new person (0 for the fourth one: it
 *        appears at its place, the top rows).
 */
static uint32_t fall_ms(const floor_view_t *v)
{
    uint32_t k    = (uint32_t)v->count - 1U;                              /* new block */
    uint32_t rows = (MATRIX_ROWS - ROWS_PER_PERSON) - (ROWS_PER_PERSON * k);

    return rows * DROP_STEP_MS;
}

/**
 * @brief Bottom row of the person who leaves (the top block of the bar it
 *        had: rows 1-2 for the first person ... 7-8 for the fourth).
 */
static uint32_t leave_bottom(const floor_view_t *v)
{
    return (uint32_t)ROWS_PER_PERSON * ((uint32_t)v->from - 1U);
}

/**
 * @brief Draws the whole frame from the thread state and sends it.
 */
static void render(void)
{
    OS_ERR  err;
    OS_TICK now = OSTimeGet(&err);

    dirty      = false;
    last_frame = now;

    update_floors(now);

    if(!matrix_ok)
    {
        return;
    }

    matrix_clear();

#if VIS_SELFTEST
    if(selftest)
    {
        draw_selftest();
    } else
#endif
    {
        /* Columns 1-6: occupancy */
        for(uint8_t f = 0; f < VIS_FLOORS; f++)
        {
            draw_floor(f, now);
        }

        /* Columns 7-8: system feedback, the same as the RGB LED */
        matrix_fill_rect(SYS_COL, 0U, SYS_WIDTH, MATRIX_ROWS, led_to_rgb(feedback));
    }

    if(matrix_show())
    {
        frames_sent++;
#if VIS_HOTPLUG
        presence_due = true;
#endif
    } else
    {
        frames_failed++;
    }
}

/**
 * @brief Ends the animations whose time is over.
 */
static void update_floors(OS_TICK now)
{
    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        floor_view_t *v = &floors[f];

        if(v->anim != ANIM_NONE)
        {
            uint32_t length = anim_length_ms(v);

            if(TICKS_TO_MS(now - v->t0) >= length)
            {
                v->anim = ANIM_NONE;
                v->t0  += MS_TO_TICKS(length);      /* at rest since then (breathing phase) */
            }
        }
    }
}

/**
 * @brief Total duration of the animation of a floor.
 */
static uint32_t anim_length_ms(const floor_view_t *v)
{
    switch(v->anim)
    {
        case ANIM_ARRIVE:
        {
            uint32_t ms = fall_ms(v) + FLASH_MS;

            if(v->count == VIS_FLOOR_CAPACITY)
            {
                ms += 2U * FULL_BLINKS * BLINK_MS;
            }
            return ms;
        }

        case ANIM_LEAVE:
            /* Flash, then one row up per step until its bottom row is the
             * top row of the matrix (the next step it is gone) */
            return FLASH_MS + (((MATRIX_ROWS - 1U) - leave_bottom(v)) * DROP_STEP_MS);

        case ANIM_DENIED:
            return 2U * DENIED_BLINKS * DENIED_BLINK_MS;

        case ANIM_DRAIN:
            return (uint32_t)ROWS_PER_PERSON * (uint32_t)(v->from - v->count) * DRAIN_STEP_MS;

        case ANIM_FILL:
            return (uint32_t)ROWS_PER_PERSON * (uint32_t)(v->count - v->from) * FILL_STEP_MS;

        default:
            return 0U;
    }
}

/**
 * @brief One floor at time `now` (its two columns).
 */
static void draw_floor(uint8_t f, OS_TICK now)
{
    const floor_view_t *v = &floors[f];
    uint32_t            e = TICKS_TO_MS(now - v->t0);

    switch(v->anim)
    {
        case ANIM_ARRIVE:
        {
            uint8_t  k    = (uint8_t)(v->count - 1U);                     /* new block */
            uint32_t top  = MATRIX_ROWS - ROWS_PER_PERSON;                /* where it appears */
            uint32_t dest = (uint32_t)ROWS_PER_PERSON * k;                /* where it lands */
            uint32_t fall = fall_ms(v);

            if(e < fall)
            {
                /* The persons already there, in the colors of the old level,
                 * and the new one falling, in the colors of the new level */
                draw_blocks(f, k, k, 255U, MATRIX_ROWS);
                draw_block_at(f, (uint8_t)(top - (e / DROP_STEP_MS)),
                              bar_color(f, v->count, 0U), bar_color(f, v->count, 1U));
            } else if(e < (fall + FLASH_MS))
            {
                /* Landed: the whole bar takes the new level, the new block flashes */
                draw_blocks(f, v->count, v->count, 255U, MATRIX_ROWS);
                draw_block_at(f, (uint8_t)dest, RGB_WHITE, RGB_WHITE);
            } else if(((e - fall - FLASH_MS) / BLINK_MS) % 2U == 0U)
            {
                /* Normal bar (or the "on" half of the blinks of a full floor) */
                draw_blocks(f, v->count, v->count, 255U, MATRIX_ROWS);
            }
            break;
        }

        case ANIM_LEAVE:
        {
            uint32_t bottom = leave_bottom(v);

            /* Those who stay, already in the colors of the new level */
            draw_blocks(f, v->count, v->count, 255U, MATRIX_ROWS);

            if(e < FLASH_MS)
            {
                draw_block_at(f, (uint8_t)bottom, RGB_WHITE, RGB_WHITE);
            } else
            {
                /* The one who leaves, in the colors of the level it had,
                 * one row up per step (draw_block_at() clips at the top) */
                bottom += 1U + ((e - FLASH_MS) / DROP_STEP_MS);
                if(bottom < MATRIX_ROWS)
                {
                    draw_block_at(f, (uint8_t)bottom, bar_color(f, v->from, 0U), bar_color(f, v->from, 1U));
                }
            }
            break;
        }

        case ANIM_FILL:
        {
            uint32_t lit = ((uint32_t)ROWS_PER_PERSON * v->from) + 1U + (e / FILL_STEP_MS);

            draw_blocks(f, v->count, v->count, 255U, (uint8_t)((lit < MATRIX_ROWS) ? lit : MATRIX_ROWS));
            break;
        }

        case ANIM_DENIED:
            if((e / DENIED_BLINK_MS) % 2U == 0U)
            {
                for(uint8_t b = 0; b < v->count; b++)
                {
                    draw_block_at(f, (uint8_t)(ROWS_PER_PERSON * b), RGB_RED, RGB_RED);
                }
            }
            break;

        case ANIM_DRAIN:
        {
            uint32_t lit = (uint32_t)ROWS_PER_PERSON * v->from;
            uint32_t off = e / DRAIN_STEP_MS;

            lit = (off < lit) ? (lit - off) : 0U;
            draw_blocks(f, v->from, v->from, 255U, (uint8_t)lit);
            break;
        }

        default:
        {
            uint8_t factor = 255U;

            if(VIS_FULL_PULSE && (v->count == VIS_FLOOR_CAPACITY))
            {
                factor = pulse_factor((OS_TICK)(now - v->t0));
            }
            draw_blocks(f, v->count, v->count, factor, MATRIX_ROWS);
            break;
        }
    }
}

/**
 * @brief The first `blocks` persons of floor f, colored for `level`
 *        persons, scaled by factor/255, only rows below `rows`.
 */
static void draw_blocks(uint8_t f, uint8_t blocks, uint8_t level, uint8_t factor, uint8_t rows)
{
    if((blocks == 0U) || (level == 0U))
    {
        return;
    }

    rgb_t   left  = rgb_scale(bar_color(f, level, 0U), factor);
    rgb_t   right = rgb_scale(bar_color(f, level, 1U), factor);
    uint8_t col   = (uint8_t)(f * FLOOR_WIDTH);
    uint32_t end  = (uint32_t)blocks * ROWS_PER_PERSON;

    if(end > rows)
    {
        end = rows;
    }

    for(uint8_t r = 0; r < end; r++)
    {
        matrix_set(col, r, left);
        matrix_set((uint8_t)(col + 1U), r, right);
    }
}

/**
 * @brief One person (2 rows x 2 columns) with its bottom row at bottom_row.
 */
static void draw_block_at(uint8_t f, uint8_t bottom_row, rgb_t left, rgb_t right)
{
    uint8_t col = (uint8_t)(f * FLOOR_WIDTH);

    for(uint8_t r = bottom_row; r < (uint8_t)(bottom_row + ROWS_PER_PERSON); r++)
    {
        matrix_set(col, r, left);
        matrix_set((uint8_t)(col + 1U), r, right);
    }
}

/**
 * @brief Color of one column (side 0 left, 1 right) of a bar of floor f
 *        with `level` persons (1..4), according to the color mode.
 */
static rgb_t bar_color(uint8_t f, uint8_t level, uint8_t side)
{
    uint8_t l = (uint8_t)(((level > VIS_FLOOR_CAPACITY) ? VIS_FLOOR_CAPACITY : level) - 1U);

    switch(color_mode)
    {
        case VIS_COLORS_FLOOR: return floor_color[f];
        case VIS_COLORS_LEVEL: return level_color[l];
        default:               return (side == 0U) ? floor_color[f] : level_color[l];
    }
}

/**
 * @brief Breathing of a full floor: triangle wave 255 -> PULSE_MIN -> 255
 *        with period PULSE_PERIOD_MS. `since` is the time at rest, so the
 *        breathing starts at full brightness right after the animation (no
 *        jump) and each floor breathes from its own moment.
 */
static uint8_t pulse_factor(OS_TICK since)
{
    uint32_t period = MS_TO_TICKS(PULSE_PERIOD_MS);
    uint32_t half   = period / 2U;
    uint32_t phase  = (uint32_t)since % period;
    uint32_t tri    = (phase < half) ? (half - phase) : (phase - half);    /* half .. 0 .. half */

    return (uint8_t)(PULSE_MIN + (((255U - PULSE_MIN) * tri) / half));
}

static rgb_t led_to_rgb(led_color_t color)
{
    switch(color)
    {
        case LED_RED:     return RGB_RED;
        case LED_GREEN:   return RGB_GREEN;
        case LED_BLUE:    return RGB_BLUE;
        case LED_YELLOW:  return RGB_YELLOW;
        case LED_MAGENTA: return RGB_MAGENTA;
        case LED_CYAN:    return RGB_CYAN;
        case LED_WHITE:   return RGB_WHITE;
        default:          return RGB_BLACK;
    }
}

/**
 * @brief Ticks left until a deadline (0 if it already passed).
 */
static OS_TICK ticks_until(OS_TICK deadline, OS_TICK now)
{
    int32_t left = (int32_t)(deadline - now);

    return (left > 0) ? (OS_TICK)left : 0u;
}

#if VIS_HOTPLUG
/**
 * @brief Hotplug: the driver tells, at the end of every frame, whether the
 *        probe bits came out of the last LED (feedback wire). Checked
 *        VIS_PRESENCE_MS after each frame (the frame lasts 2.3 ms).
 *        Unplugged: magenta blinks on the RGB LED, probe every VIS_PROBE_MS.
 *        Plugged back: "ok" pattern and a full frame at once.
 */
static void check_presence(void)
{
    ws2812_presence_t p = ws2812_get_presence();

    if(p == presence)
    {
        return;
    }

    if(p == WS2812_PRESENCE_ABSENT)
    {
        start_pattern(&pattern_unplugged);
    } else if((p == WS2812_PRESENCE_PRESENT) && (presence == WS2812_PRESENCE_ABSENT))
    {
        start_pattern(&pattern_ok);
        dirty = true;
    }

    presence = p;
}
#endif

#if VIS_SELFTEST
static void start_selftest(void)
{
    OS_ERR err;

    selftest = true;
    st_step  = 0U;
    st_end   = OSTimeGet(&err) + MS_TO_TICKS(selftest_ms(0U));
    dirty    = true;
}

static void advance_selftest(void)
{
    st_step++;
    dirty = true;

    if(st_step >= ST_STEPS)
    {
        end_selftest();
        return;
    }
    st_end += MS_TO_TICKS(selftest_ms(st_step));
}

/**
 * @brief End of the self-test (finished, or cancelled by the user): the
 *        floors restored from flash meanwhile fill from the bottom.
 */
static void end_selftest(void)
{
    OS_ERR  err;
    OS_TICK now = OSTimeGet(&err);

    selftest = false;
    dirty    = true;

    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        floor_view_t *v = &floors[f];

        if((v->count != 0U) && (v->anim == ANIM_NONE))
        {
            v->from = 0U;
            v->anim = ANIM_FILL;
            v->t0   = now;
        }
    }
}

/**
 * @brief Events that do not cancel the self-test: the settings and the
 *        occupancy restored from flash, which the application sends at
 *        start-up. Anything a user does cancels it.
 */
static bool keeps_selftest(vis_event_t event, uint8_t arg)
{
    return (event == VIS_EV_BRIGHTNESS) || (event == VIS_EV_COLOR_MODE) ||
           ((event == VIS_EV_OCCUPANCY) && ((arg >> 6) == VIS_OCC_SET));
}

static uint16_t selftest_ms(uint8_t st)
{
    if(st < ST_STEP_AXES)
    {
        return ST_SWEEP_MS;
    }
    if(st == ST_STEP_AXES)
    {
        return ST_AXES_MS;
    }
    if(st < ST_STEP_HOLD)
    {
        return ST_FILL_MS;
    }
    return ST_HOLD_MS;
}

/**
 * @brief Self-test, to check the module and its wiring (board.h, LEEME):
 *   1. Sweep in CHAIN order: the first LED (DIN) stays red and a white LED
 *      walks the chain: shows where the chain starts and how it runs.
 *   2. Axes in LOGICAL coordinates: origin (column 1, bottom row) white,
 *      bottom row red, left column blue, top-right corner green.
 *   3. The three floors filling up to 4 persons, drawn exactly like the
 *      occupancy (current color mode), gray in the system columns: every
 *      LED and every color (it also exercises the current limiter).
 */
static void draw_selftest(void)
{
    if(st_step < ST_STEP_AXES)
    {
        matrix_set_led(0U, RGB_RED);
        matrix_set_led(st_step, RGB_WHITE);
    } else if(st_step == ST_STEP_AXES)
    {
        matrix_fill_rect(1U, 0U, MATRIX_COLS - 1U, 1U, RGB_RED);
        matrix_fill_rect(0U, 1U, 1U, MATRIX_ROWS - 1U, RGB_BLUE);
        matrix_set(0U, 0U, RGB_WHITE);
        matrix_set(MATRIX_COLS - 1U, MATRIX_ROWS - 1U, RGB_GREEN);
    } else
    {
        uint8_t persons = (st_step >= ST_STEP_HOLD) ? (uint8_t)VIS_FLOOR_CAPACITY
                                                    : (uint8_t)(st_step - ST_STEP_FILL + 1U);

        for(uint8_t f = 0; f < VIS_FLOORS; f++)
        {
            draw_blocks(f, persons, persons, 255U, MATRIX_ROWS);
        }
        matrix_fill_rect(SYS_COL, 0U, SYS_WIDTH, (uint8_t)(persons * ROWS_PER_PERSON), RGB(140, 140, 140));
    }
}
#endif
