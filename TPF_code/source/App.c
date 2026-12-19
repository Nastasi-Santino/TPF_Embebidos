/***************************************************************************//**
  @file     App.c
  @brief    Access control application (main thread)
  @details  TP1 state machine adapted to uC/OS-III.

            TP1 (superloop): App_Run() was called continuously and polled
            timer_finished(), data_ready(), encoderMoved() and buttonPressed()
            on every pass, and called print() every time.

            TPF (thread): App_Task() blocks in OSPendMulti() on
              - the encoder event queue (rotations and button presses, in order),
              - the card reader semaphore (swipe captured),
            with a timeout equal to the time left in the current state. When
            nothing happens the thread does not use the CPU. The display is
            updated only after something changed. The TP1 timer module is no
            longer needed: each state has a duration (or an inactivity limit)
            and the pend timeout implements it.

            The visualization thread receives events through its queue
            (Vis_Post(), non-blocking).

            Occupancy (TPF 1.2): this thread owns the counters of the three
            floors. A successful access of a user of floor n increments
            occupancy[n] and sends the new absolute count to Vis
            (VIS_EV_OCCUPANCY), which animates the matrix. A floor holds at
            most VIS_FLOOR_CAPACITY persons (the matrix has room for 4): a
            fifth person of that floor is refused with "FULL" and the latch
            stays closed (APP_BLOCK_WHEN_FULL 0, only without entry/exit
            control: it opens, but the counter stays at 4).

            Entry/exit control (iteration 5, APP_ENTRY_EXIT 1): the thread
            knows who is inside (one bit per user). The first valid access of
            a user is an entry ("Good", counter + 1), the next one an exit
            ("bYE", counter - 1), and so on. With APP_ENTRY_EXIT 0 every
            access counts as an entry (TPF 1.2 to the letter).

            Persistence (TPF 3.3.d, iteration 5): the users and the settings
            are in the database (flash_storage, two copies); the occupancy
            (counters and who is inside) is appended to a log on every
            change (occ_log: one phrase per change, no erase). Both survive
            resets and power cuts and are restored at start-up.

            Administrator: reset of the counters ("rSt"), color mode ("CoL")
            and matrix brightness ("brIL"); the last two apply live while
            choosing and are saved when confirmed.

            Iteration 6:
              - PINs: the database keeps a salted PBKDF2 hash, never the PIN
                (pin_hash.h). A database of iteration 5 is migrated once.
              - Scrolling messages ("ACCESO PISO 1", "HASTA LUEGO", "PISO 3
                LLENO"...) instead of the 4-letter codes.
              - Supervision: the thread checks in with the monitor on every
                pass of its loop and never waits more than 250 ms.
              - Rest mode: after a minute without users (or SW3) the display
                goes off and the matrix dims; any input wakes it up.
              - Demo mode (SW2): a script of virtual users runs through the
                same input handlers, on a demo database in RAM (demo.h).
              - Live events to the console (console_event()) and marks for
                the execution trace.
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "App.h"
#include <os.h>
#include <string.h>
#include "card_reader.h"
#include "encoder.h"
#include "display.h"
#include "flash_storage.h"
#include "occ_log.h"
#include "vis.h"
#include "debug_tp.h"
#include "pin_hash.h"
#include "console.h"
#include "monitor.h"
#include "power.h"
#include "trace.h"
#include "blackbox.h"
#include "post.h"
#include "demo.h"
#include "fault_inject.h"
#include "fmt.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define SELECTION_MODES      16U  /**< Digits 0-9 plus 6 actions */
#define ID_LENGTH            USER_ID_LENGTH
#define PASSWORD_MIN_LENGTH   4U
#define PASSWORD_MAX_LENGTH  USER_PASSWORD_MAX
#define MAX_PASSWORD_TRIES    3U  /**< Consecutive wrong PINs before the ID is blocked */

#define ADMIN_USER_INDEX      0U  /**< users[0] is the administrator */

#ifndef APP_BLOCK_WHEN_FULL
#define APP_BLOCK_WHEN_FULL   1   /**< Full floor: 1 refuses the access ("FULL"), 0 opens without counting */
#endif

#ifndef APP_ENTRY_EXIT
#define APP_ENTRY_EXIT        1   /**< 1: the next access of a user inside is an exit; 0: every access counts */
#endif

#if APP_ENTRY_EXIT && !APP_BLOCK_WHEN_FULL
#error "With entry/exit control a full floor must refuse entries (someone inside who is not counted could never leave)"
#endif

/* State durations (TP1 values) and inactivity limits */
#define PROMPT_MS             2000U   /**< "-Id-", "PSSd", "IdnF", "bad" */
#define INACTIVITY_MS        20000U   /**< Data entry without activity */
#define OPENING_MS            5000U   /**< Electric latch open */
#define WRONG_PASSWORD_MS     1000U   /**< "XXX" */
#define ADMIN_INACTIVITY_MS  30000U   /**< New: the admin menu also closes by itself */
#define CPU_REFRESH_MS         500U   /**< Admin "CPu" screen refresh */
#define HEARTBEAT_MS           250U   /**< Iteration 6: longest wait (the monitor expects check-ins) */
#define MESSAGE_TAIL_MS        250U   /**< Blank display after one full pass of a scrolling message
                                           (shorter than a scroll step: the text must not start again) */
#define SHORT_MESSAGE_MS      2000U   /**< Messages of up to 4 characters (no scrolling) */

#ifndef REST_TIMEOUT_MS
#define REST_TIMEOUT_MS      60000U   /**< Iteration 6: rest mode after a minute without users */
#endif

_Static_assert(MESSAGE_TAIL_MS < DISPLAY_SCROLL_STEP_MS, "the message would start scrolling again");

#define MESSAGE_MAX             48U

#define MS_TO_TICKS(ms)  ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))

#if (OS_CFG_PEND_MULTI_EN == 0u) || (OS_CFG_Q_EN == 0u) || (OS_CFG_SEM_EN == 0u)
#error "The application needs OS_CFG_PEND_MULTI_EN, OS_CFG_Q_EN and OS_CFG_SEM_EN in os_cfg.h"
#endif

/*******************************************************************************
 * PRIVATE DATA TYPES AND ENUMERATIONS
 ******************************************************************************/

/**
 * @brief System states (same as TP1).
 */
enum
{
    ASKING_ID,          /**< "-Id-" */
    WAITING_ID,         /**< ID entry */
    SHOWING_ID,         /**< Full ID (two rows) */
    ID_NOT_FOUND,       /**< "IdnF" (or "uSEd" when adding an existing ID) */
    ASKING_PASSWORD,    /**< "PSSd" */
    WAITING_PASSWORD,   /**< PIN entry (hidden) */
    OPENING,            /**< "Good": latch open */
    WRONG_PASSWORD,     /**< "X" per failed attempt */
    BLOCKED,            /**< "bad": ID blocked */
    CHANGING_PASSWORD,  /**< New PIN entry (hidden) */
    BRIGHTNESS,         /**< Brightness adjustment */
    ADMIN_MODE,         /**< Administrator menu */
    FLOOR_FULL,         /**< "FULL": valid user, but the floor has no room (new) */
    CHOOSING_FLOOR,     /**< "PIS1".."PIS3": floor of a new user (new) */
    SHOW_MESSAGE,       /**< Iteration 6: a scrolling message (boot, demo), then msg_next */

    STATE_COUNT
};

/**
 * @brief Administrator menu. The options before ADMIN_SUB_SHOW_CANT form the
 *        circular menu (in this order).
 */
typedef enum
{
    ADMIN_SUB_CANT = 0,     /**< "Cant" */
    ADMIN_SUB_IDS,          /**< "Id's" */
    ADMIN_SUB_ADD,          /**< "add"  */
    ADMIN_SUB_DLT,          /**< "dlt"  */
    ADMIN_SUB_CPU,          /**< "CPu"  (new: CPU usage) */
    ADMIN_SUB_RESET,        /**< "rSt"  (new: reset the occupancy counters) */
    ADMIN_SUB_COLORS,       /**< "CoL"  (new: color mode of the matrix) */
    ADMIN_SUB_BRIGHTNESS,   /**< "brIL" (iteration 5: brightness of the matrix) */
    ADMIN_SUB_EXIT,         /**< "EXIt" */
    ADMIN_SUB_SHOW_CANT,    /**< Number of users */
    ADMIN_SUB_SELECT_ID,    /**< Choose a user to see its ID */
    ADMIN_SUB_DELETE_ID,    /**< Choose a user to delete */
    ADMIN_SUB_SHOW_CPU,     /**< CPU usage, refreshed every 0.5 s (new) */
    ADMIN_SUB_FULL,         /**< "FULL": no room for another user (new) */
    ADMIN_SUB_SET_COLORS,   /**< "CoL1".."CoL3": rotate to change, press to save and go back (new) */
    ADMIN_SUB_SET_BRIGHTNESS /**< "br 1".."br 8": rotate to change, press to save and go back */
} admin_submode_t;

/**
 * @brief Duration of each state.
 */
typedef struct
{
    uint32_t ms;                /**< 0 = no limit */
    bool     restart_on_input;  /**< true: inactivity limit, any encoder event restarts it */
} state_timing_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

/* Event handlers */
static void on_encoder(encoder_event_t ev);
static void on_card(void);
static void on_timeout(void);
static void handle_rotation(bool dir);
static void handle_press(void);
static void handle_admin_press(void);

/* State machine helpers */
static void enter_state(uint8_t new_state);
static void arm_timeout(void);
static void reset_session(void);
static void render(void);

