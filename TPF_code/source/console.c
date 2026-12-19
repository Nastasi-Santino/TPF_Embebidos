/***************************************************************************//**
  @file     console.c
  @brief    Administration console over UART0 / OpenSDA USB (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "console.h"
#include "uart.h"
#include "fmt.h"
#include "board.h"
#include "App.h"
#include "vis.h"
#include "trace.h"
#include "power.h"
#include "monitor.h"
#include "blackbox.h"
#include "post.h"
#include "sha256.h"
#include "pin_hash.h"
#include "flash_storage.h"
#include "flash.h"
#include "occ_log.h"
#include "fault_inject.h"
#include "timestamp.h"
#include "hardware.h"
#include <os.h>
#include <string.h>
#include <stdarg.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define LINE_MAX            64U
#define OUT_MAX             160U
#define ARGS_MAX            6U

#define POLL_MS             250U                /**< Longest wait (the monitor expects check-ins) */
#define SESSION_TIMEOUT_MS  (5U * 60U * 1000U)  /**< Administrator session without commands */
#define LOGIN_TRIES         3U
#define LOGIN_LOCK_MS       30000U              /**< After 3 wrong PINs: no more tries for 30 s */

#define MS_TO_TICKS(ms)     ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))
#define TICKS_TO_MS(t)      ((uint32_t)(((uint64_t)(t) * 1000U) / (uint32_t)OSCfg_TickRate_Hz))

#define MSG_PACK(e, a, b)   ((void *)(uintptr_t)(((uint32_t)(e) << 16) | ((uint32_t)(a) << 8) | (uint32_t)(b)))
#define MSG_EV(m)           ((con_event_t)(((uintptr_t)(m) >> 16) & 0xFFU))
#define MSG_A(m)            ((uint8_t)(((uintptr_t)(m) >> 8) & 0xFFU))
#define MSG_B(m)            ((uint8_t)((uintptr_t)(m) & 0xFFU))

#define CTRL_C              0x03
#define ESC                 0x1B

#ifdef __OPTIMIZE__
#define BUILD_OPT           "optimizado"
#else
#define BUILD_OPT           "-O0"
#endif

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef struct
{
    const char *name;
    const char *alias;
    bool        admin;          /**< Needs the administrator session */
    void      (*run)(uint8_t argc, char *argv[]);
    const char *help;
} command_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void out(const char *s);
static void outf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void prompt(void);
static void print_event(void *msg);
static void handle_char(char c);
static void execute(char *text);
static bool check_cancel(void);
static const char *exc_name(uint8_t exc);
static void print_pct(uint16_t hundredths);
static void print_pct_np(uint16_t hundredths);
static void print_id(const uint8_t id[8]);
static void print_hex(const uint8_t *p, uint8_t n);
static void reset_cause_line(uint8_t srs0, uint8_t srs1);
static void record_report(const bb_record_t *r);

static void cmd_help(uint8_t argc, char *argv[]);
static void cmd_status(uint8_t argc, char *argv[]);
static void cmd_boot(uint8_t argc, char *argv[]);
static void cmd_blackbox(uint8_t argc, char *argv[]);
static void cmd_tasks(uint8_t argc, char *argv[]);
static void cmd_isr(uint8_t argc, char *argv[]);
static void cmd_trace(uint8_t argc, char *argv[]);
static void cmd_power(uint8_t argc, char *argv[]);
static void cmd_flash(uint8_t argc, char *argv[]);
static void cmd_crypto(uint8_t argc, char *argv[]);
static void cmd_users(uint8_t argc, char *argv[]);
static void cmd_demo(uint8_t argc, char *argv[]);
static void cmd_rest(uint8_t argc, char *argv[]);
static void cmd_events(uint8_t argc, char *argv[]);
static void cmd_login(uint8_t argc, char *argv[]);
static void cmd_logout(uint8_t argc, char *argv[]);
static void cmd_fault(uint8_t argc, char *argv[]);
static void cmd_reset(uint8_t argc, char *argv[]);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static OS_Q conQ;

static const command_t commands[] = {
    { "ayuda",    "help",   false, cmd_help,     "esta lista" },
    { "estado",   "status", false, cmd_status,   "resumen: ocupacion, CPU, modo" },
    { "arranque", "boot",   false, cmd_boot,     "causa del ultimo reset y autodiagnostico (POST)" },
    { "caja",     "bb",     false, cmd_blackbox, "caja negra: ultima falla [borrar]" },
    { "tareas",   "tasks",  false, cmd_tasks,    "tareas: CPU, pila, cambios de contexto" },
    { "isr",      0,        false, cmd_isr,      "interrupciones: cantidad, duracion" },
    { "traza",    "trace",  false, cmd_trace,    "traza para el Gantt: traza [ms] [tarjeta|pin] [lite]" },
    { "energia",  "power",  false, cmd_power,    "bajo consumo: energia [wfi on|off]" },
    { "flash",    0,        false, cmd_flash,    "base de usuarios, log y desgaste" },
    { "cripto",   "crypto", false, cmd_crypto,   "SHA-256/MMCAU/PBKDF2: cripto [bench]" },
    { "demo",     0,        false, cmd_demo,     "inicia o detiene el modo demo (= SW2)" },
    { "reposo",   "rest",   false, cmd_rest,     "modo reposo ya, o despertar (= SW3)" },
    { "eventos",  "events", false, cmd_events,   "eventos en vivo: eventos on|off" },
    { "login",    0,        false, cmd_login,    "inicia la sesion de administrador (PIN)" },
    { "logout",   0,        false, cmd_logout,   "cierra la sesion" },
    { "usuarios", "users",  true,  cmd_users,    "lista de usuarios (sal y hash, nunca el PIN)" },
    { "falla",    "fault",  true,  cmd_fault,    "falla colgar|bloquear|isr|bus|div0|nulo|udf" },
    { "reset",    0,        true,  cmd_reset,    "reinicia el MCU" },
};

#define COMMAND_COUNT   (sizeof(commands) / sizeof(commands[0]))

/* Exception numbers of the interrupts the firmware uses */
static const struct
{
    uint8_t     exc;
    const char *name;
} exc_names[] = {
    { 16U + (uint8_t)DMA0_IRQn,          "DMA0_matriz"   },
    { 16U + (uint8_t)DMA_Error_IRQn,     "DMA_error"     },
    { 16U + (uint8_t)FTFE_IRQn,          "FTFE_flash"    },
    { 16U + (uint8_t)WDOG_EWM_IRQn,      "WDOG"          },
    { 16U + (uint8_t)UART0_RX_TX_IRQn,   "UART0_consola" },
    { 16U + (uint8_t)PIT0_IRQn,          "PIT0_display"  },
    { 16U + (uint8_t)PIT1_IRQn,          "PIT1_encoder"  },
    { 16U + (uint8_t)PORTA_IRQn,         "PORTA_SW3"     },
    { 16U + (uint8_t)PORTB_IRQn,         "PORTB_encoder" },
    { 16U + (uint8_t)PORTC_IRQn,         "PORTC_enc_SW2" },
    { 16U + (uint8_t)PORTD_IRQn,         "PORTD_lector"  },
    { 16U + (uint8_t)SWI_IRQn,           "SWI_falla"     },
    { 16U + (uint8_t)FTM3_IRQn,          "FTM3"          },
    { 15U,                               "SysTick"       },
};

