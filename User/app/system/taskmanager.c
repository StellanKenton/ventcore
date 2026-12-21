/************************************************************************************
* @file     : taskmanager.c
* @brief    : Project task wiring.
* @details  : Creates the six project worker tasks.
* @author   :
* @date     :
* @version  :
* @copyright: Copyright (c) 2050
***********************************************************************************/
#include "taskmanager.h"

#include <stddef.h>

#include "blower_vcm.h"
#include "breathscheduler.h"
#include "databus.h"
#include "log.h"
#include "monitordata.h"
#include "monitorengine.h"
#include "phasecontroller.h"
#include "physalarmmanager.h"
#include "techalarmmanager.h"
#include "rtos.h"
#include "sfm3119.h"
#include "actuatorcontroller.h"
#include "apneaengine.h"
#include "cycleengine.h"
#include "triggerengine.h"
#include "venttest.h"
#include "ProtoclOfMcm.h"
#include "uart.h"
#include "upgrade.h"

static const char *const gTaskManagerTag = "taskManager";
static bool gWorkerTasksCreated = false;
static repRtosTaskHandle gDefaultTaskHandle = NULL;
static repRtosTaskHandle gVentTaskHandle = NULL;
static repRtosTaskHandle gSensorTaskHandle = NULL;
static repRtosTaskHandle gSysTaskHandle = NULL;
static repRtosTaskHandle gAlarmTaskHandle = NULL;
static repRtosTaskHandle gCommTaskHandle = NULL;

static void defaultTask(void *argument);
static void ventTask(void *argument);
static void sensorTask(void *argument);
static void sysTask(void *argument);
static void alarmTask(void *argument);
static void commTask(void *argument);
static int8_t taskManagerCreateTask(const stRepRtosTaskConfig *config);

static const stRepRtosTaskConfig gWorkerTaskConfigs[] = {
    {
        .name = "CommTask",
        .entry = commTask,
        .argument = NULL,
        .stackSize = COMM_TASK_STACK_SIZE,
        .priority = COMM_TASK_PRIORITY,
        .handle = &gCommTaskHandle,
    },
    {
        .name = "defaultTask",
        .entry = defaultTask,
        .argument = NULL,
        .stackSize = DEFAULT_TASK_STACK_SIZE,
        .priority = DEFAULT_TASK_PRIORITY,
        .handle = &gDefaultTaskHandle,
    },
    {
        .name = "VentTask",
        .entry = ventTask,
        .argument = NULL,
        .stackSize = VENT_TASK_STACK_SIZE,
        .priority = VENT_TASK_PRIORITY,
        .handle = &gVentTaskHandle,
    },
    {
        .name = "SensorTask",
        .entry = sensorTask,
        .argument = NULL,
        .stackSize = SENSOR_TASK_STACK_SIZE,
        .priority = SENSOR_TASK_PRIORITY,
        .handle = &gSensorTaskHandle,
    },
    {
        .name = "SysTask",
        .entry = sysTask,
        .argument = NULL,
        .stackSize = SYS_TASK_STACK_SIZE,
        .priority = SYS_TASK_PRIORITY,
        .handle = &gSysTaskHandle,
    },
    {
        .name = "AlarmTask",
        .entry = alarmTask,
        .argument = NULL,
        .stackSize = ALARM_TASK_STACK_SIZE,
        .priority = ALARM_TASK_PRIORITY,
        .handle = &gAlarmTaskHandle,
    },
};

static void defaultTask(void *argument)
{
    uint32_t lPreviousWakeMs = repRtosGetTickMs();

    (void)argument;

    for (;;) {
        (void)logProcess((uint16_t)DEFAULT_TASK_INTERVAL_MS);
        (void)repRtosTaskDelayUntilMs(&lPreviousWakeMs, DEFAULT_TASK_INTERVAL_MS);
    }
}

static void ventTask(void *argument)
{
    uint32_t lNowMs;
    bool lSynced = false;
    bool lWasSynced = false;

    (void)argument;
    breathSchedulerInit();
    phaseControllerInit();
    triggerEngineInit();
    cycleEngineInit();
    apneaEngineInit();
    monitorEngineInit();
    actuatorControllerInit();
    
    for (;;) {
        /* Wake on each completed sensor sample pair instead of a free-running period. */
        lSynced = repRtosTaskNotifyWaitMs(VENT_TASK_SYNC_TIMEOUT_MS) == REP_RTOS_STATUS_OK;
        if (lSynced != lWasSynced) {
            if (lSynced) {
                LOG_I(gTaskManagerTag, "VentTask synced to SensorTask");
            } else {
                LOG_W(gTaskManagerTag, "VentTask sensor sync timeout, running on %ums fallback",
                      (unsigned int)VENT_TASK_SYNC_TIMEOUT_MS);
            }
            lWasSynced = lSynced;
        }
        protocolApplyReceivedSettings();
        controlDataFilterProcess();
        controlDataCalibrationProcess();
        breathSchedulerProcess();
        lNowMs = repRtosGetTickMs();
        phaseControllerProcess(lNowMs);
        triggerEngineProcess(lNowMs);
        cycleEngineProcess(lNowMs);
        apneaEngineProcess(lNowMs);
        monitorEngineProcess(lNowMs);
        actuatorControllerProcess();
        monitorDataUpdate();
        ventTestTransientRecord();
    }
}