/* TP1 functions */
static void changeSelection(bool dir, bool complete);
static void selectionEntered(void);
static bool checkId(void);
static bool matchPassword(void);
static void changeBrightness(bool dir);
static void adminMenu(bool dir);
static void changeIdMenuAdmin(bool dir);

/* Actions */
static void id_entered(void);
static void password_entered(void);
static void password_changed(void);
static void wrong_password(void);
static void cancel_input(void);
static void grant_access(void);
static void reset_counters(void);
static void add_user(uint8_t floor);
static void delete_user(uint8_t index);
static bool save_users(void);
static void load_default_users(void);
static void load_database(void);
static void restore_occupancy(void);
static bool save_occupancy(void);
static bool is_inside(uint8_t index);
static void change_setting(bool dir);
static void confirm_setting(void);
static void revert_setting(void);
static uint8_t format_cpu_usage(uint8_t text[DISPLAY_COUNT]);

/* Iteration 6 */
static void on_request(uint32_t request);
static void handle_input(encoder_event_t ev);
static void set_message(const char *text);
static void show_message(const char *text, uint8_t next_state);
static bool is_message_state(uint8_t s);
static uint32_t state_duration(void);
static void set_user_pin(user_t *u, const uint8_t *pin, uint8_t len);
static bool check_pin(uint8_t index);
static void enter_rest(void);
static void leave_rest(void);
static bool rest_allowed(void);
static void demo_start(void);
static void demo_stop(void);
static void demo_tick(void);
static void post_occupancy_set(void);
static void boot_message(char *text, uint32_t size);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 * Every variable below is accessed only by the application thread.
 ******************************************************************************/

static const state_timing_t state_timing[STATE_COUNT] = {
    [ASKING_ID]         = { PROMPT_MS,           false },
    [WAITING_ID]        = { INACTIVITY_MS,       true  },
    [SHOWING_ID]        = { INACTIVITY_MS,       true  },
    [ID_NOT_FOUND]      = { PROMPT_MS,           false },
    [ASKING_PASSWORD]   = { PROMPT_MS,           false },
    [WAITING_PASSWORD]  = { INACTIVITY_MS,       true  },
    [OPENING]           = { OPENING_MS,          false },
    [WRONG_PASSWORD]    = { WRONG_PASSWORD_MS,   false },
    [BLOCKED]           = { PROMPT_MS,           false },
    [CHANGING_PASSWORD] = { INACTIVITY_MS,       true  },
    [BRIGHTNESS]        = { INACTIVITY_MS,       true  },
    [ADMIN_MODE]        = { ADMIN_INACTIVITY_MS, true  },
    [FLOOR_FULL]        = { PROMPT_MS,           false },
    [CHOOSING_FLOOR]    = { INACTIVITY_MS,       true  },
    [SHOW_MESSAGE]      = { SHORT_MESSAGE_MS,    false },  /* or the scrolling time */
};

/* User database (db.users[0] = administrator) and settings, as saved in flash */
static database_t db;
static uint8_t active_user;                     /**< Index of the identified user */
static uint8_t fail_count[USERS_IN_SYSTEM_MAX]; /**< Consecutive wrong PINs, per user */
static bool    blocked[USERS_IN_SYSTEM_MAX];    /**< Blocked users (RAM, cleared on reset) */

/* Occupancy (TPF 1.2): persons per floor and who is inside, owned by this thread */
static uint8_t  occupancy[VIS_FLOORS];
static uint16_t inside;                         /**< Bit i: db.users[i] is inside (APP_ENTRY_EXIT) */
static uint8_t  new_floor;                      /**< Floor being chosen for a new user */
static uint8_t  saved_setting;                  /**< Brightness / color mode before the admin changed it */

/* Session flags */
static bool    adding_user;                     /**< Admin "add" sequence in progress */
static bool    show_from_admin;                 /**< SHOWING_ID opened from the admin list */
static bool    admin_session;                   /**< Administrator logged in */
static bool    id_in_use;                       /**< ID_NOT_FOUND shows "uSEd" instead of "IdnF" */
static uint8_t admin_sub_mode;

/* State machine */
static uint8_t state;
static uint8_t prev_state;                      /**< State to return to from BRIGHTNESS */
static OS_TICK deadline;                        /**< OS time at which the state times out */
static bool    deadline_active;

/* Display */
static uint8_t row;
static uint8_t brightness;

/* Iteration 6: scrolling message of the current state */
static char     message[MESSAGE_MAX + 1U];
static uint16_t message_gen = 1U;               /**< Incremented by set_message() */
static uint16_t message_shown;                  /**< Generation on the display (0: a static frame) */
static uint8_t  msg_next = ASKING_ID;           /**< State after SHOW_MESSAGE */

/* Iteration 6: rest mode, demo mode, requests */
static bool     resting;
static OS_TICK  last_input;                     /**< Last user action (rest mode) */
static bool     demo_active;
static OS_TICK  demo_deadline;                  /**< Next input of the demo script */
static bool     demo_card;                      /**< A virtual swipe of the demo is on its way */
static volatile bool hang_requested;            /**< Console fault injection */

/* Real state saved while the demo runs on its own database */
static database_t saved_db;
static uint8_t    saved_occupancy[VIS_FLOORS];
static uint16_t   saved_inside;
static uint8_t    saved_fail_count[USERS_IN_SYSTEM_MAX];
static bool       saved_blocked[USERS_IN_SYSTEM_MAX];

/* Input buffers */
static uint8_t id[ID_LENGTH];
static uint8_t id_counter;
static uint8_t password[PASSWORD_MAX_LENGTH];
static uint8_t password_counter;
static uint8_t selection;

/* Messages */
static const uint8_t wrong[3]        = {CH_X, CH_X, CH_X};
static const uint8_t id_msg[4]       = {CH_DASH, CH_I, CH_d, CH_DASH};
static const uint8_t password_msg[4] = {CH_P, CH_S, CH_S, CH_d};
static const uint8_t cant[4]         = {CH_C, CH_a, CH_n, CH_t};
static const uint8_t ids[4]          = {CH_I, CH_d, CH_APOSTROFE, CH_S};
static const uint8_t add_msg[3]      = {CH_a, CH_d, CH_d};
static const uint8_t dlt[3]          = {CH_d, CH_l, CH_t};
static const uint8_t cpu_msg[3]      = {CH_C, CH_P, CH_u};
static const uint8_t exit_msg[4]     = {CH_E, CH_X, CH_I, CH_t};
static const uint8_t full_msg[4]     = {CH_F, CH_U, CH_L, CH_L};
static const uint8_t reset_msg[3]    = {CH_r, CH_S, CH_t};
static const uint8_t colors_msg[3]   = {CH_C, CH_o, CH_L};
static const uint8_t bright_msg[4]   = {CH_b, CH_r, CH_I, CH_L};

_Static_assert(USERS_IN_SYSTEM_MAX <= 16U, "one bit per user in `inside` (uint16_t)");

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool App_Init(void)
{
    bool ok = true;

    ok = card_reader_INIT() && ok;
    ok = encoder_INIT() && ok;
    ok = display_INIT() && ok;
    ok = flash_storage_INIT() && ok;

    brightness = HUNDRED_PERCENT_BRIGTHNESS;
    display_setBrightness(brightness);

    memset(fail_count, 0, sizeof(fail_count));
    memset(blocked, 0, sizeof(blocked));

    /* Users, settings and occupancy from flash (see load_database()) */
    occlog_init();
    load_database();
    restore_occupancy();

    /* Iteration 6: no old database with the PINs in clear may stay in flash */
    (void)storage_scrub();

    /* Vis starts with them (these events do not cancel its self-test; the
     * bars fill when it ends) */
    (void)Vis_Post(VIS_EV_BRIGHTNESS, db.brightness);
    (void)Vis_Post(VIS_EV_COLOR_MODE, db.color_mode);
    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        if(occupancy[f] != 0U)
        {
            (void)Vis_Post(VIS_EV_OCCUPANCY, VIS_OCC_ARG(f + 1U, occupancy[f], VIS_OCC_SET));
        }
    }

    reset_session();
    state = ASKING_ID;

    /* Iteration 6: after a fault, a watchdog reset or a failed self-test the
     * display says so (the details are in the console) */
    boot_message(message, sizeof(message));

    return ok;
}

bool App_Request(app_request_t request)
{
    OS_ERR err;

    OSQPost(encoder_EventQueue(), (void *)(uintptr_t)request, (OS_MSG_SIZE)0u, OS_OPT_POST_FIFO, &err);
    return err == OS_ERR_NONE;
}

void App_GetStatus(app_status_t *status)
{
    OS_ERR err;

    if(status == (app_status_t *)0)
    {
        return;
    }
    /* App has a higher priority and changes these only between its blocking
     * points; the scheduler lock makes the copy explicit and consistent */
    OSSchedLock(&err);
    status->users = db.users_cant;
    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        status->occupancy[f] = occupancy[f];
    }
    status->brightness = db.brightness;
    status->color_mode = db.color_mode;
    status->kdf_iter   = db.kdf_iter;
    status->resting    = resting;
    status->demo       = demo_active;
    status->admin      = admin_session;
    OSSchedUnlock(&err);
}

bool App_GetUser(uint8_t index, app_user_t *user)
{
    OS_ERR err;
    bool   ok = false;

    if(user == (app_user_t *)0)
    {
        return false;
    }
    OSSchedLock(&err);
    if(index <= db.users_cant)
    {
        const user_t *u = &db.users[index];

        memcpy(user->id, u->id, sizeof(user->id));
        memcpy(user->salt, u->salt, sizeof(user->salt));
        memcpy(user->hash, u->hash, sizeof(user->hash));
        user->floor   = u->floor;
        user->inside  = is_inside(index);
        user->blocked = blocked[index];
        user->fails   = fail_count[index];
        ok = true;
    }
    OSSchedUnlock(&err);
    return ok;
}

