/************************************************************************************
* @file     : apneaengine.c
* @brief    : Spontaneous ventilation apnea and backup scheduler.
* @details  : Monitors patient-triggered breaths and requests PSV/PSV-ST backup breaths.
***********************************************************************************/
#include "apneaengine.h"

#include <string.h>

#include "breathscheduler.h"

static stApneaEngine gApneaEngine;

/** Reset apnea monitoring outside a supported spontaneous mode. */
static void apneaEngineIdleEnter(void)
{
    (void)memset(&gApneaEngine, 0, sizeof(gApneaEngine));
    gApneaEngine.state = APNEA_ENGINE_IDLE;
    gApneaEngine.mode = VENT_MD_IDLE;
    gApneaEngine.previousPhase = PHASE_IDLE;
}

void apneaEngineInit(void)
{
    apneaEngineIdleEnter();
}

eApneaEngineState apneaEngineStateGet(void)
{
    return gApneaEngine.state;
}

void apneaEnginePatientTriggerNotify(uint32_t nowMs) {
    gApneaEngine.state = APNEA_ENGINE_MONITORING;
    gApneaEngine.referenceMs = nowMs;
}

void apneaEngineProcess(uint32_t nowMs)
{
    stBreathPlan lPlan;
    ePhaseControllerState lPhase = phaseControllerStateGet();
    eVentMode lMode = breathSchedulerModeGet();
    uint16_t lTraits = breathSchedulerModeTraitsGet(lMode);
    uint32_t lDeadlineMs;

    if ((breathSchedulerRunningGet() == 0U) ||
        ((lTraits & BREATH_MODE_APNEA) == 0U) ||
        ((lPhase != PHASE_INSP) && (lPhase != PHASE_EXP)) ||
        (phaseControllerActivePlanGet(&lPlan) != PHASE_CONTROL_SUCCESS)) {
        apneaEngineIdleEnter();
        return;
    }

    if ((lPlan.mandatoryIntervalMs != 0U) && (lPlan.apneaTimeMs == 0U)) {
        apneaEngineIdleEnter();
        return;
    }

    if ((gApneaEngine.initialized == 0U) || (gApneaEngine.mode != lMode)) {
        gApneaEngine.state = APNEA_ENGINE_MONITORING;
        gApneaEngine.mode = lMode;
        gApneaEngine.previousPhase = lPhase;
        gApneaEngine.referenceMs = nowMs;
        gApneaEngine.initialized = 1U;
        return;
    }

    if ((lPhase == PHASE_INSP) &&
        (gApneaEngine.previousPhase != PHASE_INSP)) {
        if ((lPlan.triggerReason == BREATH_TRIGGER_REASON_PRESSURE) ||
            (lPlan.triggerReason == BREATH_TRIGGER_REASON_FLOW)) {
            gApneaEngine.state = APNEA_ENGINE_MONITORING;
        } else if (lPlan.triggerReason == BREATH_TRIGGER_REASON_APNEA_BACKUP) {
            gApneaEngine.state = (lTraits & BREATH_MODE_TIMED_BACKUP) != 0U ?
                                 APNEA_ENGINE_TIMED : APNEA_ENGINE_BACKUP;
        }
        /* SIMV timed mandatory breaths do not prove patient respiratory effort. */
        if ((lPlan.mandatoryIntervalMs == 0U) ||
            (lPlan.triggerReason != BREATH_TRIGGER_REASON_TIME)) {
            gApneaEngine.referenceMs = nowMs;
        }
    }
    gApneaEngine.previousPhase = lPhase;

    /* ST restarts its maximum cycle interval at every actual inspiration.
     * Trigger Engine runs first, so a confirmed patient effort wins this tick. */
    if ((lTraits & BREATH_MODE_TIMED_BACKUP) != 0U) {
        if ((lPlan.backupBreathIntervalMs != 0U) &&
            ((nowMs - gApneaEngine.referenceMs) >= lPlan.backupBreathIntervalMs) &&
            (lPhase == PHASE_EXP) &&
            (phaseControllerTrigger(BREATH_TRIGGER_REASON_APNEA_BACKUP, nowMs) ==
             PHASE_CONTROL_SUCCESS)) {
            gApneaEngine.state = APNEA_ENGINE_TIMED;
            gApneaEngine.referenceMs = nowMs;
            gApneaEngine.previousPhase = phaseControllerStateGet();
        }
        return;
    }

    if (gApneaEngine.state == APNEA_ENGINE_MONITORING) {
        lDeadlineMs = breathSchedulerApneaAlarmMsGet(lMode);
    } else if (gApneaEngine.state == APNEA_ENGINE_BACKUP) {
        lDeadlineMs = lPlan.backupBreathIntervalMs;
    } else {
        lDeadlineMs = 0U; /* Retry alarmed backup once expiration is ready. */
    }
    if ((gApneaEngine.state != APNEA_ENGINE_ALARM) && ((lDeadlineMs == 0U) ||
        ((nowMs - gApneaEngine.referenceMs) < lDeadlineMs))) {
        return;
    }

    gApneaEngine.state = APNEA_ENGINE_ALARM;
    if ((lPhase == PHASE_EXP) &&
        (breathSchedulerApneaBackupEnabledGet(lMode) != 0U) &&
        ((phaseControllerExpirationReadyGet() != 0U) || ((lTraits & BREATH_MODE_BACKUP_NO_CAPTURE) != 0U) ||
         (lPlan.mandatoryIntervalMs != 0U)) &&
        (phaseControllerTrigger(BREATH_TRIGGER_REASON_APNEA_BACKUP, nowMs) ==
         PHASE_CONTROL_SUCCESS)) {
        gApneaEngine.state = APNEA_ENGINE_BACKUP;
        gApneaEngine.referenceMs = nowMs;
        gApneaEngine.previousPhase = phaseControllerStateGet();
    }
}

/**************************End of file********************************/