static void sensorTask(void *argument)
{
    uint32_t lPreviousWakeMs;
    uint32_t lNowMs;
    uint32_t lSampleCount = 0U;

    (void)argument;
    (void)sfm3119Init();
    if (blowerVcmInit() != BLOWER_VCM_STATUS_OK) {
        LOG_E(gTaskManagerTag, "blower VCM init failed");
    } else {
        LOG_I(gTaskManagerTag, "blower VCM ready");
    }
    lPreviousWakeMs = repRtosGetTickMs();

    for (;;) {
        lNowMs = repRtosGetTickMs();
        (void)blowerVcmProcess(lNowMs);
        (void)sfm3119Process();
        controlDataRawProcess();
        if (++lSampleCount >= VENT_TASK_SENSOR_SAMPLES) {
            lSampleCount = 0U;
            repRtosTaskNotify(gVentTaskHandle);
        }
        (void)blowerVcmProcess(repRtosGetTickMs());
        (void)repRtosTaskDelayUntilMs(&lPreviousWakeMs, SENSOR_TASK_INTERVAL_MS);
    }
}

static void sysTask(void *argument)
{
    uint32_t lPreviousWakeMs = repRtosGetTickMs();

    (void)argument;

    for (;;) {
        (void)repRtosTaskDelayUntilMs(&lPreviousWakeMs, SYS_TASK_INTERVAL_MS);
    }
}

/** Own the MCM UART and protocol queues, and the app side of the board upgrade; report heartbeat progress through RTT. */
static void commTask(void *argument) {
    uint32_t lPreviousWakeMs = repRtosGetTickMs();
    uint32_t lLastReportMs = lPreviousWakeMs;
    (void)argument;
    upgradeInit();
    ProtocolProcessInit(0U);
    uartInit();
    LOG_I(gTaskManagerTag, "CommTask ready: USART0 PA9/PA10 %lu 8N1", (unsigned long)UART_MCM_BAUDRATE);
    for (;;) {
        ProtocolProcessMain(0U);
        upgradeProcess(repRtosGetTickMs());
        uint32_t lNowMs = repRtosGetTickMs();
        if ((uint32_t)(lNowMs - lLastReportMs) >= COMM_TASK_REPORT_INTERVAL_MS) {
            stProtocolHeartbeatStats lStats;
            protocolHeartbeatStatsGet(&lStats);
            lLastReportMs = lNowMs;
        }
        (void)repRtosTaskDelayUntilMs(&lPreviousWakeMs, COMM_TASK_INTERVAL_MS);
    }
}

static void alarmTask(void *argument)
{
    uint32_t lPreviousWakeMs = repRtosGetTickMs();
    uint32_t lNowMs;

    (void)argument;
    physAlarmManagerInit();
    techAlarmManagerInit();

    for (;;) {
        lNowMs = repRtosGetTickMs();
        physAlarmManagerProcess(lNowMs);
        techAlarmManagerProcess(lNowMs);
        (void)repRtosTaskDelayUntilMs(&lPreviousWakeMs, ALARM_TASK_INTERVAL_MS);
    }
}

static int8_t taskManagerCreateTask(const stRepRtosTaskConfig *config)
{
    int8_t lStatus = repRtosTaskCreate(config);

    if (lStatus != REP_RTOS_STATUS_OK) {
        LOG_T(gTaskManagerTag,
              "task create failed name=%s priority=%lu stack=%lu status=%d",
              config->name,
              (unsigned long)config->priority,
              (unsigned long)config->stackSize,
              (int)lStatus);
    }

    return lStatus;
}

bool WorkerTasksRegister(void)
{
    uint32_t lIndex;
    bool lAllCreated = true;

    if (gWorkerTasksCreated) {
        return true;
    }

    for (lIndex = 0U; lIndex < (sizeof(gWorkerTaskConfigs) / sizeof(gWorkerTaskConfigs[0])); lIndex++) {
        if (taskManagerCreateTask(&gWorkerTaskConfigs[lIndex]) != REP_RTOS_STATUS_OK) {
            lAllCreated = false;
        }
    }

    if (!lAllCreated) {
        LOG_T(gTaskManagerTag, "worker task registration failed");
        return false;
    }

    gWorkerTasksCreated = true;
    LOG_I(gTaskManagerTag, "worker tasks ready");
    return true;
}

/**************************End of file********************************/