bool App_CheckAdminPin(const uint8_t *digits, uint8_t length)
{
    OS_ERR   err;
    user_t   admin;
    uint16_t iter;

    if((digits == (const uint8_t *)0) || (length < PASSWORD_MIN_LENGTH) || (length > PASSWORD_MAX_LENGTH))
    {
        return false;
    }
    OSSchedLock(&err);
    admin = db.users[ADMIN_USER_INDEX];
    iter  = db.kdf_iter;
    OSSchedUnlock(&err);

    return pin_verify(digits, length, admin.id, admin.salt, iter, admin.hash);
}

void App_Task(void *p_arg)
{
    OS_PEND_DATA pend_tbl[2];
    OS_ERR       err;

    (void)p_arg;

    last_input = OSTimeGet(&err);
    if(message[0] != '\0')
    {
        show_message(message, ASKING_ID);       /* boot message (iteration 6) */
    } else
    {
        enter_state(ASKING_ID);
    }

    while(1)
    {
        OS_TICK now;
        OS_TICK wait;

        /* Iteration 6: "alive" for the monitor, on every pass */
        sup_checkin(SUP_APP);

        if(hang_requested)
        {
            fault_spin_forever();               /* console "falla colgar" */
        }

        render();

        now  = OSTimeGet(&err);
        wait = MS_TO_TICKS(HEARTBEAT_MS);       /* never forever: the monitor expects a check-in */

        /* Time left in the current state */
        if(deadline_active)
        {
            int32_t left = (int32_t)(deadline - now);

            if(left <= 0)
            {
                on_timeout();
                continue;
            }
            if((OS_TICK)left < wait)
            {
                wait = (OS_TICK)left;
            }
        }

        /* Next input of the demo script */
        if(demo_active)
        {
            int32_t left = (int32_t)(demo_deadline - now);

            if(left <= 0)
            {
                demo_tick();
                continue;
            }
            if((OS_TICK)left < wait)
            {
                wait = (OS_TICK)left;
            }
        }

        /* Rest mode after a while without users */
        if(!resting && !demo_active && rest_allowed() &&
           ((OS_TICK)(now - last_input) >= MS_TO_TICKS(REST_TIMEOUT_MS)))
        {
            enter_rest();
            continue;
        }

        /* The CPU usage screen is refreshed periodically */
        if((state == ADMIN_MODE) && (admin_sub_mode == ADMIN_SUB_SHOW_CPU))
        {
            if(wait > MS_TO_TICKS(CPU_REFRESH_MS))
            {
                wait = MS_TO_TICKS(CPU_REFRESH_MS);
            }
        }

        /* Block until an encoder event, a card swipe or the timeout */
        pend_tbl[0].PendObjPtr = (OS_PEND_OBJ *)encoder_EventQueue();
        pend_tbl[1].PendObjPtr = (OS_PEND_OBJ *)card_reader_Semaphore();

        (void)OSPendMulti(pend_tbl, 2u, wait, OS_OPT_PEND_BLOCKING, &err);

        if(err != OS_ERR_NONE)
        {
            if(err != OS_ERR_TIMEOUT)
            {
                /* Should never happen (objects not created?): do not hog the CPU */
                OSTimeDly(MS_TO_TICKS(100U), OS_OPT_TIME_DLY, &err);
            }
            continue;                   /* OS_ERR_TIMEOUT: handled at the top of the loop */
        }

        if(pend_tbl[0].RdyObjPtr != (OS_PEND_OBJ *)0)
        {
            uint32_t code = (uint32_t)(uintptr_t)pend_tbl[0].RdyMsgPtr;

            if(code >= (uint32_t)APP_REQ_DEMO)
            {
                on_request(code);
            } else
            {
                on_encoder((encoder_event_t)code);
            }
        }

        if(pend_tbl[1].RdyObjPtr != (OS_PEND_OBJ *)0)
        {
            on_card();
        }
    }
}

/*******************************************************************************
 *******************************************************************************
                        LOCAL FUNCTION DEFINITIONS
 *******************************************************************************
 ******************************************************************************/

/* =============================================================================
 * EVENT HANDLERS
 * ========================================================================== */

/**
 * @brief Encoder rotation or button press of a real person.
 */
static void on_encoder(encoder_event_t ev)
{
    OS_ERR err;

    last_input = OSTimeGet(&err);

    /* Iteration 6: the first touch only wakes the system up */
    if(resting)
    {
        leave_rest();
        return;
    }
    /* A real person during the demo: it gets out of the way */
    if(demo_active)
    {
        demo_stop();
        return;
    }

    handle_input(ev);
}

/**
 * @brief One encoder input (real, or from the demo script).
 */
static void handle_input(encoder_event_t ev)
{
    /* Messages: any action ends them (a scrolling text can be long) */
    if((state == SHOW_MESSAGE) || (state == ID_NOT_FOUND) || (state == BLOCKED) || (state == FLOOR_FULL))
    {
        on_timeout();
        return;
    }

    /* Any user action restarts the inactivity limit of data entry states */
    if(state_timing[state].restart_on_input)
    {
        arm_timeout();
    }

    switch(ev)
    {
        case ENC_EV_RIGHT: handle_rotation(IS_RIGHT); break;
        case ENC_EV_LEFT:  handle_rotation(IS_LEFT);  break;
        case ENC_EV_PRESS: handle_press();            break;
        default:                                      break;
    }
}

/**
 * @brief A swipe was captured. It is used while the system is asking for an
 *        ID (as in TP1, a swipe during "-Id-" or "IdnF" is also accepted);
 *        in any other state it is discarded.
 */
static void on_card(void)
{
    OS_ERR err;
    bool   virtual_swipe = card_reader_WasInjected();

    if(!virtual_swipe)
    {
        last_input = OSTimeGet(&err);
        if(resting)
        {
            leave_rest();                   /* and the card is used at once */
        }
        if(demo_active)
        {
            demo_stop();                    /* a real person: the real database */
        }
    } else
    {
        demo_card = false;
        if(!demo_active)
        {
            card_reader_Discard();          /* leftover of a demo that was stopped */
            return;
        }
    }

    if((state == ASKING_ID) || (state == WAITING_ID) || (state == ID_NOT_FOUND))
    {
        track2_card_t card;

        if(card_reader_Read(&card) && (card.pan_length >= ID_LENGTH))
        {
            trace_mark(MARK_CARD_READ, 0U);
            /* The ID is the first 8 digits of the PAN */
            memcpy(id, card.pan, ID_LENGTH);
            id_counter = ID_LENGTH;
            id_entered();
        } else
        {
            Vis_Post(VIS_EV_CARD_INVALID, 0U);
            console_event(CON_EV_CARD_INVALID, 0U, 0U);
        }
    } else
    {
        card_reader_Discard();
    }
}

/**
 * @brief Requests posted with App_Request() (SW2, SW3, console).
 */
static void on_request(uint32_t request)
{
    OS_ERR err;

    switch(request)
    {
        case APP_REQ_DEMO:
            last_input = OSTimeGet(&err);
            if(demo_active)
            {
                demo_stop();
            } else
            {
                demo_start();
            }
            break;

        case APP_REQ_REST:
            last_input = OSTimeGet(&err);
            if(resting)
            {
                leave_rest();
            } else
            {
                if(demo_active)
                {
                    demo_stop();
                }
                enter_rest();
            }
            break;

        case APP_REQ_HANG:
            hang_requested = true;          /* top of the loop: never returns */
            break;

        default:
            break;
    }
}

/**
 * @brief The current state reached its duration (TP1: timer_finished()).
 */
static void on_timeout(void)
{
    switch(state)
    {
        case ASKING_ID:
            enter_state(WAITING_ID);
            break;

        case SHOW_MESSAGE:
            reset_session();
            enter_state(msg_next);
            break;

        case ID_NOT_FOUND:
            enter_state(WAITING_ID);
            break;

        case ASKING_PASSWORD:
            enter_state(WAITING_PASSWORD);
            break;

        case WRONG_PASSWORD:
            if(fail_count[active_user] < MAX_PASSWORD_TRIES)
            {
                enter_state(WAITING_PASSWORD);          /* retry */
            } else
            {
                blocked[active_user]    = true;         /* lockout */
                fail_count[active_user] = 0U;
                id_counter = 0U;
                set_message("USUARIO BLOQUEADO");
                enter_state(BLOCKED);
                Vis_Post(VIS_EV_USER_BLOCKED, 0U);
                console_event(CON_EV_BLOCKED, active_user, 0U);
            }
            break;

        case OPENING:
        case BLOCKED:
        case WAITING_ID:
        case SHOWING_ID:
        case WAITING_PASSWORD:
        case CHANGING_PASSWORD:
        case BRIGHTNESS:
        case ADMIN_MODE:
        default:
            /* End of access, end of the message or inactivity: back to the start */
            reset_session();
            enter_state(ASKING_ID);
            break;
    }
}

