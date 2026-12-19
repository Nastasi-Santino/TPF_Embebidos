/***************************************************************************//**
  @file     main.c
  @brief    TPF - Access control on uC/OS-III (Grupo 2)
  @details  Startup sequence (uC/OS-III manual, chapter 3 and section 5-6):
              main():      hw_Init()
                           bb_boot()      reset cause, black box, watchdog test
                                          at power-on (iteration 6)
                           ts_init(), post_run()  self-test (iteration 6)
                           OSInit() -> create TaskStart -> OSStart()
              TaskStart:   CPU_Init(), OS tick, statistic task calibration,
                           hooks (trace, sleep), drivers, the watchdog, and
                           the threads; then it deletes itself.

            Threads (lower number = higher priority):
              prio 1   OS tick task         (uC/OS-III)
              prio 2   TaskStart            (deleted after start-up)
              prio 2   Monitor              supervisor + watchdog (iteration 6)
              prio 3   App                  access control state machine (TP1)
              prio 4   Vis                  visualization (RGB LED and WS2812B matrix)
              prio 5   Console              UART console (iteration 6)
              prio 11  OS statistic + timer tasks
              prio 31  OS idle task         sleeps with WFI (iteration 6)

            Every peripheral interrupt is enabled only after OSStart(), so no
            ISR can call the kernel before it is running.
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "hardware.h"
#include <os.h>
#include <os_cfg_app.h>
#include "App.h"
#include "vis.h"
#include "debug_tp.h"
#include "blackbox.h"
#include "post.h"
#include "timestamp.h"
#include "trace.h"
#include "power.h"
#include "monitor.h"
#include "console.h"
#include "buttons.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/* Start-up task */
#define TASKSTART_PRIO          2u
#define TASKSTART_STK_SIZE      512u

/* Application thread (access control) */
#define TASKAPP_PRIO            3u
#define TASKAPP_STK_SIZE        1024u

/* Visualization thread */
#define TASKVIS_PRIO            4u
#define TASKVIS_STK_SIZE        512u

/* Iteration 6: supervisor (watchdog) and console */
#define TASKMON_PRIO            2u      /* above every supervised thread */
#define TASKMON_STK_SIZE        384u    /* 720 bytes worst case at -O0 (tools/stack_usage.py) */
#define TASKCON_PRIO            5u
#define TASKCON_STK_SIZE        768u

/* The stack checker warns when less than 10 % of a stack is left */
#define STK_LIMIT(size)         ((size) / 10u)

/* Every task saves the FPU context (hard-float ABI, see the port's OSTaskSwHook) */
#define TASK_OPT                (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR | OS_OPT_TASK_SAVE_FP)

/* Kernel services this project depends on */
#if (OS_CFG_Q_EN == 0u) || (OS_CFG_SEM_EN == 0u) || (OS_CFG_MUTEX_EN == 0u) || (OS_CFG_PEND_MULTI_EN == 0u)
#error "Enable OS_CFG_Q_EN, OS_CFG_SEM_EN, OS_CFG_MUTEX_EN and OS_CFG_PEND_MULTI_EN in os_cfg.h"
#endif
#if (OS_CFG_SEM_SET_EN == 0u) || (OS_CFG_TASK_DEL_EN == 0u)
#error "Enable OS_CFG_SEM_SET_EN and OS_CFG_TASK_DEL_EN in os_cfg.h"
#endif
#if (OS_CFG_ISR_POST_DEFERRED_EN > 0u)
#error "The drivers assume direct post from ISRs (OS_CFG_ISR_POST_DEFERRED_EN = 0)"
#endif

/* Every ISR runs on this stack (MSP) and five priority levels may nest:
 * worst case 1312 bytes with -O0 (see LEEME). The template value (128) is too small. */
#if (OS_CFG_ISR_STK_SIZE < 384u)
#error "Set OS_CFG_ISR_STK_SIZE to 512u in os_cfg_app.h (ISR stack, see LEEME)"
#endif

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void TaskStart(void *p_arg);
static void create_task(OS_TCB *tcb, CPU_CHAR *name, OS_TASK_PTR task,
                        OS_PRIO prio, CPU_STK *stk, CPU_STK_SIZE stk_size);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static OS_TCB  TaskStartTCB;
static CPU_STK TaskStartStk[TASKSTART_STK_SIZE];

static OS_TCB  TaskAppTCB;
static CPU_STK TaskAppStk[TASKAPP_STK_SIZE];

static OS_TCB  TaskVisTCB;
static CPU_STK TaskVisStk[TASKVIS_STK_SIZE];

static OS_TCB  TaskMonTCB;
static CPU_STK TaskMonStk[TASKMON_STK_SIZE];

static OS_TCB  TaskConTCB;
static CPU_STK TaskConStk[TASKCON_STK_SIZE];

