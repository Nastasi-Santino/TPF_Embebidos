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
#include "vis.h"
#include "debug_tp.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define SELECTION_MODES      16U  /**< Digits 0-9 plus 6 actions */
#define ID_LENGTH            USER_ID_LENGTH
#define PASSWORD_MIN_LENGTH   4U
#define PASSWORD_MAX_LENGTH  USER_PASSWORD_MAX
#define MAX_PASSWORD_TRIES    3U  /**< Consecutive wrong PINs before the ID is blocked */

#define ADMIN_USER_INDEX      0U  /**< users[0] is the administrator */

/* State durations (TP1 values) and inactivity limits */
#define PROMPT_MS             2000U   /**< "-Id-", "PSSd", "IdnF", "bad" */
#define INACTIVITY_MS        20000U   /**< Data entry without activity */
#define OPENING_MS            5000U   /**< Electric latch open */
#define WRONG_PASSWORD_MS     1000U   /**< "XXX" */
#define ADMIN_INACTIVITY_MS  30000U   /**< New: the admin menu also closes by itself */
#define CPU_REFRESH_MS         500U   /**< Admin "CPu" screen refresh */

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
    ADMIN_SUB_EXIT,         /**< "EXIt" */
    ADMIN_SUB_SHOW_CANT,    /**< Number of users */
    ADMIN_SUB_SELECT_ID,    /**< Choose a user to see its ID */
    ADMIN_SUB_DELETE_ID,    /**< Choose a user to delete */
    ADMIN_SUB_SHOW_CPU,     /**< CPU usage, refreshed every 0.5 s (new) */
    ADMIN_SUB_FULL          /**< "FULL": no room for another user (new) */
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
static void add_user(void);
static void delete_user(uint8_t index);
static bool save_users(void);
static void load_default_users(void);
static uint8_t format_cpu_usage(uint8_t text[DISPLAY_COUNT]);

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
};

/* User database */
static user_t  users[USERS_IN_SYSTEM_MAX];      /**< users[0] = administrator */
static uint8_t users_cant;                      /**< Regular users (without the administrator) */
static uint8_t active_user;                     /**< Index of the identified user */
static uint8_t fail_count[USERS_IN_SYSTEM_MAX]; /**< Consecutive wrong PINs, per user */
static bool    blocked[USERS_IN_SYSTEM_MAX];    /**< Blocked users (RAM, cleared on reset) */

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

/* Input buffers */
static uint8_t id[ID_LENGTH];
static uint8_t id_counter;
static uint8_t password[PASSWORD_MAX_LENGTH];
static uint8_t password_counter;
static uint8_t selection;

/* Messages */
static const uint8_t good[4]         = {CH_G, CH_o, CH_o, CH_d};
static const uint8_t wrong[3]        = {CH_X, CH_X, CH_X};
static const uint8_t id_msg[4]       = {CH_DASH, CH_I, CH_d, CH_DASH};
static const uint8_t id_nF[4]        = {CH_I, CH_d, CH_n, CH_F};
static const uint8_t used_msg[4]     = {CH_u, CH_S, CH_E, CH_d};
static const uint8_t password_msg[4] = {CH_P, CH_S, CH_S, CH_d};
static const uint8_t bad[3]          = {CH_b, CH_a, CH_d};
static const uint8_t cant[4]         = {CH_C, CH_a, CH_n, CH_t};
static const uint8_t ids[4]          = {CH_I, CH_d, CH_APOSTROFE, CH_S};
static const uint8_t add_msg[3]      = {CH_a, CH_d, CH_d};
static const uint8_t dlt[3]          = {CH_d, CH_l, CH_t};
static const uint8_t cpu_msg[3]      = {CH_C, CH_P, CH_u};
static const uint8_t exit_msg[4]     = {CH_E, CH_X, CH_I, CH_t};
static const uint8_t full_msg[4]     = {CH_F, CH_U, CH_L, CH_L};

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

    if(!loadUsersFromFlash(users, &users_cant))
    {
        load_default_users();
        (void)save_users();
    } else if(flash_storage_NeedsUpgrade())
    {
        (void)save_users();             /* TP1 database -> format v2 */
    }

    memset(fail_count, 0, sizeof(fail_count));
    memset(blocked, 0, sizeof(blocked));

    reset_session();
    state = ASKING_ID;

    return ok;
}