static void handle_rotation(bool dir)
{
    switch(state)
    {
        case WAITING_ID:
            changeSelection(dir, id_counter == ID_LENGTH);
            break;

        case SHOWING_ID:
            if(show_from_admin)
            {
                /* Administrator: the two halves of the ID and the floor */
                row = (dir == IS_RIGHT) ? (uint8_t)((row + 1U) % 3U) : (uint8_t)((row + 2U) % 3U);
            } else
            {
                row = (uint8_t)((row + 1U) & 0x01U);    /* toggle between the two halves */
            }
            break;

        case WAITING_PASSWORD:
        case CHANGING_PASSWORD:
            changeSelection(dir, password_counter == PASSWORD_MAX_LENGTH);
            break;

        case BRIGHTNESS:
            changeBrightness(dir);
            break;

        case CHOOSING_FLOOR:
            if(dir == IS_RIGHT)
            {
                new_floor = (new_floor >= VIS_FLOORS) ? 1U : (uint8_t)(new_floor + 1U);
            } else
            {
                new_floor = (new_floor <= 1U) ? (uint8_t)VIS_FLOORS : (uint8_t)(new_floor - 1U);
            }
            break;

        case ADMIN_MODE:
            if(admin_sub_mode < ADMIN_SUB_SHOW_CANT)
            {
                adminMenu(dir);
            } else if((admin_sub_mode == ADMIN_SUB_SELECT_ID) || (admin_sub_mode == ADMIN_SUB_DELETE_ID))
            {
                changeIdMenuAdmin(dir);
            } else if((admin_sub_mode == ADMIN_SUB_SET_COLORS) || (admin_sub_mode == ADMIN_SUB_SET_BRIGHTNESS))
            {
                change_setting(dir);
            }
            break;

        default:
            break;                      /* messages: rotation ignored (as in TP1) */
    }
}

static void handle_press(void)
{
    switch(state)
    {
        case WAITING_ID:
        case WAITING_PASSWORD:
        case CHANGING_PASSWORD:
            selectionEntered();
            break;

        case SHOWING_ID:
            row = 0U;
            if(show_from_admin)
            {
                show_from_admin = false;
                enter_state(ADMIN_MODE);                /* back to the ID list */
            } else
            {
                selection = 0U;
                enter_state(ASKING_PASSWORD);
            }
            break;

        case BRIGHTNESS:
            enter_state(prev_state);
            break;

        case CHOOSING_FLOOR:
            add_user(new_floor);
            break;

        case ADMIN_MODE:
            handle_admin_press();
            break;

        default:
            break;                      /* messages: press ignored (as in TP1) */
    }
}

static void handle_admin_press(void)
{
    switch(admin_sub_mode)
    {
        case ADMIN_SUB_CANT:
            admin_sub_mode = ADMIN_SUB_SHOW_CANT;
            break;

        case ADMIN_SUB_IDS:
            admin_sub_mode = ADMIN_SUB_SELECT_ID;
            selection = (db.users_cant != 0U) ? 1U : CH_E;
            break;

        case ADMIN_SUB_ADD:
            if((uint8_t)(db.users_cant + 1U) >= USERS_IN_SYSTEM_MAX)
            {
                admin_sub_mode = ADMIN_SUB_FULL;        /* no room (TP1 wrote past the array) */
                Vis_Post(VIS_EV_ERROR, 0U);
            } else
            {
                adding_user = true;
                id_counter = 0U;
                password_counter = 0U;
                selection = 0U;
                enter_state(ASKING_ID);                 /* reuses the normal ID/PIN sequence */
            }
            break;

        case ADMIN_SUB_DLT:
            admin_sub_mode = ADMIN_SUB_DELETE_ID;
            selection = (db.users_cant != 0U) ? 1U : CH_E;
            break;

        case ADMIN_SUB_CPU:
            admin_sub_mode = ADMIN_SUB_SHOW_CPU;
            break;

        case ADMIN_SUB_RESET:
            reset_counters();                           /* stays on "rSt" */
            break;

        case ADMIN_SUB_COLORS:
            saved_setting  = db.color_mode;
            admin_sub_mode = ADMIN_SUB_SET_COLORS;
            break;

        case ADMIN_SUB_BRIGHTNESS:
            saved_setting  = db.brightness;
            admin_sub_mode = ADMIN_SUB_SET_BRIGHTNESS;
            break;

        case ADMIN_SUB_SET_COLORS:
        case ADMIN_SUB_SET_BRIGHTNESS:
            confirm_setting();
            break;

        case ADMIN_SUB_EXIT:
            reset_session();
            enter_state(ASKING_ID);
            break;

        case ADMIN_SUB_SHOW_CANT:
            admin_sub_mode = ADMIN_SUB_CANT;
            break;

        case ADMIN_SUB_SELECT_ID:
            if(selection == CH_E)
            {
                admin_sub_mode = ADMIN_SUB_IDS;
            } else
            {
                memcpy(id, db.users[selection].id, ID_LENGTH);
                id_counter = ID_LENGTH;
                show_from_admin = true;
                row = 0U;
                enter_state(SHOWING_ID);
            }
            break;

        case ADMIN_SUB_DELETE_ID:
            if(selection == CH_E)
            {
                admin_sub_mode = ADMIN_SUB_DLT;
            } else
            {
                delete_user(selection);
                admin_sub_mode = ADMIN_SUB_DLT;
            }
            break;

        case ADMIN_SUB_SHOW_CPU:
            admin_sub_mode = ADMIN_SUB_CPU;
            break;

        case ADMIN_SUB_FULL:
            admin_sub_mode = ADMIN_SUB_ADD;
            break;

        default:
            break;
    }
}

/* =============================================================================
 * STATE MACHINE HELPERS
 * ========================================================================== */

/**
 * @brief Changes state and starts its duration (TP1: first_in_state + start_timer_ms()).
 */
static void enter_state(uint8_t new_state)
{
    state = new_state;
    arm_timeout();
}

/**
 * @brief Starts (or restarts) the duration of the current state.
 */
static void arm_timeout(void)
{
    OS_ERR   err;
    uint32_t ms = state_duration();

    if(ms != 0U)
    {
        deadline = OSTimeGet(&err) + MS_TO_TICKS(ms);
        deadline_active = true;
    } else
    {
        deadline_active = false;
    }
}

/**
 * @brief Duration of the current state: its fixed time, or longer for a
 *        scrolling message that needs more time to be read once.
 */
static uint32_t state_duration(void)
{
    uint32_t ms = state_timing[state].ms;

    if(is_message_state(state) && (state != OPENING))
    {
        uint32_t scroll = display_scroll_ms(message);

        if(scroll != 0U)
        {
            scroll += MESSAGE_TAIL_MS;
            if((state == SHOW_MESSAGE) || (scroll > ms))
            {
                ms = scroll;
            }
        }
    }
    return ms;
}

/**
 * @brief Clears everything a session leaves behind. In TP1 some of these
 *        flags survived a timeout (adding_user, prev_state == ADMIN_MODE),
 *        which let the next person register a user or reach the admin menu.
 */
static void reset_session(void)
{
    revert_setting();                   /* a setting being chosen and not confirmed */

    id_counter       = 0U;
    password_counter = 0U;
    memset(password, 0, sizeof(password));
    selection        = 0U;
    row              = 0U;
    adding_user      = false;
    show_from_admin  = false;
    id_in_use        = false;
    admin_sub_mode   = ADMIN_SUB_CANT;

    if(admin_session)
    {
        admin_session = false;
        Vis_Post(VIS_EV_ADMIN_EXIT, 0U);
        console_event(CON_EV_ADMIN_OUT, 0U, 0U);
    }
}

/**
 * @brief Shows the current state (TP1: first half of App_Run() + print()).
 */