/* Console state (only this task) */
static char     line[LINE_MAX];
static uint8_t  line_len;
static bool     last_cr;
static uint8_t  esc_state;              /**< 0 normal, 1 after ESC, 2 after ESC [ */
static bool     events_on = true;
static bool     logged_in;
static bool     pin_mode;               /**< The line being typed is the PIN (hidden) */
static uint8_t  login_fails;
static OS_TICK  lock_until;
static OS_TICK  last_command;
static volatile uint32_t dropped_events;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool Console_Init(void)
{
    OS_ERR err;
    const UART_config_t cfg = {
        .UART_num          = CONSOLE_UART,
        .mode              = RECEIVE_AND_TRANSMIT,
        .data_length       = EIGHT_BIT_DATA,
        .stop_length       = ONE_BIT_STOP,
        .parity            = NO_PARITY,
        .first_bit         = LSB_FIRST,
        .baudrate          = CONSOLE_BAUDRATE,
        .use_hw_fifo       = true,
        .receive_blocking  = NON_BLOCKING_UART,
        .transmit_blocking = NON_BLOCKING_UART,
        .irq_priority      = IRQ_PRIO_UART,
    };

    OSQCreate(&conQ, (CPU_CHAR *)"Console events", (OS_MSG_QTY)CONSOLE_QUEUE_SIZE, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }
    return UART_init(cfg);
}

void console_event(con_event_t event, uint8_t a, uint8_t b)
{
    OS_ERR err;

    OSQPost(&conQ, MSG_PACK(event, a, b), (OS_MSG_SIZE)0u, OS_OPT_POST_FIFO, &err);
    if(err != OS_ERR_NONE)
    {
        dropped_events++;
    }
}