void App_Task(void *p_arg)
{
    OS_PEND_DATA pend_tbl[2];

    (void)p_arg;

    enter_state(ASKING_ID);

    while(1)
    {
        OS_ERR  err;
        OS_TICK wait = 0u;              /* 0 = wait forever */

        render();

        /* Time left in the current state */
        if(deadline_active)
        {
            int32_t left = (int32_t)(deadline - OSTimeGet(&err));

            if(left <= 0)
            {
                on_timeout();
                continue;
            }
            wait = (OS_TICK)left;
        }

        /* The CPU usage screen is refreshed periodically */
        if((state == ADMIN_MODE) && (admin_sub_mode == ADMIN_SUB_SHOW_CPU))
        {
            if((wait == 0u) || (wait > MS_TO_TICKS(CPU_REFRESH_MS)))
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
            on_encoder(encoder_EventFromMsg(pend_tbl[0].RdyMsgPtr));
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
 * @brief Encoder rotation or button press.
 */
static void on_encoder(encoder_event_t ev)
{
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
    if((state == ASKING_ID) || (state == WAITING_ID) || (state == ID_NOT_FOUND))
    {
        track2_card_t card;

        if(card_reader_Read(&card) && (card.pan_length >= ID_LENGTH))
        {
            /* The ID is the first 8 digits of the PAN */
            memcpy(id, card.pan, ID_LENGTH);
            id_counter = ID_LENGTH;
            id_entered();
        } else
        {
            Vis_Post(VIS_EV_CARD_INVALID, 0U);
        }
    } else
    {
        card_reader_Discard();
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
                enter_state(BLOCKED);
                Vis_Post(VIS_EV_USER_BLOCKED, 0U);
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
            row = (uint8_t)((row + 1U) & 0x01U);        /* toggle between the two halves */
            break;

        case WAITING_PASSWORD:
        case CHANGING_PASSWORD:
            changeSelection(dir, password_counter == PASSWORD_MAX_LENGTH);
            break;

        case BRIGHTNESS:
            changeBrightness(dir);
            break;

        case ADMIN_MODE:
            if(admin_sub_mode < ADMIN_SUB_SHOW_CANT)
            {
                adminMenu(dir);
            } else if((admin_sub_mode == ADMIN_SUB_SELECT_ID) || (admin_sub_mode == ADMIN_SUB_DELETE_ID))
            {
                changeIdMenuAdmin(dir);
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
            selection = (users_cant != 0U) ? 1U : CH_E;
            break;

        case ADMIN_SUB_ADD:
            if((uint8_t)(users_cant + 1U) >= USERS_IN_SYSTEM_MAX)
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
            selection = (users_cant != 0U) ? 1U : CH_E;
            break;

        case ADMIN_SUB_CPU:
            admin_sub_mode = ADMIN_SUB_SHOW_CPU;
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
                memcpy(id, users[selection].id, ID_LENGTH);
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
    OS_ERR err;

    if(state_timing[state].ms != 0U)
    {
        deadline = OSTimeGet(&err) + MS_TO_TICKS(state_timing[state].ms);
        deadline_active = true;
    } else
    {
        deadline_active = false;
    }
}

/**
 * @brief Clears everything a session leaves behind. In TP1 some of these
 *        flags survived a timeout (adding_user, prev_state == ADMIN_MODE),
 *        which let the next person register a user or reach the admin menu.
 */
static void reset_session(void)
{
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
            break;

        case ID_NOT_FOUND:
            data = id_in_use ? used_msg : id_nF;
            length = 4U;
            break;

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

        case OPENING:
            data = good;
            length = 4U;
            status = ALL_LEDS_ON;
            break;

        case WRONG_PASSWORD:
            data = wrong;
            length = (fail_count[active_user] < 3U) ? fail_count[active_user] : 3U;
            break;

        case BLOCKED:
            data = bad;
            length = 3U;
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
                case ADMIN_SUB_EXIT:      data = exit_msg; length = 4U; break;
                case ADMIN_SUB_SHOW_CANT: data = &users_cant; length = 1U; break;
                case ADMIN_SUB_FULL:      data = full_msg; length = 4U; break;

                case ADMIN_SUB_SHOW_CPU:
                    length = format_cpu_usage(cpu_text);
                    data = cpu_text;
                    break;

                case ADMIN_SUB_SELECT_ID:
                case ADMIN_SUB_DELETE_ID:
                    mode = EDITING;             /* only the selection: user number or 'E' */
                    break;

                default:
                    break;
            }
            break;

        default:
            break;
    }

    display_print(data, length, selection, mode, hidden, row, status);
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
    for(uint8_t i = 0; i <= users_cant; i++)
    {
        if(memcmp(id, users[i].id, ID_LENGTH) == 0)    /* TP1 read id[8] (out of bounds) */
        {
            active_user = i;
            return true;
        }
    }

    return false;
}

static bool matchPassword(void)
{
    if(password_counter != users[active_user].password_length)
    {
        return false;
    }

    return memcmp(password, users[active_user].password, password_counter) == 0;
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

    if(users_cant == 0U)
    {
        selection = CH_E;
        return;
    }

    min = 1U;
    max = users_cant;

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
        enter_state(ID_NOT_FOUND);
        Vis_Post(VIS_EV_ID_UNKNOWN, 0U);
    } else if(blocked[active_user])
    {
        enter_state(BLOCKED);
        Vis_Post(VIS_EV_USER_BLOCKED, 0U);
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
        add_user();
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
    } else
    {
        enter_state(OPENING);
        Vis_Post(VIS_EV_ACCESS_GRANTED, users[active_user].floor);
    }
}

/**
 * @brief ENTER in CHANGING_PASSWORD: stores the new PIN and opens.
 */
static void password_changed(void)
{
    memcpy(users[active_user].password, password, password_counter);
    users[active_user].password_length = password_counter;

    bool saved = save_users();              /* TP1 only changed it in RAM */

    id_counter = 0U;
    password_counter = 0U;
    selection = 0U;
    enter_state(OPENING);
    Vis_Post(saved ? VIS_EV_ACCESS_GRANTED : VIS_EV_ERROR, users[active_user].floor);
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
static void add_user(void)
{
    uint8_t slot = (uint8_t)(users_cant + 1U);

    memset(&users[slot], 0xFF, sizeof(user_t));
    memcpy(users[slot].id, id, ID_LENGTH);
    memcpy(users[slot].password, password, password_counter);
    users[slot].password_length = password_counter;
    users[slot].floor = USER_FLOOR_NONE;    /* TPF iteration 2: choose the floor */
    fail_count[slot] = 0U;
    blocked[slot] = false;
    users_cant++;

    bool saved = save_users();

    adding_user = false;
    id_counter = 0U;
    password_counter = 0U;
    admin_sub_mode = ADMIN_SUB_CANT;
    enter_state(OPENING);                   /* "Good", as in TP1 */
    Vis_Post(saved ? VIS_EV_CONFIG_OK : VIS_EV_ERROR, 0U);
}

/**
 * @brief Deletes users[index] (1..users_cant) and shifts the rest.
 */
static void delete_user(uint8_t index)
{
    if((index == ADMIN_USER_INDEX) || (index > users_cant))
    {
        return;
    }

    for(uint8_t i = index; i < users_cant; i++)
    {
        users[i]      = users[i + 1U];
        fail_count[i] = fail_count[i + 1U];
        blocked[i]    = blocked[i + 1U];      /* TP1 kept indexes of the old positions */
    }

    memset(&users[users_cant], 0xFF, sizeof(user_t));
    fail_count[users_cant] = 0U;
    blocked[users_cant] = false;
    users_cant--;

    Vis_Post(save_users() ? VIS_EV_CONFIG_OK : VIS_EV_ERROR, 0U);
}

static bool save_users(void)
{
    return saveUsersToFlash(users, users_cant);
}

/**
 * @brief TP1 default users (used when the flash has no database).
 */
static void load_default_users(void)
{
    memset(users, 0xFF, sizeof(users));

    users[0] = (user_t){                    /* administrator */
        .id = {6, 0, 3, 1, 6, 7, 0, 9},
        .password = {0, 0, 0, 0, 0},
        .password_length = 5,
        .floor = USER_FLOOR_NONE,
        .reserved = 0xFF
    };

    users[1] = (user_t){
        .id = {4, 5, 4, 8, 3, 2, 0, 0},
        .password = {1, 0, 2, 2, 9},
        .password_length = 5,
        .floor = 1,
        .reserved = 0xFF
    };

    users[2] = (user_t){
        .id = {4, 0, 6, 6, 6, 3, 4, 1},
        .password = {0, 4, 2, 8, 0xFF},
        .password_length = 4,
        .floor = 2,
        .reserved = 0xFF
    };

    users_cant = 2U;
}

/**
 * @brief Writes the CPU usage measured by the OS statistic task.
 *        Examples: "3.45" (< 10 %), "34.5" (< 100 %), "100".
 * @return Number of characters.
 */
static uint8_t format_cpu_usage(uint8_t text[DISPLAY_COUNT])
{
    uint16_t usage = debug_tp_cpu_usage();      /* hundredths of a percent */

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