static void render(void)
{
    const uint8_t *data = (const uint8_t *)0;
    uint8_t length = 0U;
    uint8_t mode   = COMPLETE;
    uint8_t status = ALL_LEDS_OFF;
    bool    hidden = false;
    static uint8_t cpu_text[DISPLAY_COUNT];
    static uint8_t floor_text[DISPLAY_COUNT];
    static uint8_t setting_text[DISPLAY_COUNT];
    static uint8_t number_text[DISPLAY_COUNT];

    switch(state)
    {
        case ASKING_ID:
            data = id_msg;
            length = 4U;
            break;

        case WAITING_ID:
        case SHOWING_ID:
            data = id;
            length = id_counter;
            status = ONLY_FIRST_LED;
            mode = (state == SHOWING_ID) ? COMPLETE : EDITING;
            if((state == SHOWING_ID) && (row == 2U))
            {
                /* Administrator list, third screen: floor of the user
                 * ("PIS1"; the decimal point means that the user is inside) */
                uint8_t f = db.users[selection].floor;

                floor_text[0] = CH_P;
                floor_text[1] = CH_I;
                floor_text[2] = CH_S;
                floor_text[3] = (f == USER_FLOOR_NONE) ? (uint8_t)CH_DASH : f;
                if(is_inside(selection))
                {
                    floor_text[3] |= CH_DP;
                }
                data = floor_text;
                length = 4U;
                display_print(data, length, selection, mode, hidden, 0U, status);
                message_shown = 0U;
                return;
            }
            break;

        case ID_NOT_FOUND:
        case OPENING:
        case BLOCKED:
        case FLOOR_FULL:
        case SHOW_MESSAGE:
            /* Iteration 6: scrolling message, published once (the display
             * ISR moves it); the latch LEDs while it is open */
            if(message_shown != message_gen)
            {
                display_scroll(message, (state == OPENING) ? (uint8_t)ALL_LEDS_ON : (uint8_t)ALL_LEDS_OFF);
                message_shown = message_gen;
            }
            return;

        case ASKING_PASSWORD:
            data = password_msg;
            length = 4U;
            status = FIRST_AND_SECOND_LED;
            break;

        case WAITING_PASSWORD:
        case CHANGING_PASSWORD:
            data = password;
            length = password_counter;
            status = FIRST_AND_SECOND_LED;
            mode = EDITING;
            hidden = true;                  /* TP1 showed the new PIN while changing it */
            break;


        case WRONG_PASSWORD:
            data = wrong;
            length = (fail_count[active_user] < 3U) ? fail_count[active_user] : 3U;
            break;


        case CHOOSING_FLOOR:
            floor_text[0] = CH_P;
            floor_text[1] = CH_I;
            floor_text[2] = CH_S;
            floor_text[3] = new_floor;
            data = floor_text;
            length = 4U;
            status = FIRST_AND_SECOND_LED;
            break;

        case BRIGHTNESS:
            data   = (prev_state == WAITING_ID) ? id : password;
            length = (prev_state == WAITING_ID) ? id_counter : password_counter;
            hidden = (prev_state != WAITING_ID);
            status = FIRST_AND_THIRD_LED;
            mode   = EDITING;
            break;

        case ADMIN_MODE:
            status = SECOND_AND_THIRD_LED;
            switch(admin_sub_mode)
            {
                case ADMIN_SUB_CANT:      data = cant;     length = 4U; break;
                case ADMIN_SUB_IDS:       data = ids;      length = 4U; break;
                case ADMIN_SUB_ADD:       data = add_msg;  length = 3U; break;
                case ADMIN_SUB_DLT:       data = dlt;      length = 3U; break;
                case ADMIN_SUB_CPU:       data = cpu_msg;  length = 3U; break;
                case ADMIN_SUB_RESET:     data = reset_msg;  length = 3U; break;
                case ADMIN_SUB_COLORS:    data = colors_msg; length = 3U; break;
                case ADMIN_SUB_BRIGHTNESS: data = bright_msg; length = 4U; break;
                case ADMIN_SUB_EXIT:      data = exit_msg; length = 4U; break;
                case ADMIN_SUB_FULL:      data = full_msg; length = 4U; break;

                case ADMIN_SUB_SHOW_CANT:               /* 1 or 2 digits */
                    if(db.users_cant < 10U)
                    {
                        number_text[0] = db.users_cant;
                        length = 1U;
                    } else
                    {
                        number_text[0] = (uint8_t)(db.users_cant / 10U);
                        number_text[1] = (uint8_t)(db.users_cant % 10U);
                        length = 2U;
                    }
                    data = number_text;
                    break;

                case ADMIN_SUB_SHOW_CPU:
                    length = format_cpu_usage(cpu_text);
                    data = cpu_text;
                    break;

                case ADMIN_SUB_SET_COLORS:
                    setting_text[0] = CH_C;
                    setting_text[1] = CH_o;
                    setting_text[2] = CH_L;
                    setting_text[3] = (uint8_t)(db.color_mode + 1U);    /* 1 floor, 2 level, 3 mixed */
                    data = setting_text;
                    length = 4U;
                    break;

                case ADMIN_SUB_SET_BRIGHTNESS:
                    setting_text[0] = CH_b;
                    setting_text[1] = CH_r;
                    setting_text[2] = CH_BLANK;
                    setting_text[3] = db.brightness;                    /* 1..8 */
                    data = setting_text;
                    length = 4U;
                    break;

                case ADMIN_SUB_SELECT_ID:
                case ADMIN_SUB_DELETE_ID:
                    /* The user number (1..15, with the decimal point) or 'E' */
                    if(selection == CH_E)
                    {
                        number_text[0] = (uint8_t)(CH_E | CH_DP);
                        length = 1U;
                    } else if(selection < 10U)
                    {
                        number_text[0] = (uint8_t)(selection | CH_DP);
                        length = 1U;
                    } else
                    {
                        number_text[0] = (uint8_t)(selection / 10U);
                        number_text[1] = (uint8_t)((selection % 10U) | CH_DP);
                        length = 2U;
                    }
                    data = number_text;
                    break;

                default:
                    break;
            }
            break;

        default:
            break;
    }

    display_print(data, length, selection, mode, hidden, row, status);
    message_shown = 0U;                     /* a static frame replaced any message */
}

/* =============================================================================
 * TP1 FUNCTIONS
 * ========================================================================== */

/**
 * @brief Moves the selection (digits 0-9, then the actions 10-15).
 * @param dir IS_RIGHT or IS_LEFT.
 * @param complete true if the buffer is full: only the actions are offered.
 */
static void changeSelection(bool dir, bool complete)
{
    uint8_t max = SELECTION_MODES - 2U;     /* up to KEY_CANCEL */
    uint8_t min = 0U;
    bool password_state = (state == WAITING_PASSWORD) || (state == CHANGING_PASSWORD);

    if(complete)
    {
        max = SELECTION_MODES - 1U;
        min = 10U;
    }

    /* KEY_ENTER is offered once the PIN has its minimum length.
     * (TP1 checked password_counter also while entering the ID.) */
    if(password_state && (password_counter >= PASSWORD_MIN_LENGTH))
    {
        max = SELECTION_MODES - 1U;
    }

    if((selection < min) || (selection > max))
    {
        selection = (dir == IS_RIGHT) ? min : max;
        return;
    }

    if(dir == IS_RIGHT)
    {
        selection = (selection == max) ? min : (uint8_t)(selection + 1U);
    } else
    {
        selection = (selection == min) ? max : (uint8_t)(selection - 1U);
    }
}

/**
 * @brief Button pressed while entering the ID or a PIN.
 * @details 0-9: digit, 10: backspace, 11: clear, 12: brightness,
 *          13: change PIN, 14: cancel, 15: enter.
 */
static void selectionEntered(void)
{
    uint8_t *counter;
    uint8_t *data;
    uint8_t  max;

    if(state == WAITING_ID)
    {
        counter = &id_counter;
        data = id;
        max = ID_LENGTH;
    } else if((state == WAITING_PASSWORD) || (state == CHANGING_PASSWORD))
    {
        counter = &password_counter;
        data = password;
        max = PASSWORD_MAX_LENGTH;
    } else
    {
        return;
    }

    if(selection <= 9U)
    {
        if(*counter < max)
        {
            data[(*counter)++] = selection;
        }
    } else if(selection == KEY_BACKSPACE)
    {
        if(*counter != 0U)
        {
            (*counter)--;
        }
    } else if(selection == KEY_CLEAR)
    {
        *counter = 0U;
    } else if(selection == KEY_BRIGHTNESS)
    {
        prev_state = state;
        enter_state(BRIGHTNESS);
    } else if(selection == KEY_CHANGE_PASS)
    {
        /* Change PIN: requires the current PIN (not during an admin "add") */
        if((state == WAITING_PASSWORD) && !adding_user)
        {
            if(matchPassword())
            {
                fail_count[active_user] = 0U;
                password_counter = 0U;
                enter_state(CHANGING_PASSWORD);
            } else
            {
                wrong_password();
            }
        }
    } else if(selection == KEY_CANCEL)
    {
        cancel_input();
    } else if(selection == KEY_ENTER)
    {
        if(state == WAITING_ID)
        {
            id_entered();
        } else if(state == WAITING_PASSWORD)
        {
            password_entered();
        } else
        {
            password_changed();
        }
    }

    /* Default focus: next digit, or ENTER when the buffer is full */
    if(state != BRIGHTNESS)
    {
        selection = (*counter < max) ? 0U : KEY_ENTER;
    }
}

/**
 * @brief Looks the entered ID up. Sets active_user if found.
 */
static bool checkId(void)
{
    for(uint8_t i = 0; i <= db.users_cant; i++)
    {
        if(memcmp(id, db.users[i].id, ID_LENGTH) == 0)    /* TP1 read id[8] (out of bounds) */
        {
            active_user = i;
            return true;
        }
    }

    return false;
}

static bool matchPassword(void)
{
    return check_pin(active_user);
}

static void changeBrightness(bool dir)
{
    if((dir == IS_RIGHT) && (brightness < HUNDRED_PERCENT_BRIGTHNESS))
    {
        brightness++;
    } else if((dir != IS_RIGHT) && (brightness > TEN_PERCENT_BRIGTHNESS))
    {
        brightness--;
    }

    display_setBrightness(brightness);
}

static void adminMenu(bool dir)
{
    if(dir == IS_RIGHT)
    {
        admin_sub_mode = (admin_sub_mode == ADMIN_SUB_EXIT) ? ADMIN_SUB_CANT : (uint8_t)(admin_sub_mode + 1U);
    } else
    {
        admin_sub_mode = (admin_sub_mode == ADMIN_SUB_CANT) ? ADMIN_SUB_EXIT : (uint8_t)(admin_sub_mode - 1U);
    }
}

/**
 * @brief Cycles through the user numbers (1..users_cant) and 'E' (exit).
 */
static void changeIdMenuAdmin(bool dir)
{
    uint8_t min;
    uint8_t max;

    if(db.users_cant == 0U)
    {
        selection = CH_E;
        return;
    }

    min = 1U;
    max = db.users_cant;

    if(dir == IS_RIGHT)
    {
        if(selection == max)
        {
            selection = CH_E;
        } else if(selection == CH_E)
        {
            selection = min;
        } else
        {
            selection++;
        }
    } else
    {
        if(selection == min)
        {
            selection = CH_E;
        } else if(selection == CH_E)
        {
            selection = max;
        } else
        {
            selection--;
        }
    }
}

/* =============================================================================
 * ACTIONS
 * ========================================================================== */

/**
 * @brief Complete ID entered with the encoder or read from a card.
 */