/** true if a driver or a kernel object failed to initialize (check it in the debugger) */
static volatile bool init_error;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

int main(void)
{
    OS_ERR err;

    hw_Init();
    buttons_early_init();       /* PTA4 (SW3): GPIO instead of NMI */

    /* Iteration 6: why did we reset? (and the watchdog test after a power-on:
     * this call may reset the MCU once and come back) */
    bb_boot();
    bb_enable_fault_handlers();

    /* Iteration 6: power-on self-test, before anything uses the RAM */
    ts_init();
    post_run();

    OSInit(&err);

    create_task(&TaskStartTCB, (CPU_CHAR *)"Start", TaskStart,
                TASKSTART_PRIO, TaskStartStk, TASKSTART_STK_SIZE);

    OSStart(&err);

    /* Never reached */
    while(1)
    {
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static void TaskStart(void *p_arg)
{
    OS_ERR err;
    bool   ok;

    (void)p_arg;

    CPU_Init();                     /* CPU services and DWT time stamps (cpu_bsp.c) */

    /* The port requires the tick to start after OSStart() */
    OS_CPU_SysTickInit(SystemCoreClock / (CPU_INT32U)OSCfg_TickRate_Hz);

#if OS_CFG_STAT_TASK_EN > 0u
    /* Measures the idle counter with only this task created (takes 2/10 s) */
    OSStatTaskCPUUsageInit(&err);
#endif

#ifdef CPU_CFG_INT_DIS_MEAS_EN
    CPU_IntDisMeasMaxCurReset();
#endif

    debug_tp_INIT();

    /* Iteration 6: trace + CPU accounting (task switch and tick hooks), and
     * WFI in the idle task (after the statistic calibration above) */
    trace_init();
    (void)trace_register_task(&TaskStartTCB, "Start");
    power_init();
    power_wfi(true);

    /* Drivers and kernel objects (queues, semaphores, mutex). The console
     * first: the others may post events to it. */
    ok = Console_Init();
    ok = Vis_Init() && ok;
    ok = App_Init() && ok;
    ok = buttons_INIT() && ok;

    if(!ok)
    {
        init_error = true;
        (void)Vis_Post(VIS_EV_ERROR, 0U);
    }

    /* TP3 / TP4: high while each thread is running */
    (void)debug_tp_register_task(&TaskAppTCB, PIN_TP_APP);
    (void)debug_tp_register_task(&TaskVisTCB, PIN_TP_VIS);

    create_task(&TaskMonTCB, (CPU_CHAR *)"Monitor", Monitor_Task,
                TASKMON_PRIO, TaskMonStk, TASKMON_STK_SIZE);

    create_task(&TaskAppTCB, (CPU_CHAR *)"App", App_Task,
                TASKAPP_PRIO, TaskAppStk, TASKAPP_STK_SIZE);

    create_task(&TaskVisTCB, (CPU_CHAR *)"Vis", Vis_Task,
                TASKVIS_PRIO, TaskVisStk, TASKVIS_STK_SIZE);

    create_task(&TaskConTCB, (CPU_CHAR *)"Consola", Console_Task,
                TASKCON_PRIO, TaskConStk, TASKCON_STK_SIZE);

    /* Iteration 6: ids for the trace and supervision of the three threads */
    (void)trace_register_task(&TaskMonTCB, "Monitor");
    sup_register(SUP_APP, &TaskAppTCB, trace_register_task(&TaskAppTCB, "App"), SUP_DEADLINE_MS);
    sup_register(SUP_VIS, &TaskVisTCB, trace_register_task(&TaskVisTCB, "Vis"), SUP_DEADLINE_MS);
    sup_register(SUP_CONSOLE, &TaskConTCB, trace_register_task(&TaskConTCB, "Consola"), SUP_DEADLINE_MS);

    /* From here on, either the monitor refreshes the watchdog or the MCU resets */
    monitor_start_watchdog();

    /* Nothing else to do: free the CPU (the TCB and stack are not reused) */
    OSTaskDel((OS_TCB *)0, &err);
}

static void create_task(OS_TCB *tcb, CPU_CHAR *name, OS_TASK_PTR task,
                        OS_PRIO prio, CPU_STK *stk, CPU_STK_SIZE stk_size)
{
    OS_ERR err;

    OSTaskCreate(tcb,
                 name,
                 task,
                 (void *)0,
                 prio,
                 &stk[0],
                 STK_LIMIT(stk_size),
                 stk_size,
                 (OS_MSG_QTY)0u,            /* no task queue */
                 (OS_TICK)0u,               /* default round-robin quantum (not used) */
                 (void *)0,
                 TASK_OPT,
                 &err);

    if(err != OS_ERR_NONE)
    {
        init_error = true;
    }
}