void Console_Task(void *p_arg)
{
    OS_ERR       err;
    OS_PEND_DATA pend[2];

    (void)p_arg;

    outf("\r\n\r\n=== TPF Grupo 2 - Control de acceso sobre uC/OS-III ===\r\n");
    outf("Compilado %s %s (%s). Consola: 115200 8N1. Escriba 'ayuda'.\r\n", __DATE__, __TIME__, BUILD_OPT);
    cmd_boot(0U, (char **)0);
    if(bb_info()->fault != (const bb_record_t *)0)
    {
        outf("Hay un registro en la caja negra: ver 'caja'.\r\n");
    }
    last_command = OSTimeGet(&err);
    prompt();

    while(1)
    {
        sup_checkin(SUP_CONSOLE);

        /* Characters typed */
        while(UART_words_received(CONSOLE_UART) != 0U)
        {
            char buf[16];
            uint16_t n = UART_read(CONSOLE_UART, (uint8_t *)buf, (uint16_t)sizeof(buf), 1u);

            for(uint16_t i = 0; i < n; i++)
            {
                handle_char(buf[i]);
            }
        }

        /* Administrator session expires */
        if(logged_in && ((OS_TICK)(OSTimeGet(&err) - last_command) > MS_TO_TICKS(SESSION_TIMEOUT_MS)))
        {
            logged_in = false;
            out("\r\n(sesion de administrador cerrada por inactividad)\r\n");
            prompt();
        }

        /* Wait for a character or an event */
        pend[0].PendObjPtr = (OS_PEND_OBJ *)UART_rx_semaphore(CONSOLE_UART);
        pend[1].PendObjPtr = (OS_PEND_OBJ *)&conQ;
        (void)OSPendMulti(pend, 2u, MS_TO_TICKS(POLL_MS), OS_OPT_PEND_BLOCKING, &err);

        if((err == OS_ERR_NONE) && (pend[1].RdyObjPtr != (OS_PEND_OBJ *)0))
        {
            print_event(pend[1].RdyMsgPtr);
        }

        /* The rest of the events waiting */
        for(uint8_t i = 0; i < CONSOLE_QUEUE_SIZE; i++)
        {
            OS_MSG_SIZE size;
            void *msg = OSQPend(&conQ, 0u, OS_OPT_PEND_NON_BLOCKING, &size, (CPU_TS *)0, &err);

            if(err != OS_ERR_NONE)
            {
                break;
            }
            print_event(msg);
        }
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS: OUTPUT
 ******************************************************************************/

static void out(const char *s)
{
    (void)UART_write(CONSOLE_UART, (const uint8_t *)s, (uint16_t)strlen(s));
}

static void outf(const char *fmt, ...)
{
    char    buf[OUT_MAX];
    va_list ap;

    va_start(ap, fmt);
    (void)fmt_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out(buf);
}

static void prompt(void)
{
    out(pin_mode ? "PIN: " : (logged_in ? "tpf# " : "tpf> "));
    for(uint8_t i = 0; i < line_len; i++)
    {
        char c[2] = { pin_mode ? '*' : line[i], '\0' };
        out(c);
    }
}

/**
 * @brief "12.34" from hundredths.
 */
static void print_pct(uint16_t hundredths)
{
    outf("%3u.%02u", (unsigned)(hundredths / 100U), (unsigned)(hundredths % 100U));
}

static void print_pct_np(uint16_t hundredths)
{
    outf("%u.%02u", (unsigned)(hundredths / 100U), (unsigned)(hundredths % 100U));
}

static void print_id(const uint8_t id[8])
{
    char s[9];

    for(uint8_t i = 0; i < 8U; i++)
    {
        s[i] = (char)('0' + ((id[i] <= 9U) ? id[i] : 0U));
    }
    s[8] = '\0';
    out(s);
}

static void print_hex(const uint8_t *p, uint8_t n)
{
    for(uint8_t i = 0; i < n; i++)
    {
        outf("%02x", (unsigned)p[i]);
    }
}

static const char *exc_name(uint8_t exc)
{
    for(uint8_t i = 0; i < (uint8_t)(sizeof(exc_names) / sizeof(exc_names[0])); i++)
    {
        if(exc_names[i].exc == exc)
        {
            return exc_names[i].name;
        }
    }
    return (exc == 0U) ? "tarea" : "IRQ";
}

/**
 * @brief Ctrl-C typed? (long outputs check it from time to time)
 */
static bool check_cancel(void)
{
    sup_checkin(SUP_CONSOLE);
    while(UART_words_received(CONSOLE_UART) != 0U)
    {
        uint8_t c;

        if((UART_read(CONSOLE_UART, &c, 1U, 1u) == 1U) && (c == (uint8_t)CTRL_C))
        {
            return true;
        }
    }
    return false;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS: LIVE EVENTS
 ******************************************************************************/

static void print_event(void *msg)
{
    con_event_t ev = MSG_EV(msg);
    uint8_t     a  = MSG_A(msg);
    uint8_t     b  = MSG_B(msg);
    OS_ERR      err;
    uint32_t    ms = TICKS_TO_MS(OSTimeGet(&err));
    app_user_t  u;
    bool        important = (ev == CON_EV_TASK_HUNG) || (ev == CON_EV_DB_MIGRATED) ||
                            (ev == CON_EV_STORAGE_ERROR);

    if(!events_on && !important)
    {
        return;
    }

    out("\r\033[K");                        /* the line being typed goes below */
    outf("[%6lu.%03lu] ", (unsigned long)(ms / 1000U), (unsigned long)(ms % 1000U));

    switch(ev)
    {
        case CON_EV_ACCESS_IN:
        case CON_EV_ACCESS_OUT:
            outf("%s usuario %u (ID ", (ev == CON_EV_ACCESS_IN) ? "ENTRADA" : "SALIDA ", (unsigned)a);
            if(App_GetUser(a, &u)) { print_id(u.id); }
            outf(") %s piso %u, quedan %u/4\r\n", (ev == CON_EV_ACCESS_IN) ? "entra al" : "sale del",
                 (unsigned)(b >> 4), (unsigned)(b & 0x0FU));
            break;
        case CON_EV_ACCESS:
            outf("ACCESO  usuario %u (sin contar: sin piso o piso lleno)\r\n", (unsigned)a);
            break;
        case CON_EV_FLOOR_FULL:
            outf("RECHAZO usuario %u: piso %u lleno\r\n", (unsigned)a, (unsigned)b);
            break;
        case CON_EV_WRONG_PIN:
            outf("PIN INCORRECTO usuario %u (intento %u de 3)\r\n", (unsigned)a, (unsigned)b);
            break;
        case CON_EV_BLOCKED:
            outf("BLOQUEADO usuario %u (3 PIN incorrectos)\r\n", (unsigned)a);
            break;
        case CON_EV_UNKNOWN_ID:
            out("RECHAZO ID no registrado\r\n");
            break;
        case CON_EV_CARD_INVALID:
            out("TARJETA ilegible (paridad o LRC)\r\n");
            break;
        case CON_EV_ADMIN_IN:
            out("ADMIN sesion iniciada en el equipo\r\n");
            break;
        case CON_EV_ADMIN_OUT:
            out("ADMIN sesion cerrada en el equipo\r\n");
            break;
        case CON_EV_USER_ADDED:
            outf("ALTA usuario %u, piso %u (PIN guardado como hash PBKDF2)\r\n", (unsigned)a, (unsigned)b);
            break;
        case CON_EV_USER_DELETED:
            outf("BAJA usuario %u\r\n", (unsigned)a);
            break;
        case CON_EV_PIN_CHANGED:
            outf("PIN cambiado, usuario %u (sal nueva)\r\n", (unsigned)a);
            break;
        case CON_EV_COUNTERS_RESET:
            out("CONTADORES de ocupacion en cero\r\n");
            break;
        case CON_EV_SETTING:
            outf("CONFIG %s = %u\r\n", (a == 0U) ? "modo de colores" : "brillo de la matriz", (unsigned)b);
            break;
        case CON_EV_STORAGE_ERROR:
            out("ERROR al grabar la flash\r\n");
            break;
        case CON_EV_DEMO:
            out((a != 0U) ? "DEMO iniciada (base de datos en RAM)\r\n" : "DEMO terminada: estado real restaurado\r\n");
            break;
        case CON_EV_REST:
            out((a != 0U) ? "REPOSO display apagado, matriz al minimo\r\n" : "ACTIVO fin del reposo\r\n");
            break;
        case CON_EV_TASK_HUNG:
            outf("WATCHDOG la tarea %s no responde hace %u.%u s: se guarda en la caja negra "
                 "y el watchdog reinicia el MCU\r\n", sup_name((sup_id_t)a), (unsigned)(b / 10U), (unsigned)(b % 10U));
            break;
        case CON_EV_DB_MIGRATED:
            outf("BASE migrada de la version %u (%u usuarios): los PIN ahora son hashes PBKDF2 "
                 "y la copia vieja se borra\r\n", (unsigned)a, (unsigned)b);
            break;
        default:
            outf("evento %u\r\n", (unsigned)ev);
            break;
    }
    prompt();
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS: LINE EDITOR AND COMMANDS
 ******************************************************************************/

static void handle_char(char c)
{
    /* Escape sequences (arrows...): ignored */
    if(esc_state == 1U)
    {
        esc_state = (c == '[') ? 2U : 0U;
        return;
    }
    if(esc_state == 2U)
    {
        if((c >= '@') && (c <= '~'))
        {
            esc_state = 0U;
        }
        return;
    }
    if(c == ESC)
    {
        esc_state = 1U;
        return;
    }

    if((c == '\r') || (c == '\n'))
    {
        if((c == '\n') && last_cr)
        {
            last_cr = false;
            return;                         /* CR LF */
        }
        last_cr = (c == '\r');
        out("\r\n");
        line[line_len] = '\0';
        line_len = 0U;
        execute(line);
        prompt();
        return;
    }
    last_cr = false;

    if(c == CTRL_C)
    {
        line_len = 0U;
        pin_mode = false;
        out("^C\r\n");
        prompt();
        return;
    }
    if((c == '\b') || (c == 0x7F))
    {
        if(line_len != 0U)
        {
            line_len--;
            out("\b \b");
        }
        return;
    }
    if((c >= ' ') && (c <= '~') && (line_len < (LINE_MAX - 1U)))
    {
        char echo[2] = { pin_mode ? '*' : c, '\0' };

        line[line_len++] = c;
        out(echo);
    }
}

static void execute(char *text)
{
    OS_ERR err;
    char  *argv[ARGS_MAX];
    uint8_t argc = 0U;

    last_command = OSTimeGet(&err);

    /* The PIN of "login" */
    if(pin_mode)
    {
        uint8_t digits[8];
        uint8_t n = 0U;

        pin_mode = false;
        for(char *p = text; (*p != '\0') && (n < sizeof(digits)); p++)
        {
            if((*p >= '0') && (*p <= '9'))
            {
                digits[n++] = (uint8_t)(*p - '0');
            }
        }
        out("Verificando (PBKDF2)...\r\n");
        if(App_CheckAdminPin(digits, n))
        {
            logged_in = true;
            login_fails = 0U;
            out("Sesion de administrador iniciada (se cierra sola a los 5 min sin comandos).\r\n");
        } else
        {
            login_fails++;
            outf("PIN incorrecto (%u de %u).\r\n", (unsigned)login_fails, (unsigned)LOGIN_TRIES);
            if(login_fails >= LOGIN_TRIES)
            {
                login_fails = 0U;
                lock_until  = OSTimeGet(&err) + MS_TO_TICKS(LOGIN_LOCK_MS);
                out("Demasiados intentos: login bloqueado 30 s.\r\n");
            }
        }
        memset(digits, 0, sizeof(digits));
        memset(line, 0, sizeof(line));
        return;
    }

    /* Split in words */
    for(char *p = text; (*p != '\0') && (argc < ARGS_MAX); )
    {
        while(*p == ' ')
        {
            p++;
        }
        if(*p == '\0')
        {
            break;
        }
        argv[argc++] = p;
        while((*p != ' ') && (*p != '\0'))
        {
            p++;
        }
        if(*p == ' ')
        {
            *p++ = '\0';
        }
    }
    if(argc == 0U)
    {
        return;
    }
    if(strcmp(argv[0], "?") == 0)
    {
        argv[0] = (char *)"ayuda";
    }

    for(uint8_t i = 0; i < COMMAND_COUNT; i++)
    {
        const command_t *cmd = &commands[i];

        if((strcmp(argv[0], cmd->name) == 0) ||
           ((cmd->alias != (const char *)0) && (strcmp(argv[0], cmd->alias) == 0)))
        {
            if(cmd->admin && !logged_in)
            {
                out("Requiere la sesion de administrador: 'login'.\r\n");
                return;
            }
            cmd->run(argc, argv);
            return;
        }
    }
    outf("Comando desconocido: '%s'. Escriba 'ayuda'.\r\n", argv[0]);
}

/* ---- ayuda ----------------------------------------------------------------- */

static void cmd_help(uint8_t argc, char *argv[])
{
    (void)argc;
    (void)argv;
    out("Comandos (los marcados con * requieren 'login'):\r\n");
    for(uint8_t i = 0; i < COMMAND_COUNT; i++)
    {
        outf("  %c %-9s %s\r\n", commands[i].admin ? '*' : ' ', commands[i].name, commands[i].help);
    }
    out("Ctrl-C cancela una salida larga.\r\n");
}

/* ---- estado ---------------------------------------------------------------- */

static void cmd_status(uint8_t argc, char *argv[])
{
    OS_ERR         err;
    app_status_t   st;
    power_window_t w;
    uint32_t       s = TICKS_TO_MS(OSTimeGet(&err)) / 1000U;

    (void)argc;
    (void)argv;
    App_GetStatus(&st);
    power_window(&w);

    outf("Encendido hace %lu h %lu min %lu s (arranque #%lu desde que se energizo)\r\n",
         (unsigned long)(s / 3600U), (unsigned long)((s / 60U) % 60U), (unsigned long)(s % 60U),
         (unsigned long)bb_info()->boot);
    outf("Modo: %s%s%s\r\n", st.demo ? "DEMO" : (st.resting ? "REPOSO" : "normal"),
         st.admin ? ", administrador en el equipo" : "", logged_in ? ", sesion admin en la consola" : "");
    out("Ocupacion:");
    for(uint8_t f = 0; f < 3U; f++)
    {
        outf("  piso %u: %u/4%s", (unsigned)(f + 1U), (unsigned)st.occupancy[f], (st.occupancy[f] >= 4U) ? " LLENO" : "");
    }
    outf("\r\nUsuarios: %u + administrador. PIN: PBKDF2-HMAC-SHA256, %u iteraciones, motor %s\r\n",
         (unsigned)st.users, (unsigned)st.kdf_iter, (sha256_engine() == SHA_ENGINE_MMCAU) ? "MMCAU" : "software");
    outf("Matriz: brillo %u/8, colores %u\r\n", (unsigned)st.brightness, (unsigned)st.color_mode);
    out("CPU (ultimo segundo): carga ");
    print_pct(w.load);
    out(" %, despierta ");
    print_pct(w.awake);
    outf(" %%, WFI %s; carga maxima ", power_wfi_enabled() ? "si" : "no");
    print_pct(power_cpu_load_max());
    out(" %\r\n");
}

/* ---- arranque -------------------------------------------------------------- */

static void reset_cause_line(uint8_t srs0, uint8_t srs1)
{
    static const struct { uint8_t reg; uint8_t mask; const char *text; } causes[] = {
        { 0U, RCM_SRS0_POR_MASK,     "encendido (POR)" },
        { 0U, RCM_SRS0_PIN_MASK,     "boton de reset (pin RESET)" },
        { 0U, RCM_SRS0_WDOG_MASK,    "WATCHDOG" },
        { 0U, RCM_SRS0_LOL_MASK,     "PLL desenganchado (LOL)" },
        { 0U, RCM_SRS0_LOC_MASK,     "perdida de reloj (LOC)" },
        { 0U, RCM_SRS0_LVD_MASK,     "baja tension (LVD)" },
        { 0U, RCM_SRS0_WAKEUP_MASK,  "despertar de LLS/VLLS" },
        { 1U, RCM_SRS1_SW_MASK,      "software (SYSRESETREQ)" },
        { 1U, RCM_SRS1_LOCKUP_MASK,  "LOCKUP del nucleo (falla dentro de una falla)" },
        { 1U, RCM_SRS1_MDM_AP_MASK,  "debugger (MDM-AP)" },
        { 1U, RCM_SRS1_JTAG_MASK,    "JTAG" },
        { 1U, RCM_SRS1_EZPT_MASK,    "EzPort" },
        { 1U, RCM_SRS1_SACKERR_MASK, "stop sin acknowledge" },
    };
    bool any = false;

    outf("  causa del reset     (RCM_SRS0 = 0x%02x, SRS1 = 0x%02x):", (unsigned)srs0, (unsigned)srs1);
    for(uint8_t i = 0; i < (uint8_t)(sizeof(causes) / sizeof(causes[0])); i++)
    {
        uint8_t v = (causes[i].reg == 0U) ? srs0 : srs1;

        if((v & causes[i].mask) != 0U)
        {
            outf(" %s", causes[i].text);
            any = true;
        }
    }
    out(any ? "\r\n" : " ?\r\n");
}

static void post_line(const char *name, post_status_t st)
{
    static const char * const text[] = { "--  ", "OK  ", "FALLA", "AVISO" };

    outf("  %-9s %-5s ", name, text[(st <= POST_WARN) ? st : 0U]);
}

static void cmd_boot(uint8_t argc, char *argv[])
{
    const bb_info_t     *bb = bb_info();
    const post_result_t *p  = post_result();

    (void)argc;
    (void)argv;

    outf("Arranque #%lu desde el encendido\r\n", (unsigned long)bb->boot);
    reset_cause_line(bb->srs0, bb->srs1);

    if(bb_was_manual())
    {
        out("  explicacion         reinicio pedido desde la consola ('reset')\r\n");
    } else if((bb->fault != (const bb_record_t *)0) && (bb->fault->boot + 1U == bb->boot))
    {
        if(bb->fault->type == (uint8_t)BB_TASK_HUNG)
        {
            outf("  explicacion         el supervisor vio que la tarea %s dejo de responder; "
                 "el watchdog reinicio el MCU\r\n", bb->fault->task);
        } else
        {
            outf("  explicacion         %s en el arranque anterior: el handler guardo los registros "
                 "y reinicio el MCU ('caja')\r\n", bb_type_name(bb->fault->type));
        }
    } else if((bb->srs0 & RCM_SRS0_WDOG_MASK) != 0U)
    {
        out("  explicacion         nadie refresco el watchdog (ni el supervisor pudo correr)\r\n");
    } else
    {
        /* normal */
    }
    if(bb->crumb != (const bb_record_t *)0)
    {
        const bb_record_t *c = bb->crumb;

        if(c->exc != 0U)
        {
            outf("  miga del watchdog   la CPU estaba dentro de la ISR %u (%s), PC = 0x%08lx\r\n",
                 (unsigned)c->exc, exc_name(c->exc), (unsigned long)c->r[6]);
        } else
        {
            outf("  miga del watchdog   la CPU estaba en la tarea %s (prio %u), PC = 0x%08lx, LR = 0x%08lx\r\n",
                 c->task, (unsigned)c->task_prio, (unsigned long)c->r[6], (unsigned long)c->r[5]);
        }
    }
    outf("  resets anormales    watchdog %lu, fallas de CPU %lu, tareas colgadas %lu (desde el encendido)\r\n",
         (unsigned long)bb->wdog_resets, (unsigned long)bb->fault_resets, (unsigned long)bb->hung_resets);
    if(!bb->noinit_ok)
    {
        out("  AVISO: la caja negra no esta en la seccion .noinit (revisar el linker script)\r\n");
    }

    outf("Autodiagnostico (POST) en %lu ms:\r\n", (unsigned long)(p->total_us / 1000U));

    post_line("RAM", p->ram);
    if(p->ram == POST_FAIL)
    {
        outf("en 0x%08lx: escrito 0x%08lx, leido 0x%08lx\r\n", (unsigned long)p->ram_fail_addr,
             (unsigned long)p->ram_fail_expected, (unsigned long)p->ram_fail_read);
    } else
    {
        outf("%lu bytes, March C- con dos fondos, sin destruir el contenido, %lu ms\r\n",
             (unsigned long)p->ram_bytes, (unsigned long)(p->ram_us / 1000U));
    }

    post_line("FLASH", p->flash);
    outf("CRC-32 0x%08lx de %lu bytes con %s, %lu us\r\n", (unsigned long)p->flash_crc,
         (unsigned long)p->flash_bytes, p->flash_hw ? "el modulo CRC" : "software", (unsigned long)p->flash_us);
    if(!p->flash_sealed)
    {
        out("                    imagen sin sellar: correr tools/seal_image.py sobre el .axf\r\n");
    } else if(p->flash == POST_FAIL)
    {
        outf("                    esperado 0x%08lx: la flash no es la que se grabo\r\n", (unsigned long)p->flash_expected);
    }

    post_line("RELOJ", p->clock);
    outf("nucleo %lu.%03lu MHz si el LPO fuera exacto; LPO %lu.%01lu Hz si el nucleo lo fuera\r\n",
         (unsigned long)(p->core_khz / 1000U), (unsigned long)(p->core_khz % 1000U),
         (unsigned long)(p->lpo_mhz / 1000U), (unsigned long)((p->lpo_mhz % 1000U) / 100U));

    post_line("WATCHDOG", p->wdog);
    out((p->wdog == POST_NOT_RUN) ? "se prueba solo al encender (POR)\r\n" :
        ((p->wdog == POST_PASS) ? "el WDOG reinicio el MCU en la prueba del encendido\r\n" :
                                  "el WDOG NO reinicio el MCU en la prueba\r\n"));

    post_line("CRIPTO", p->crypto);
    outf("SHA-256 software %s, MMCAU %s, PBKDF2 %s (vectores FIPS 180-4 / RFC)\r\n",
         p->sha_sw ? "OK" : "FALLA", p->sha_mmcau ? "OK" : "FALLA (se usa software)", p->pbkdf2 ? "OK" : "FALLA");

    post_line("RNG", p->rng);
    out("RNGA: palabras sin error ni repeticion\r\n");

    post_line("CRC", p->crc);
    out("modulo CRC: CRC-32(\"123456789\") = 0xCBF43926\r\n");
}

/* ---- caja ------------------------------------------------------------------ */

static void decode_cfsr(uint32_t cfsr, uint32_t hfsr)
{
    static const struct { uint32_t mask; const char *text; } bits[] = {
        { SCB_CFSR_IACCVIOL_Msk,    "IACCVIOL: ejecucion en una region prohibida" },
        { SCB_CFSR_DACCVIOL_Msk,    "DACCVIOL: acceso a datos prohibido" },
        { SCB_CFSR_MUNSTKERR_Msk,   "MUNSTKERR: error al desapilar" },
        { SCB_CFSR_MSTKERR_Msk,     "MSTKERR: error al apilar (pila desbordada?)" },
        { SCB_CFSR_IBUSERR_Msk,     "IBUSERR: error de bus al buscar una instruccion" },
        { SCB_CFSR_PRECISERR_Msk,   "PRECISERR: error de bus preciso (BFAR = direccion)" },
        { SCB_CFSR_IMPRECISERR_Msk, "IMPRECISERR: error de bus impreciso (escritura)" },
        { SCB_CFSR_UNSTKERR_Msk,    "UNSTKERR: error de bus al desapilar" },
        { SCB_CFSR_STKERR_Msk,      "STKERR: error de bus al apilar" },
        { SCB_CFSR_UNDEFINSTR_Msk,  "UNDEFINSTR: instruccion indefinida" },
        { SCB_CFSR_INVSTATE_Msk,    "INVSTATE: salto a una direccion par (puntero a funcion nulo?)" },
        { SCB_CFSR_INVPC_Msk,       "INVPC: EXC_RETURN invalido" },
        { SCB_CFSR_NOCP_Msk,        "NOCP: FPU deshabilitada" },
        { SCB_CFSR_UNALIGNED_Msk,   "UNALIGNED: acceso desalineado" },
        { SCB_CFSR_DIVBYZERO_Msk,   "DIVBYZERO: division por cero" },
    };

    for(uint8_t i = 0; i < (uint8_t)(sizeof(bits) / sizeof(bits[0])); i++)
    {
        if((cfsr & bits[i].mask) != 0U)
        {
            outf("               -> %s\r\n", bits[i].text);
        }
    }
    if((hfsr & SCB_HFSR_FORCED_Msk) != 0U)
    {
        out("               -> HFSR.FORCED: una falla configurable escalo a HardFault\r\n");
    }
    if((hfsr & SCB_HFSR_VECTTBL_Msk) != 0U)
    {
        out("               -> HFSR.VECTTBL: error al leer la tabla de vectores\r\n");
    }
}

static void record_report(const bb_record_t *r)
{
    static const char * const pend_on[] = { "nada", "event flags", "cola de la tarea", "varios objetos",
                                            "mutex", "cola", "semaforo", "semaforo de la tarea" };

    outf("%s en el arranque #%lu, t = %lu.%03lu s desde ese arranque\r\n", bb_type_name(r->type),
         (unsigned long)r->boot, (unsigned long)(r->tick / 1000U), (unsigned long)(r->tick % 1000U));

    if(r->type == (uint8_t)BB_TASK_HUNG)
    {
        outf("  tarea %s (prio %u) sin avisar al supervisor durante %lu ms\r\n", r->task,
             (unsigned)r->task_prio, (unsigned long)r->age_ms);
        if(r->task_state == 0U)
        {
            out("  estado: LISTA para correr pero sin avisar: lazo infinito (nunca se bloquea)\r\n");
        } else if((r->pend_on != 0U) && (r->pend_on < (uint8_t)(sizeof(pend_on) / sizeof(pend_on[0]))))
        {
            outf("  estado: BLOQUEADA esperando %s \"%s\" (nadie lo libera: deadlock?)\r\n",
                 pend_on[r->pend_on], r->object);
        } else
        {
            outf("  estado de la tarea: %u\r\n", (unsigned)r->task_state);
        }
        return;
    }

    outf("  en: %s", (r->exc == 0U) ? "tarea " : "ISR ");
    if(r->exc == 0U)
    {
        outf("%s (prio %u)\r\n", r->task, (unsigned)r->task_prio);
    } else
    {
        outf("%u (%s), interrumpiendo a la tarea %s\r\n", (unsigned)r->exc, exc_name(r->exc), r->task);
    }
    if(r->frame_ok)
    {
        outf("  PC   0x%08lx   LR   0x%08lx   xPSR 0x%08lx   SP 0x%08lx\r\n", (unsigned long)r->r[6],
             (unsigned long)r->r[5], (unsigned long)r->r[7], (unsigned long)r->sp);
        if(r->type != (uint8_t)BB_WDOG_IRQ)     /* the breadcrumb keeps only PC, LR and xPSR (5 us) */
        {
            outf("  R0   0x%08lx   R1   0x%08lx   R2   0x%08lx   R3 0x%08lx   R12 0x%08lx\r\n",
                 (unsigned long)r->r[0], (unsigned long)r->r[1], (unsigned long)r->r[2],
                 (unsigned long)r->r[3], (unsigned long)r->r[4]);
            out("  pila:");
            for(uint8_t i = 0; i < 8U; i++)
            {
                outf(" %08lx", (unsigned long)r->stack[i]);
            }
            out("\r\n");
        }
        outf("  (linea de codigo: arm-none-eabi-addr2line -e <proyecto>.axf 0x%08lx 0x%08lx)\r\n",
             (unsigned long)r->r[6], (unsigned long)r->r[5]);
    } else
    {
        outf("  el marco de la excepcion no es valido (pila corrupta), SP = 0x%08lx\r\n", (unsigned long)r->sp);
    }
    outf("  EXC_RETURN 0x%08lx (%s, %s)\r\n", (unsigned long)r->exc_return,
         ((r->exc_return & 4U) != 0U) ? "pila PSP de una tarea" : "pila MSP",
         ((r->exc_return & 0x10U) != 0U) ? "sin FPU" : "con registros de la FPU");
    if(r->type != (uint8_t)BB_WDOG_IRQ)
    {
        outf("  CFSR 0x%08lx  HFSR 0x%08lx  MMFAR 0x%08lx  BFAR 0x%08lx\r\n", (unsigned long)r->cfsr,
             (unsigned long)r->hfsr, (unsigned long)r->mmfar, (unsigned long)r->bfar);
        decode_cfsr(r->cfsr, r->hfsr);
    }
}

static void cmd_blackbox(uint8_t argc, char *argv[])
{
    const bb_info_t *bb = bb_info();

    if((argc > 1U) && (strcmp(argv[1], "borrar") == 0))
    {
        bb_clear();
        out("Caja negra borrada.\r\n");
        return;
    }

    out("Caja negra (RAM .noinit: sobrevive a todo reset salvo un corte de energia)\r\n");
    if(bb->fault == (const bb_record_t *)0)
    {
        out("Ultima falla: ninguna registrada.\r\n");
    } else
    {
        out("Ultima falla: ");
        record_report(bb->fault);
    }
    if(bb->crumb != (const bb_record_t *)0)
    {
        out("Miga del watchdog (interrupcion previa al reset): ");
        record_report(bb->crumb);
    }
}

/* ---- tareas / isr ---------------------------------------------------------- */

static const char *task_state_name(OS_STATE s)
{
    switch(s)
    {
        case OS_TASK_STATE_RDY:          return "lista";
        case OS_TASK_STATE_DLY:          return "demorada";
        case OS_TASK_STATE_PEND:         return "esperando";
        case OS_TASK_STATE_PEND_TIMEOUT: return "esperando+t";
        case OS_TASK_STATE_SUSPENDED:    return "suspendida";
        case OS_TASK_STATE_DEL:          return "borrada";
        default:                         return "otro";
    }
}

static void cmd_tasks(uint8_t argc, char *argv[])
{
    power_window_t w;

    (void)argc;
    (void)argv;
    power_window(&w);

    out("Tarea      prio  estado        CPU %   pila usada / total   cambios de contexto\r\n");
    for(uint8_t id = 1U; id < TRACE_MAX_TASKS; id++)
    {
        OS_TCB *tcb = trace_task_tcb(id);

        if(tcb == (OS_TCB *)0)
        {
            continue;
        }
        if(tcb->TaskState == OS_TASK_STATE_DEL)
        {
            outf("%-9s  (borrada al terminar el arranque)\r\n", trace_task_label(id));
            continue;
        }
        outf("%-9s  %3u   %-11s  ", trace_task_label(id), (unsigned)tcb->Prio, task_state_name(tcb->TaskState));
        print_pct(w.task[id]);
        outf("   %5lu / %5lu bytes     %lu\r\n", (unsigned long)(tcb->StkUsed * sizeof(CPU_STK)),
             (unsigned long)(tcb->StkSize * sizeof(CPU_STK)), (unsigned long)tcb->CtxSwCtr);
    }
    out("ISRs           ");
    print_pct(w.isr);
    out(" %   (sin el SysTick, que es del port)\r\nCPU durmiendo  ");
    print_pct((uint16_t)(10000U - w.awake));
    outf(" %%   despertares %lu/s, cambios de contexto %lu/s, ventana %lu ms\r\n",
         (unsigned long)w.wakeups_per_s, (unsigned long)w.switches_per_s, (unsigned long)w.window_ms);
    out("(pila: medida por la tarea de estadistica del OS; Idle 'CPU %' incluye el tiempo dormida)\r\n");
}

static void cmd_isr(uint8_t argc, char *argv[])
{
    trace_totals_t t;

    (void)argc;
    (void)argv;
    trace_totals(&t);

    out("Excepcion  nombre          cantidad     prom. us   max. us   CPU % desde el arranque\r\n");
    for(uint8_t exc = 0; exc < TRACE_EXC_SLOTS; exc++)
    {
        trace_isr_stat_t s;

        trace_isr_stat(exc, &s);
        if(s.count == 0U)
        {
            continue;
        }
        uint32_t avg = ts_to_us((uint32_t)(s.total / s.count));
        uint16_t pct = (t.time != 0U) ? (uint16_t)((s.total * 10000U) / t.time) : 0U;

        outf("  %3u      %-14s %9lu    %7lu   %7lu      ", (unsigned)exc, exc_name(exc), (unsigned long)s.count,
             (unsigned long)avg, (unsigned long)ts_to_us(s.max));
        print_pct(pct);
        out("\r\n");
    }
    out("SysTick (15) y PendSV (14) son del port de uC/OS-III y no estan instrumentadas.\r\n");
}

/* ---- traza ----------------------------------------------------------------- */

static void cmd_trace(uint8_t argc, char *argv[])
{
    OS_ERR            err;
    uint32_t          ms = 200U;
    uint32_t          flags = 0U;
    const trace_ev_t *ev;
    uint32_t          n;

    for(uint8_t i = 1U; i < argc; i++)
    {
        if(strcmp(argv[i], "tarjeta") == 0)
        {
            flags |= TRACE_F_ON_CARD;
        } else if(strcmp(argv[i], "pin") == 0)
        {
            flags |= TRACE_F_ON_PIN;
        } else if(strcmp(argv[i], "lite") == 0)
        {
            flags |= TRACE_F_LITE;
        } else if((argv[i][0] >= '0') && (argv[i][0] <= '9'))
        {
            ms = 0U;
            for(char *p = argv[i]; (*p >= '0') && (*p <= '9'); p++)
            {
                ms = (ms * 10U) + (uint32_t)(*p - '0');
            }
        } else
        {
            out("Uso: traza [ms] [tarjeta|pin] [lite]\r\n");
            return;
        }
    }

    if(!trace_start(ms, flags))
    {
        out("Ya hay una traza en curso.\r\n");
        return;
    }
    if((flags & (TRACE_F_ON_CARD | TRACE_F_ON_PIN)) != 0U)
    {
        outf("Traza armada: comienza %s y dura %lu ms (Ctrl-C cancela).\r\n",
             ((flags & TRACE_F_ON_CARD) != 0U) ? "al pasar una tarjeta" : "al verificar un PIN", (unsigned long)ms);
    } else
    {
        outf("Grabando %lu ms...\r\n", (unsigned long)ms);
    }

    while((trace_state() == TRACE_RUNNING) || (trace_state() == TRACE_ARMED))
    {
        OSTimeDly(MS_TO_TICKS(20U), OS_OPT_TIME_DLY, &err);
        if(check_cancel())
        {
            trace_stop();
            break;
        }
    }

    n = trace_events(&ev);
    if(n == 0U)
    {
        out("Traza cancelada.\r\n");
        trace_release();
        return;
    }

    /* Header: what the Gantt script needs to name the rows */
    out("-----BEGIN TPF TRACE-----\r\n");
    outf("hz %lu\r\nflags %lu\r\n", (unsigned long)ts_hz(), (unsigned long)trace_flags());
    out("tasks");
    for(uint8_t id = 1U; id < TRACE_MAX_TASKS; id++)
    {
        if(trace_task_tcb(id) != (OS_TCB *)0)
        {
            outf(" %u=%s", (unsigned)id, trace_task_label(id));
        }
    }
    out("\r\nirqs");
    for(uint8_t i = 0; i < (uint8_t)(sizeof(exc_names) / sizeof(exc_names[0])); i++)
    {
        outf(" %u=%s", (unsigned)exc_names[i].exc, exc_names[i].name);
    }
    out("\r\nmarks 1=pasada 2=tarjeta_leida 3=PIN_inicio 4=PIN_fin 5=acceso 6=rechazo 7=disparo\r\n");
    outf("events %lu\r\n", (unsigned long)n);

    for(uint32_t i = 0; i < n; i++)
    {
        outf("%08lx%02x%02x%04x\r\n", (unsigned long)ev[i].ts, (unsigned)ev[i].type, (unsigned)ev[i].id,
             (unsigned)ev[i].arg);
        if(((i & 63U) == 63U) && check_cancel())
        {
            out("(volcado cancelado)\r\n");
            break;
        }
    }
    out("-----END TPF TRACE-----\r\n");
    trace_release();
}

/* ---- energia --------------------------------------------------------------- */

static void cmd_power(uint8_t argc, char *argv[])
{
    power_window_t w;
    app_status_t   st;

    if((argc >= 3U) && (strcmp(argv[1], "wfi") == 0))
    {
        power_wfi(strcmp(argv[2], "on") == 0);
        outf("WFI en la tarea idle: %s\r\n", power_wfi_enabled() ? "si" : "no");
        return;
    }

    power_window(&w);
    App_GetStatus(&st);
    outf("WFI en la tarea idle: %s\r\n", power_wfi_enabled() ?
         "si (modo WAIT: se detiene el reloj del nucleo, los perifericos siguen)" :
         "no (la tarea idle da vueltas: el nucleo nunca duerme)");
    out("Ultimo segundo: carga ");
    print_pct_np(w.load);
    out(" % (maxima ");
    print_pct_np(power_cpu_load_max());
    out(" %), de eso en interrupciones ");
    print_pct_np(w.isr);
    out(" %\r\n                nucleo despierto ");
    print_pct_np(w.awake);
    outf(" %%, %lu despertares/s, %lu cambios de contexto/s\r\n", (unsigned long)w.wakeups_per_s,
         (unsigned long)w.switches_per_s);
    outf("Modo reposo: %s (display apagado y matriz al minimo tras 1 min sin uso, o SW3)\r\n",
         st.resting ? "SI" : "no");
}

/* ---- flash ------------------------------------------------------------------ */

static void cmd_flash(uint8_t argc, char *argv[])
{
    db_info_t     db;
    occlog_info_t log;
    flash_stats_t fs;
    app_status_t  st;

    (void)argc;
    (void)argv;
    storage_get_info(&db);
    occlog_get_info(&log);
    flash_GetStats(&fs);
    App_GetStatus(&st);

    outf("Base de usuarios v5 (PIN como hash): copia %c, guardado #%u; al arrancar se encontro la version %u\r\n",
         db.copy, (unsigned)db.seq, (unsigned)db.found_version);
    outf("  %u usuarios + admin, PBKDF2 %u iteraciones, %lu guardados y %lu sectores con PIN en claro borrados\r\n",
         (unsigned)st.users, (unsigned)st.kdf_iter, (unsigned long)db.saves, (unsigned long)db.scrubbed);
    if(log.sector == 0xFFU)
    {
        out("Log de ocupacion: vacio\r\n");
    } else
    {
        outf("Log de ocupacion: sector %u (secuencia %u), proxima frase %u de 512\r\n", (unsigned)log.sector,
             (unsigned)log.seq, (unsigned)log.next_phrase);
    }
    outf("  desde el arranque: %lu registros, %lu rotaciones de sector\r\n", (unsigned long)log.appended,
         (unsigned long)log.rotations);
    outf("FTFE desde el arranque: %lu borrados de sector, %lu frases programadas, %lu errores\r\n",
         (unsigned long)fs.erases, (unsigned long)fs.programs, (unsigned long)fs.errors);
    out("(desgaste: cada sector soporta >= 10 000 borrados; el log borra 1 sector cada 511 cambios)\r\n");
}

/* ---- cripto ----------------------------------------------------------------- */

static void cmd_crypto(uint8_t argc, char *argv[])
{
    const post_result_t *p = post_result();
    app_status_t st;

    App_GetStatus(&st);
    outf("SHA-256: motor %s. Autotest: software %s, MMCAU %s; PBKDF2 %s. MMCAU CASR = 0x%08lx\r\n",
         (sha256_engine() == SHA_ENGINE_MMCAU) ? "MMCAU" : "software", p->sha_sw ? "OK" : "FALLA",
         p->sha_mmcau ? "OK" : "FALLA", p->pbkdf2 ? "OK" : "FALLA", (unsigned long)sha256_mmcau_casr());
    outf("PIN: PBKDF2-HMAC-SHA256(PIN, sal de 16 bytes del RNGA || ID), %u iteraciones, 16 bytes\r\n",
         (unsigned)st.kdf_iter);

    if((argc < 2U) || (strcmp(argv[1], "bench") != 0))
    {
        out("'cripto bench' mide SHA-256 y PBKDF2 con cada motor.\r\n");
        return;
    }

    {
        static uint8_t data[1024];
        static const uint8_t pin[5] = { 1U, 2U, 3U, 4U, 5U };
        static const uint8_t id[8] = { 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U };
        uint8_t salt[PIN_SALT_SIZE];
        uint8_t digest[SHA256_DIGEST_SIZE];
        uint8_t hash[PIN_HASH_SIZE];
        sha_engine_t prev = sha256_engine();

        for(uint32_t i = 0; i < sizeof(data); i++)
        {
            data[i] = (uint8_t)i;
        }
        memset(salt, 0x5A, sizeof(salt));

        for(uint8_t e = 0; e < 2U; e++)
        {
            sha_engine_t want = (e == 0U) ? SHA_ENGINE_SW : SHA_ENGINE_MMCAU;

            if(sha256_set_engine(want) != want)
            {
                out("MMCAU: no disponible (fallo su autotest)\r\n");
                continue;
            }
            check_cancel();
            uint32_t t0 = ts_now();
            for(uint32_t r = 0; r < 4U; r++)
            {
                sha256(data, sizeof(data), digest);
            }
            uint32_t us_sha = ts_to_us(ts_now() - t0);
            check_cancel();
            t0 = ts_now();
            pin_hash(pin, 5U, id, salt, st.kdf_iter, hash);
            uint32_t us_kdf = ts_to_us(ts_now() - t0);
            check_cancel();

            /* 4 KB, core at 100 MHz: cycles per byte = us * 100 / 4096 */
            outf("%-8s SHA-256 de 4 KB: %lu us (%lu ciclos/byte); un PIN con %u iteraciones: %lu.%03lu ms\r\n",
                 (want == SHA_ENGINE_SW) ? "software" : "MMCAU", (unsigned long)us_sha,
                 (unsigned long)((us_sha * (SystemCoreClock / 1000000U)) / 4096U), (unsigned)st.kdf_iter,
                 (unsigned long)(us_kdf / 1000U), (unsigned long)(us_kdf % 1000U));
        }
        (void)sha256_set_engine(prev);
    }
}

/* ---- usuarios -------------------------------------------------------------- */

static void cmd_users(uint8_t argc, char *argv[])
{
    app_status_t st;

    (void)argc;
    (void)argv;
    App_GetStatus(&st);
    if(st.demo)
    {
        out("(modo demo: se listan los usuarios de la demo)\r\n");
    }
    out(" #  ID        piso  adentro  bloq.  sal (primeros 8 de 16 bytes)  hash (primeros 8 de 16)\r\n");
    for(uint8_t i = 0; i <= st.users; i++)
    {
        app_user_t u;

        if(!App_GetUser(i, &u))
        {
            break;
        }
        outf("%2u  ", (unsigned)i);
        print_id(u.id);
        if(u.floor == 0U)
        {
            out("  admin      -       -    ");
        } else
        {
            outf("   %u       %s      %s   ", (unsigned)u.floor, u.inside ? "si" : "no", u.blocked ? "si" : "no");
        }
        print_hex(u.salt, 8U);
        out("              ");
        print_hex(u.hash, 8U);
        out("\r\n");
    }
    out("El PIN no esta guardado en ningun lado: solo su hash con sal.\r\n");
}

/* ---- demo / reposo / eventos ------------------------------------------------ */

static void cmd_demo(uint8_t argc, char *argv[])
{
    (void)argc;
    (void)argv;
    out(App_Request(APP_REQ_DEMO) ? "Pedido enviado (SW2 hace lo mismo).\r\n" : "Cola llena.\r\n");
}

static void cmd_rest(uint8_t argc, char *argv[])
{
    (void)argc;
    (void)argv;
    out(App_Request(APP_REQ_REST) ? "Pedido enviado (SW3 hace lo mismo).\r\n" : "Cola llena.\r\n");
}

static void cmd_events(uint8_t argc, char *argv[])
{
    if(argc >= 2U)
    {
        events_on = (strcmp(argv[1], "off") != 0);
    }
    outf("Eventos en vivo: %s (perdidos por cola llena: %lu)\r\n", events_on ? "on" : "off",
         (unsigned long)dropped_events);
}

/* ---- login ------------------------------------------------------------------ */

static void cmd_login(uint8_t argc, char *argv[])
{
    OS_ERR err;

    (void)argc;
    (void)argv;
    if((int32_t)(lock_until - OSTimeGet(&err)) > 0)
    {
        outf("Login bloqueado por %lu s mas.\r\n",
             (unsigned long)(TICKS_TO_MS((OS_TICK)(lock_until - OSTimeGet(&err))) / 1000U));
        return;
    }
    out("PIN del administrador (no se muestra, Enter para terminar)\r\n");
    pin_mode = true;
}

static void cmd_logout(uint8_t argc, char *argv[])
{
    (void)argc;
    (void)argv;
    logged_in = false;
    out("Sesion cerrada.\r\n");
}

/* ---- falla / reset ----------------------------------------------------------- */

static void cmd_fault(uint8_t argc, char *argv[])
{
    OS_ERR       err;
    fault_kind_t kind = (argc >= 2U) ? fault_parse(argv[1]) : FAULT_NONE;

    if(kind == FAULT_NONE)
    {
        out("Uso: falla colgar|bloquear|isr|bus|div0|nulo|udf\r\n"
            "  colgar   App en un lazo infinito: el supervisor la detecta, el watchdog reinicia\r\n"
            "  bloquear Vis espera un semaforo para siempre (deadlock): el supervisor lo nombra\r\n"
            "  isr      una ISR que no termina: ni el supervisor corre, solo el watchdog (miga)\r\n"
            "  bus      lectura de un periferico sin clock (ADC1): BusFault\r\n"
            "  div0     division entera por cero con DIV_0_TRP: UsageFault\r\n"
            "  nulo     llamada a un puntero a funcion NULL: UsageFault INVSTATE\r\n"
            "  udf      instruccion indefinida: UsageFault\r\n");
        return;
    }

    outf("Inyectando la falla '%s'. Despues del reinicio: 'arranque' y 'caja'.\r\n", fault_name(kind));
    (void)UART_flush(CONSOLE_UART, MS_TO_TICKS(200U));
    OSTimeDly(MS_TO_TICKS(20U), OS_OPT_TIME_DLY, &err);

    switch(kind)
    {
        case FAULT_HANG:
            (void)App_Request(APP_REQ_HANG);
            break;
        case FAULT_BLOCK:
            (void)Vis_Post(VIS_EV_FAULT, 0U);
            break;
        default:
            fault_now(kind);                /* in this task: does not return */
            break;
    }
}

static void cmd_reset(uint8_t argc, char *argv[])
{
    (void)argc;
    (void)argv;
    out("Reiniciando...\r\n");
    (void)UART_flush(CONSOLE_UART, MS_TO_TICKS(200U));
    bb_reset();
}