static void id_entered(void)
{
    bool exists = checkId();

    if(adding_user)
    {
        if(exists)
        {
            /* TP1 accepted it and created a duplicate */
            id_in_use = true;
            id_counter = 0U;
            set_message("ID YA REGISTRADO");
            enter_state(ID_NOT_FOUND);
            Vis_Post(VIS_EV_ERROR, 0U);
        } else
        {
            enter_state(SHOWING_ID);
        }
        return;
    }

    id_in_use = false;

    if(!exists)
    {
        id_counter = 0U;
        set_message("ID NO REGISTRADO");
        enter_state(ID_NOT_FOUND);
        Vis_Post(VIS_EV_ID_UNKNOWN, 0U);
        console_event(CON_EV_UNKNOWN_ID, 0U, 0U);
        trace_mark(MARK_DENIED, 0U);
    } else if(blocked[active_user])
    {
        set_message("USUARIO BLOQUEADO");
        enter_state(BLOCKED);
        Vis_Post(VIS_EV_USER_BLOCKED, 0U);
        console_event(CON_EV_BLOCKED, active_user, 0U);
    } else
    {
        enter_state(SHOWING_ID);
    }
}

/**
 * @brief ENTER in WAITING_PASSWORD.
 */
static void password_entered(void)
{
    if(adding_user)
    {
        new_floor = 1U;                     /* then the floor (TPF 1.4) */
        enter_state(CHOOSING_FLOOR);
        return;
    }

    if(!matchPassword())
    {
        wrong_password();
        return;
    }

    fail_count[active_user] = 0U;           /* TP1 never reset the attempts counter */
    password_counter = 0U;                  /* the PIN is not needed any more */

    if(active_user == ADMIN_USER_INDEX)
    {
        admin_session  = true;
        admin_sub_mode = ADMIN_SUB_CANT;
        selection = 0U;
        enter_state(ADMIN_MODE);
        Vis_Post(VIS_EV_ADMIN_ENTER, 0U);
        console_event(CON_EV_ADMIN_IN, 0U, 0U);
    } else
    {
        grant_access();
    }
}

/**
 * @brief ENTER in CHANGING_PASSWORD: stores the new PIN and opens.
 */
static void password_changed(void)
{
    if(password_counter < PASSWORD_MIN_LENGTH)
    {
        return;                             /* ENTER is only offered with 4 digits or more */
    }
    set_user_pin(&db.users[active_user], password, password_counter);   /* new salt + hash */
    memset(password, 0, sizeof(password));

    bool saved = save_users();              /* TP1 only changed it in RAM */
    console_event(saved ? CON_EV_PIN_CHANGED : CON_EV_STORAGE_ERROR, active_user, 0U);

    id_counter = 0U;
    password_counter = 0U;
    selection = 0U;
    grant_access();                         /* as in TP1, the new PIN opens the door */
    if(!saved)
    {
        Vis_Post(VIS_EV_ERROR, 0U);
    }
}

/**
 * @brief Valid user (not the administrator). Users of a floor:
 *          - inside (APP_ENTRY_EXIT): exit, "bYE", counter - 1;
 *          - floor full: refused, "FULL", the latch stays closed;
 *          - otherwise: entry, "Good", counter + 1.
 *        Both entry and exit open the latch. The new occupancy goes to Vis
 *        and to the flash log.
 */
static void grant_access(void)
{
    uint8_t floor   = db.users[active_user].floor;
    bool    counted = (floor >= 1U) && (floor <= VIS_FLOORS);
    bool    full;

    if(counted && is_inside(active_user))
    {
        inside &= (uint16_t)~(1U << active_user);
        occupancy[floor - 1U]--;

        set_message("HASTA LUEGO");
        enter_state(OPENING);               /* was "bYE" */
        Vis_Post(VIS_EV_ACCESS_GRANTED, floor);
        Vis_Post(VIS_EV_OCCUPANCY, VIS_OCC_ARG(floor, occupancy[floor - 1U], VIS_OCC_OUT));
        console_event(CON_EV_ACCESS_OUT, active_user, (uint8_t)((floor << 4) | occupancy[floor - 1U]));
        trace_mark(MARK_ACCESS, floor);
        if(!save_occupancy())
        {
            Vis_Post(VIS_EV_ERROR, 0U);
            console_event(CON_EV_STORAGE_ERROR, 0U, 0U);
        }
        return;
    }

    full = counted && (occupancy[floor - 1U] >= VIS_FLOOR_CAPACITY);

    if(full && APP_BLOCK_WHEN_FULL)
    {
        char text[24];

        (void)fmt_snprintf(text, sizeof(text), "PISO %u LLENO", (unsigned)floor);
        set_message(text);
        enter_state(FLOOR_FULL);            /* was "FULL"; the latch stays closed */
        Vis_Post(VIS_EV_FLOOR_FULL, floor);
        console_event(CON_EV_FLOOR_FULL, active_user, floor);
        trace_mark(MARK_DENIED, floor);
        return;
    }

    if(counted)
    {
        char text[24];

        (void)fmt_snprintf(text, sizeof(text), "ACCESO PISO %u", (unsigned)floor);
        set_message(text);
    } else
    {
        set_message("ACCESO");
    }
    enter_state(OPENING);                   /* was "Good" */
    Vis_Post(VIS_EV_ACCESS_GRANTED, floor);
    trace_mark(MARK_ACCESS, floor);
    if(!counted || full)
    {
        console_event(CON_EV_ACCESS, active_user, 0U);
    }

    if(counted && !full)
    {
        occupancy[floor - 1U]++;
        if(APP_ENTRY_EXIT)
        {
            inside |= (uint16_t)(1U << active_user);
        }
        Vis_Post(VIS_EV_OCCUPANCY, VIS_OCC_ARG(floor, occupancy[floor - 1U], VIS_OCC_IN));
        console_event(CON_EV_ACCESS_IN, active_user, (uint8_t)((floor << 4) | occupancy[floor - 1U]));
        if(!save_occupancy())
        {
            Vis_Post(VIS_EV_ERROR, 0U);
            console_event(CON_EV_STORAGE_ERROR, 0U, 0U);
        }
    }
}

/**
 * @brief Administrator "rSt": every floor empty, nobody inside (the matrix
 *        drains). Saved like any other change.
 */
static void reset_counters(void)
{
    inside = 0U;
    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        if(occupancy[f] != 0U)
        {
            occupancy[f] = 0U;
            Vis_Post(VIS_EV_OCCUPANCY, VIS_OCC_ARG(f + 1U, 0U, VIS_OCC_SET));
        }
    }
    bool ok = save_occupancy();
    Vis_Post(ok ? VIS_EV_CONFIG_OK : VIS_EV_ERROR, 0U);
    console_event(ok ? CON_EV_COUNTERS_RESET : CON_EV_STORAGE_ERROR, 0U, 0U);
}

static void wrong_password(void)
{
    if(fail_count[active_user] < 0xFFU)
    {
        fail_count[active_user]++;
    }
    password_counter = 0U;
    enter_state(WRONG_PASSWORD);
    Vis_Post(VIS_EV_WRONG_PIN, fail_count[active_user]);
    console_event(CON_EV_WRONG_PIN, active_user, fail_count[active_user]);
    trace_mark(MARK_DENIED, 0U);
}

/**
 * @brief KEY_CANCEL: TP1 went back to WAITING_ID. During an admin "add" it
 *        now aborts the sequence and returns to the admin menu.
 */
static void cancel_input(void)
{
    id_counter = 0U;
    password_counter = 0U;

    if(adding_user)
    {
        adding_user = false;
        admin_sub_mode = ADMIN_SUB_ADD;
        enter_state(ADMIN_MODE);
    } else
    {
        enter_state(WAITING_ID);
    }
}

/**
 * @brief Commits the user being added (slot checked in ADMIN_SUB_ADD).
 */
static void add_user(uint8_t floor)
{
    uint8_t slot = (uint8_t)(db.users_cant + 1U);

    memset(&db.users[slot], 0xFF, sizeof(user_t));
    memcpy(db.users[slot].id, id, ID_LENGTH);
    db.users[slot].floor = floor;
    set_user_pin(&db.users[slot], password, password_counter);    /* salt + PBKDF2 */
    memset(password, 0, sizeof(password));
    fail_count[slot] = 0U;
    blocked[slot] = false;
    inside &= (uint16_t)~(1U << slot);      /* already 0: delete_user() shifts the bits */
    db.users_cant++;

    bool saved = save_users();

    adding_user = false;
    id_counter = 0U;
    password_counter = 0U;
    admin_sub_mode = ADMIN_SUB_CANT;
    set_message(saved ? "USUARIO AGREGADO" : "ERROR AL GUARDAR");
    enter_state(OPENING);                   /* "Good" in TP1 */
    Vis_Post(saved ? VIS_EV_CONFIG_OK : VIS_EV_ERROR, 0U);
    console_event(saved ? CON_EV_USER_ADDED : CON_EV_STORAGE_ERROR, slot, floor);
}

/**
 * @brief Deletes users[index] (1..users_cant) and shifts the rest.
 * @details If the user is inside, it leaves its floor (the matrix shows it
 *          leaving). The bits of `inside` shift with the users, so the slot
 *          layout changes: db.layout + 1. Order of the two writes:
 *            1. the occupancy, with the NEW layout, to the log;
 *            2. the database, with the new layout.
 *          A power cut between them leaves the old database, whose layout
 *          does not match that last record: at start-up the newest record
 *          of the old layout is restored, and the user is still there (the
 *          deletion did not happen). Never a bit of one user applied to
 *          another.
 */
static void delete_user(uint8_t index)
{
    uint8_t floor;
    bool    rec_ok;
    bool    db_ok;

    if((index == ADMIN_USER_INDEX) || (index > db.users_cant))
    {
        return;
    }

    floor = db.users[index].floor;
    if((floor >= 1U) && (floor <= VIS_FLOORS) && is_inside(index))
    {
        occupancy[floor - 1U]--;
        Vis_Post(VIS_EV_OCCUPANCY, VIS_OCC_ARG(floor, occupancy[floor - 1U], VIS_OCC_OUT));
    }

    for(uint8_t i = index; i < db.users_cant; i++)
    {
        db.users[i]   = db.users[i + 1U];
        fail_count[i] = fail_count[i + 1U];
        blocked[i]    = blocked[i + 1U];      /* TP1 kept indexes of the old positions */
    }

    memset(&db.users[db.users_cant], 0xFF, sizeof(user_t));
    fail_count[db.users_cant] = 0U;
    blocked[db.users_cant] = false;
    db.users_cant--;

    /* Bits above `index` move down one place, the bit of `index` goes away */
    inside = (uint16_t)((inside & ((1U << index) - 1U)) | ((inside >> (index + 1U)) << index));
    db.layout++;

    rec_ok = save_occupancy();
    db_ok  = save_users();

    Vis_Post((rec_ok && db_ok) ? VIS_EV_CONFIG_OK : VIS_EV_ERROR, 0U);
    console_event((rec_ok && db_ok) ? CON_EV_USER_DELETED : CON_EV_STORAGE_ERROR, index, 0U);
}

/**
 * @brief Saves the database (users, layout and settings) over its older copy.
 */
static bool save_users(void)
{
    if(demo_active)
    {
        return true;                        /* the demo database lives only in RAM */
    }
    return storage_save(&db);
}

/**
 * @brief Appends the occupancy to the flash log (one phrase).
 */
static bool save_occupancy(void)
{
    occ_state_t st;

    if(demo_active)
    {
        return true;                        /* the demo never touches the flash */
    }

    st.inside = inside;
    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        st.count[f] = occupancy[f];
    }

    return occlog_append(db.layout, &st);
}

static bool is_inside(uint8_t index)
{
    return APP_ENTRY_EXIT && (index < USERS_IN_SYSTEM_MAX) && ((inside & (1U << index)) != 0U);
}

/**
 * @brief Database at start-up:
 *          - a valid copy (A or B): used as it is;
 *          - the database of iteration 4 (v3): its users are kept;
 *          - nothing usable (new board, TP1 format, both copies corrupted):
 *            the TPF defaults (administrator + 9 cards).
 *        In the last two cases the settings take their defaults and the
 *        layout is chosen so that no record of the log matches it (an old
 *        occupancy must not be applied to other users), and the database
 *        is saved at once.
 */
static void load_database(void)
{
    db_load_t found = storage_load(&db);
    db_info_t info;

    storage_get_info(&info);

    if((found == DB_MIGRATED) && info.settings_kept)
    {
        /* Iteration 5 database: same users, layout and settings; only the
         * PINs became hashes. Saved at once (then storage_scrub()). */
        (void)save_users();
        console_event(CON_EV_DB_MIGRATED, info.found_version, db.users_cant);
    } else if(found != DB_LOADED)
    {
        uint16_t last;

        if(found == DB_NONE)
        {
            load_default_users();
        } else
        {
            console_event(CON_EV_DB_MIGRATED, info.found_version, db.users_cant);
        }
        db.layout     = occlog_latest_layout(&last) ? (uint16_t)(last + 1U) : 0U;
        db.brightness = VIS_BRIGHTNESS_DEFAULT;
        db.color_mode = (uint8_t)VIS_COLORS_DEFAULT;
        (void)save_users();
    } else
    {
        /* loaded as it is */
    }

    if(db.kdf_iter == 0U)
    {
        db.kdf_iter = (uint16_t)PIN_KDF_ITERATIONS;
    }

    /* Settings out of range (never expected): defaults */
    if((db.brightness < VIS_BRIGHTNESS_MIN) || (db.brightness > VIS_BRIGHTNESS_MAX))
    {
        db.brightness = VIS_BRIGHTNESS_DEFAULT;
    }
    if(db.color_mode >= (uint8_t)VIS_COLORS_COUNT)
    {
        db.color_mode = (uint8_t)VIS_COLORS_DEFAULT;
    }
}

/**
 * @brief Occupancy at start-up: the newest record of the log written for
 *        the current slot layout. With entry/exit control the counters are
 *        recomputed from who is inside (users that exist and have a floor,
 *        at most 4 per floor), so they always agree.
 */
static void restore_occupancy(void)
{
    occ_state_t st;

    memset(occupancy, 0, sizeof(occupancy));
    inside = 0U;

    if(!occlog_restore(db.layout, &st))
    {
        return;                             /* empty building */
    }

    if(APP_ENTRY_EXIT)
    {
        for(uint8_t i = 1U; i <= db.users_cant; i++)
        {
            uint8_t floor = db.users[i].floor;

            if(((st.inside & (1U << i)) != 0U) && (floor >= 1U) && (floor <= VIS_FLOORS) &&
               (occupancy[floor - 1U] < VIS_FLOOR_CAPACITY))
            {
                inside |= (uint16_t)(1U << i);
                occupancy[floor - 1U]++;
            }
        }
    } else
    {
        for(uint8_t f = 0; f < VIS_FLOORS; f++)
        {
            occupancy[f] = (st.count[f] < VIS_FLOOR_CAPACITY) ? st.count[f] : (uint8_t)VIS_FLOOR_CAPACITY;
        }
    }
}

/**
 * @brief Rotation in "CoL1..3" or "br 1..8": the matrix changes at once
 *        (preview); nothing is saved until the button is pressed.
 */
static void change_setting(bool dir)
{
    if(admin_sub_mode == ADMIN_SUB_SET_COLORS)
    {
        uint8_t last = (uint8_t)VIS_COLORS_COUNT - 1U;

        if(dir == IS_RIGHT)
        {
            db.color_mode = (db.color_mode >= last) ? 0U : (uint8_t)(db.color_mode + 1U);
        } else
        {
            db.color_mode = (db.color_mode == 0U) ? last : (uint8_t)(db.color_mode - 1U);
        }
        Vis_Post(VIS_EV_COLOR_MODE, db.color_mode);
    } else
    {
        /* Brightness: no wrap (from the brightest straight to the dimmest
         * would be a surprise) */
        if((dir == IS_RIGHT) && (db.brightness < VIS_BRIGHTNESS_MAX))
        {
            db.brightness++;
        } else if((dir != IS_RIGHT) && (db.brightness > VIS_BRIGHTNESS_MIN))
        {
            db.brightness--;
        }
        Vis_Post(VIS_EV_BRIGHTNESS, db.brightness);
    }
}

/**
 * @brief Button in "CoL1..3" or "br 1..8": saves the value (if it changed)
 *        and goes back to the menu.
 */
static void confirm_setting(void)
{
    bool    colors = (admin_sub_mode == ADMIN_SUB_SET_COLORS);
    uint8_t value  = colors ? db.color_mode : db.brightness;

    admin_sub_mode = colors ? ADMIN_SUB_COLORS : ADMIN_SUB_BRIGHTNESS;

    if(value != saved_setting)
    {
        bool ok = save_users();

        Vis_Post(ok ? VIS_EV_CONFIG_OK : VIS_EV_ERROR, 0U);
        console_event(ok ? CON_EV_SETTING : CON_EV_STORAGE_ERROR, (uint8_t)(colors ? 0U : 1U), value);
    }
}

/**
 * @brief The session ends while a setting is being chosen (timeout): back
 *        to the saved value.
 */
static void revert_setting(void)
{
    if(admin_sub_mode == ADMIN_SUB_SET_COLORS)
    {
        db.color_mode = saved_setting;
        Vis_Post(VIS_EV_COLOR_MODE, db.color_mode);
    } else if(admin_sub_mode == ADMIN_SUB_SET_BRIGHTNESS)
    {
        db.brightness = saved_setting;
        Vis_Post(VIS_EV_BRIGHTNESS, db.brightness);
    } else
    {
        /* nothing being chosen */
    }
}

/**
 * @brief Default users (used when the flash has no usable database): the
 *        administrator and the 9 cards of the TPF
 *        (1.4): cards 1-3 floor 1, cards 4-6 floor 2, cards 7-9 floor 3.
 *        Cards 1 and 4 are the users of the TP1; the others are new.
 */
static void load_default_users(void)
{
    typedef struct
    {
        uint8_t     id[ID_LENGTH];
        const char *pin;
        uint8_t     floor;
    } default_user_t;

    /* Factory credentials: in the firmware only to build the first database
     * (a product would force the administrator to change them) */
    static const default_user_t defaults[] = {
        { {6, 0, 3, 1, 6, 7, 0, 9}, "00000", USER_FLOOR_NONE },    /* administrator */
        { {4, 5, 4, 8, 3, 2, 0, 0}, "10229", 1 },                  /* card 1 (TP1) */
        { {2, 0, 0, 0, 0, 0, 0, 2}, "2222",  1 },                  /* card 2 */
        { {3, 0, 0, 0, 0, 0, 0, 3}, "3333",  1 },                  /* card 3 */
        { {4, 0, 6, 6, 6, 3, 4, 1}, "0428",  2 },                  /* card 4 (TP1) */
        { {5, 0, 0, 0, 0, 0, 0, 5}, "5555",  2 },                  /* card 5 */
        { {6, 0, 0, 0, 0, 0, 0, 6}, "6666",  2 },                  /* card 6 */
        { {7, 0, 0, 0, 0, 0, 0, 7}, "7777",  3 },                  /* card 7 */
        { {8, 0, 0, 0, 0, 0, 0, 8}, "8888",  3 },                  /* card 8 */
        { {9, 0, 0, 0, 0, 0, 0, 9}, "9999",  3 },                  /* card 9 */
    };
    const uint8_t count = (uint8_t)(sizeof(defaults) / sizeof(defaults[0]));

    _Static_assert(sizeof(defaults) / sizeof(defaults[0]) <= USERS_IN_SYSTEM_MAX, "too many default users");

    memset(db.users, 0xFF, sizeof(db.users));
    db.kdf_iter = (uint16_t)PIN_KDF_ITERATIONS;

    for(uint8_t i = 0; i < count; i++)
    {
        uint8_t pin[PASSWORD_MAX_LENGTH];
        uint8_t len = (uint8_t)strlen(defaults[i].pin);

        for(uint8_t k = 0; k < len; k++)
        {
            pin[k] = (uint8_t)(defaults[i].pin[k] - '0');
        }
        memcpy(db.users[i].id, defaults[i].id, ID_LENGTH);
        db.users[i].floor = defaults[i].floor;
        set_user_pin(&db.users[i], pin, len);
    }
    db.users_cant = (uint8_t)(count - 1U);
}

/**
 * @brief Writes the CPU load of the last second (iteration 6: measured with
 *        time stamps, because with WFI in the idle task the OS statistic
 *        cannot measure it any more; see power.h).
 *        Examples: "3.45" (< 10 %), "34.5" (< 100 %), "100".
 * @return Number of characters.
 */
static uint8_t format_cpu_usage(uint8_t text[DISPLAY_COUNT])
{
    uint16_t usage = power_cpu_load();          /* hundredths of a percent */

    if(usage < 1000U)
    {
        text[0] = (uint8_t)((usage / 100U) | CH_DP);
        text[1] = (uint8_t)((usage / 10U) % 10U);
        text[2] = (uint8_t)(usage % 10U);
        return 3U;
    }

    if(usage < 10000U)
    {
        text[0] = (uint8_t)(usage / 1000U);
        text[1] = (uint8_t)(((usage / 100U) % 10U) | CH_DP);
        text[2] = (uint8_t)((usage / 10U) % 10U);
        return 3U;
    }

    text[0] = 1U;
    text[1] = 0U;
    text[2] = 0U;
    return 3U;
}

/* =============================================================================
 * ITERATION 6
 * ========================================================================== */

/**
 * @brief Text of the next message state (scrolling if it does not fit).
 */
static void set_message(const char *text)
{
    uint32_t i = 0U;

    for(; (i < MESSAGE_MAX) && (text[i] != '\0'); i++)
    {
        message[i] = text[i];
    }
    message[i] = '\0';
    message_gen++;
    if(message_gen == 0U)
    {
        message_gen = 1U;                   /* 0 means "a static frame" */
    }
}

/**
 * @brief Shows a message (boot, demo) and then goes to next_state.
 */
static void show_message(const char *text, uint8_t next_state)
{
    set_message(text);
    msg_next = next_state;
    enter_state(SHOW_MESSAGE);
}

static bool is_message_state(uint8_t s)
{
    return (s == OPENING) || (s == ID_NOT_FOUND) || (s == BLOCKED) ||
           (s == FLOOR_FULL) || (s == SHOW_MESSAGE);
}

/**
 * @brief New PIN of a user: a fresh random salt and its PBKDF2 hash.
 */
static void set_user_pin(user_t *u, const uint8_t *pin, uint8_t len)
{
    (void)pin_new_salt(u->salt);
    pin_hash(pin, len, u->id, u->salt, db.kdf_iter, u->hash);
}

/**
 * @brief The PIN being entered against the stored hash of a user.
 */
static bool check_pin(uint8_t index)
{
    bool ok;

    if((password_counter < PASSWORD_MIN_LENGTH) || (index > db.users_cant))
    {
        return false;
    }
    trace_mark(MARK_PIN_CHECK, index);
    ok = pin_verify(password, password_counter, db.users[index].id, db.users[index].salt,
                    db.kdf_iter, db.users[index].hash);
    trace_mark(MARK_PIN_DONE, ok ? 1U : 0U);
    return ok;
}

/**
 * @brief Rest mode is allowed only when nobody is using the device.
 */
static bool rest_allowed(void)
{
    return !admin_session && !adding_user &&
           ((state == ASKING_ID) || ((state == WAITING_ID) && (id_counter == 0U)));
}

static void enter_rest(void)
{
    reset_session();
    state = ASKING_ID;
    deadline_active = false;                /* no state timers while resting */
    resting = true;
    display_sleep(true);
    Vis_Post(VIS_EV_REST, 1U);
    console_event(CON_EV_REST, 1U, 0U);
}

static void leave_rest(void)
{
    resting = false;
    display_sleep(false);
    Vis_Post(VIS_EV_REST, 0U);
    console_event(CON_EV_REST, 0U, 0U);
    reset_session();
    enter_state(ASKING_ID);
}

/**
 * @brief Occupancy of the three floors to Vis (the bars fill or drain).
 */
static void post_occupancy_set(void)
{
    for(uint8_t f = 0; f < VIS_FLOORS; f++)
    {
        (void)Vis_Post(VIS_EV_OCCUPANCY, VIS_OCC_ARG(f + 1U, occupancy[f], VIS_OCC_SET));
    }
}

/**
 * @brief Demo: the real state is put aside and a demo database (RAM) takes
 *        its place. The PINs of the demo users are hashed like real ones.
 */
static void demo_start(void)
{
    OS_ERR             err;
    uint8_t            count;
    const demo_user_t *users = demo_users(&count);

    if(resting)
    {
        leave_rest();
    }
    reset_session();

    /* Put the real state aside */
    saved_db = db;
    memcpy(saved_occupancy, occupancy, sizeof(saved_occupancy));
    saved_inside = inside;
    memcpy(saved_fail_count, fail_count, sizeof(saved_fail_count));
    memcpy(saved_blocked, blocked, sizeof(saved_blocked));

    demo_active = true;                     /* from here on nothing is saved */
    console_event(CON_EV_DEMO, 1U, 0U);

    /* Demo database */
    memset(db.users, 0xFF, sizeof(db.users));
    memset(occupancy, 0, sizeof(occupancy));
    memset(fail_count, 0, sizeof(fail_count));
    memset(blocked, 0, sizeof(blocked));
    inside = 0U;
    if(count > USERS_IN_SYSTEM_MAX)
    {
        count = USERS_IN_SYSTEM_MAX;
    }
    for(uint8_t i = 0; i < count; i++)
    {
        uint8_t pin[PASSWORD_MAX_LENGTH];
        uint8_t len = (uint8_t)strlen(users[i].pin);

        for(uint8_t k = 0; (k < len) && (k < PASSWORD_MAX_LENGTH); k++)
        {
            pin[k] = (uint8_t)(users[i].pin[k] - '0');
        }
        memcpy(db.users[i].id, users[i].id, ID_LENGTH);
        db.users[i].floor = users[i].floor;
        set_user_pin(&db.users[i], pin, len);
        sup_checkin(SUP_APP);               /* hashing takes a while */

        if(users[i].inside && (users[i].floor >= 1U) && (users[i].floor <= VIS_FLOORS))
        {
            inside |= (uint16_t)(1U << i);
            occupancy[users[i].floor - 1U]++;
        }
    }
    db.users_cant = (uint8_t)(count - 1U);
    post_occupancy_set();

    demo_rewind();
    demo_card = false;
    demo_deadline = OSTimeGet(&err);        /* first step at once */
}

/**
 * @brief End of the demo (script finished, SW2, or a real person): the real
 *        state comes back.
 */
static void demo_stop(void)
{
    OS_ERR err;

    if(!demo_active)
    {
        return;
    }
    last_input = OSTimeGet(&err);           /* a minute of normal screen before resting */

    db = saved_db;
    memcpy(occupancy, saved_occupancy, sizeof(occupancy));
    inside = saved_inside;
    memcpy(fail_count, saved_fail_count, sizeof(fail_count));
    memcpy(blocked, saved_blocked, sizeof(blocked));
    demo_active = false;

    if(demo_card)
    {
        card_reader_Discard();              /* a virtual swipe not consumed yet */
        demo_card = false;
    }

    reset_session();
    enter_state(ASKING_ID);
    post_occupancy_set();
    console_event(CON_EV_DEMO, 0U, 0U);
}

/**
 * @brief Executes the next input of the demo script.
 */
static void demo_tick(void)
{
    OS_ERR     err;
    demo_act_t act;

    if(!demo_next(&act))
    {
        demo_stop();
        return;
    }

    switch(act.kind)
    {
        case DEMO_ACT_RIGHT: handle_input(ENC_EV_RIGHT); break;
        case DEMO_ACT_LEFT:  handle_input(ENC_EV_LEFT);  break;
        case DEMO_ACT_PRESS: handle_input(ENC_EV_PRESS); break;

        case DEMO_ACT_SWIPE:
            /* A Track 2 bit stream, decoded by the card driver like a real one */
            demo_card = card_reader_Inject(act.pan, act.pan_length);
            break;

        case DEMO_ACT_TEXT:
            reset_session();
            show_message(act.text, ASKING_ID);
            break;

        default:
            break;
    }

    demo_deadline = OSTimeGet(&err) + MS_TO_TICKS(act.delay_ms);
}

/**
 * @brief Message of the first screen after an abnormal reset or a failed
 *        self-test (the details are in the console).
 */
static void boot_message(char *text, uint32_t size)
{
    const bb_info_t *bb = bb_info();

    text[0] = '\0';

    if(post_failed())
    {
        (void)fmt_snprintf(text, size, "FALLA AUTOTEST %s", post_first_failure());
    } else if(bb->abnormal)
    {
        if((bb->srs0 & RCM_SRS0_WDOG_MASK) != 0U)
        {
            (void)fmt_snprintf(text, size, "REINICIO POR WATCHDOG");
        } else
        {
            (void)fmt_snprintf(text, size, "REINICIO POR FALLA");
        }
    } else
    {
        /* normal start-up: straight to "-Id-" */
    }
}

