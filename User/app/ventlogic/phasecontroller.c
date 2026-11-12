/************************************************************************************
* @file     : phasecontroller.c
* @brief    : Breath plan phase executor.
* @details  : Executes scheduler-selected pressure or volume breath plans.
* @author   :
* @date     : 2026-08-20
* @version  : V1.0.0
* @copyright: Copyright (c) 2050
***********************************************************************************/
#include "phasecontroller.h"

#include <math.h>
#include <string.h>

#include "controldata.h"
#include "apneaengine.h"
#include "databus.h"
#include "log.h"
#include "monitorengine.h"

static stPhaseController gPhaseController;
static float gPhaseData[PHASE_COUNT];

/** Clear all phase references. */
static void phaseControllerReferencesClear(void)
{
    (void)phaseControlSet(PHASE_REF_PRESSURE, 0.0F);
    (void)phaseControlSet(PHASE_REF_FLOW, 0.0F);
    (void)phaseControlSet(PHASE_REF_VOLUME, 0.0F);
}

/** Enter idle and discard the active breath plan. */
static void phaseControllerIdleEnter(void)
{
    gPhaseController.runState = PHASE_IDLE;
    gPhaseController.inspirationStartedMs = 0U;
    gPhaseController.expirationStartedMs = 0U;
    gPhaseController.mandatoryDelayMs = 0U;
    gPhaseController.planValid = 0U;
    gPhaseController.breathStarted = 0U;
    gPhaseController.expirationCaptureComplete = 0U;
    gPhaseController.volumePauseActive = 0U;
    gPhaseController.cycleReason = BREATH_CYCLE_REASON_NONE;
    (void)memset(&gPhaseController.activePlan, 0, sizeof(gPhaseController.activePlan));
    phaseControllerReferencesClear();
}

/** Load the scheduler-selected plan used by the next inspiration. */
static int8_t phaseControllerPlanLoad(eBreathTriggerReason triggerReason)
{
    int8_t lStatus = breathSchedulerNextPlanGet(triggerReason,
                                                &gPhaseController.activePlan);

    if (lStatus != BREATH_CONTROL_SUCCESS) {
        gPhaseController.planValid = 0U;
        return PHASE_CONTROL_ERROR_STATE;
    }
    gPhaseController.planValid = 1U;
    return PHASE_CONTROL_SUCCESS;
}

/** Begin expiration before the first scheduled inspiration. */
static int8_t phaseControllerInitialExpirationStart(uint32_t nowMs)
{
    if (phaseControllerPlanLoad(BREATH_TRIGGER_REASON_TIME) != PHASE_CONTROL_SUCCESS) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    if (breathPlanIsVolumeAdaptive(&gPhaseController.activePlan)) {
        /* This plan only establishes PEEP; the first actual inspiration is the test breath. */
        breathSchedulerVolumeReset();
    }
    gPhaseController.mandatoryReferenceMs = nowMs;
    gPhaseController.mandatoryDelayMs = gPhaseController.activePlan.expiratoryTimeMs;
    gPhaseController.expirationStartedMs = nowMs;
    gPhaseController.expirationCaptureComplete = 0U;
    gPhaseController.runState = PHASE_EXP;
    return PHASE_CONTROL_SUCCESS;
}

/** Enter the proximal-flow zero-compensation sampling window. */
static void phaseControllerCompensationStart(uint32_t nowMs)
{
    gPhaseController.compensationStartedMs = nowMs;
    gPhaseController.compensationQuietStartedMs = nowMs;
    gPhaseController.compensationFlowSum = 0.0F;
    gPhaseController.compensationSampleCount = 0U;
    gPhaseController.runState = PHASE_COMPEN;
}

/** Collect zero-flow samples and apply their mean as proximal-flow offset. */
static int8_t phaseControllerCompensationProcess(uint32_t nowMs)
{
    float lInspFlow = controlDataGet(INSP_REAL_FLOW);
    float lPatientFlow = controlDataGet(PAT_REAL_FLOW);
    float lPatientPressure = controlDataGet(PAT_REAL_PRS);
    float lOffset;

    /* Gate on independent quiet-circuit signals, not on the drift being removed. */
    if (isfinite(lPatientFlow) &&
        (lInspFlow > -PHASE_COMPENSATION_INSP_FLOW_MAX) &&
        (lInspFlow < PHASE_COMPENSATION_INSP_FLOW_MAX) &&
        (lPatientPressure > -PHASE_COMPENSATION_PRESSURE_MAX) &&
        (lPatientPressure < PHASE_COMPENSATION_PRESSURE_MAX)) {
        if (gPhaseController.compensationSampleCount == 0U) {
            gPhaseController.compensationQuietStartedMs = nowMs;
        }
        gPhaseController.compensationFlowSum += lPatientFlow;
        gPhaseController.compensationSampleCount++;
        if ((nowMs - gPhaseController.compensationQuietStartedMs) >=
            PHASE_COMPENSATION_TIME_MS) {
            lPatientFlow = gPhaseController.compensationFlowSum /
                           (float)gPhaseController.compensationSampleCount;
            lOffset = controlDataMdiffFlowZeroOffsetGet() + lPatientFlow;
            if (controlDataMdiffFlowZeroOffsetSet(lOffset) != DATABUS_STATUS_OK) {
                LOG_E("phase", "prox zero apply failed residual100=%ld",
                      (long)(lPatientFlow * 100.0F));
                return PHASE_CONTROL_ERROR_STATE;
            }
            LOG_I("phase", "prox zero applied residual100=%ld offset100=%ld samples=%u",
                  (long)(lPatientFlow * 100.0F),
                  (long)(controlDataMdiffFlowZeroOffsetGet() * 100.0F),
                  (unsigned int)gPhaseController.compensationSampleCount);
            return phaseControllerInitialExpirationStart(nowMs);
        }
    } else {
        /* A quiet blower does not imply that the test lung has emptied. */
        gPhaseController.compensationFlowSum = 0.0F;
        gPhaseController.compensationSampleCount = 0U;
    }
    if ((nowMs - gPhaseController.compensationStartedMs) <
        PHASE_COMPENSATION_TIMEOUT_MS) {
        return PHASE_CONTROL_SUCCESS;
    }
    /* Keep the EEPROM-calibrated zero when no valid quiet window is available. */
    if (isfinite(lInspFlow) && isfinite(lPatientFlow) &&
        isfinite(lPatientPressure)) {
        LOG_W("phase", "prox zero skipped insp100=%ld prox100=%ld prs100=%ld samples=%u",
              (long)(lInspFlow * 100.0F),
              (long)(lPatientFlow * 100.0F),
              (long)(lPatientPressure * 100.0F),
              (unsigned int)gPhaseController.compensationSampleCount);
    } else {
        LOG_W("phase", "prox zero skipped: invalid sensor samples=%u",
              (unsigned int)gPhaseController.compensationSampleCount);
    }
    return phaseControllerInitialExpirationStart(nowMs);
}

/** Start inspiration using the next plan selected for the trigger reason. */
static int8_t phaseControllerInspirationStart(eBreathTriggerReason triggerReason,
                                              uint32_t nowMs)
{
    float lPatientPressure;
    uint32_t lElapsedMs = nowMs - gPhaseController.mandatoryReferenceMs;
    uint32_t lRemainingMs = lElapsedMs < gPhaseController.mandatoryDelayMs ?
        gPhaseController.mandatoryDelayMs - lElapsedMs : 0U;
    uint8_t lSupport = (uint8_t)(gPhaseController.activePlan.mandatoryIntervalMs != 0U &&
        gPhaseController.activePlan.mode == breathSchedulerModeGet() &&
        breathPlanHasTraits(&gPhaseController.activePlan, BREATH_MODE_TIMED_RELEASE) == 0U &&
        (triggerReason == BREATH_TRIGGER_REASON_PRESSURE || triggerReason == BREATH_TRIGGER_REASON_FLOW) &&
        lRemainingMs > gPhaseController.activePlan.syncWindowMs);

    /* Publish the just-ended VTI before the scheduler builds this inspiration. */
    monitorEngineBreathComplete(nowMs);
    /* Every inspiration needs a new sequence, including the first patient breath.
     * Reusing the startup expiration plan leaves the expiration controller in
     * PEEP with capture cleared, permanently blocking the next trigger. */
    if (lSupport != 0U) {
        if (breathSchedulerSupportPlanGet(triggerReason, &gPhaseController.activePlan) != BREATH_CONTROL_SUCCESS) {
            return PHASE_CONTROL_ERROR_STATE;
        }
        /* Reserve expiration before the mandatory deadline even for prolonged effort. */
        if (gPhaseController.activePlan.maximumInspiratoryTimeMs > lRemainingMs - BREATH_PEEP_LOCK_TIME_MS) {
            gPhaseController.activePlan.maximumInspiratoryTimeMs = lRemainingMs - BREATH_PEEP_LOCK_TIME_MS;
        }
        if (gPhaseController.activePlan.riseTimeMs > gPhaseController.activePlan.maximumInspiratoryTimeMs) {
            gPhaseController.activePlan.riseTimeMs = gPhaseController.activePlan.maximumInspiratoryTimeMs;
        }
    } else if (phaseControllerPlanLoad(triggerReason) != PHASE_CONTROL_SUCCESS) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    if ((gPhaseController.activePlan.mandatoryIntervalMs != 0U) && (lSupport == 0U)) {
        gPhaseController.mandatoryReferenceMs = nowMs;
        gPhaseController.mandatoryDelayMs = gPhaseController.activePlan.triggerReason == BREATH_TRIGGER_REASON_APNEA_BACKUP ?
            gPhaseController.activePlan.backupBreathIntervalMs : gPhaseController.activePlan.mandatoryIntervalMs;
    }

    lPatientPressure = controlDataGet(PAT_REAL_PRS);
    gPhaseController.inspirationStartedMs = nowMs;
    (void)phaseControlSet(PHASE_REF_VOLUME, 0.0F);
    gPhaseController.volumePauseActive = 0U;
    gPhaseController.cycleReason = BREATH_CYCLE_REASON_NONE;
    gPhaseController.breathStarted = 1U;
    gPhaseController.expirationCaptureComplete = 0U;
    (void)phaseControlSet(PHASE_REF_PRESSURE, lPatientPressure);
    (void)phaseControlSet(PHASE_REF_FLOW, 0.0F);
    gPhaseController.runState = PHASE_INSP;
    return PHASE_CONTROL_SUCCESS;
}

void phaseControllerInit(void)
{
    phaseControllerIdleEnter();
}

int8_t phaseControlSet(ePhaseControlType type, float value)
{
    if ((type <= PHASE_NONE) || (type >= PHASE_COUNT)) {
        return PHASE_CONTROL_ERROR_PARAM;
    }
    gPhaseData[type] = value;
    return PHASE_CONTROL_SUCCESS;
}

float phaseControlGet(ePhaseControlType type)
{
    if ((type <= PHASE_NONE) || (type >= PHASE_COUNT)) {
        return 0.0F;
    }
    return gPhaseData[type];
}

ePhaseControllerState phaseControllerStateGet(void)
{
    return gPhaseController.runState;
}

uint8_t phaseControllerHighLevelReadyGet(uint32_t nowMs) {
    return (uint8_t)(gPhaseController.planValid && gPhaseController.runState == PHASE_INSP &&
        breathPlanIsHighLevel(&gPhaseController.activePlan) &&
        nowMs - gPhaseController.inspirationStartedMs >= gPhaseController.activePlan.riseTimeMs + BREATH_PEEP_LOCK_TIME_MS);
}

uint8_t phaseControllerVolumePauseActiveGet(void) {
    return (uint8_t)((gPhaseController.runState == PHASE_INSP) &&
                     (gPhaseController.volumePauseActive != 0U));
}

int8_t phaseControllerActivePlanGet(stBreathPlan *plan)
{
    if (plan == NULL) {
        return PHASE_CONTROL_ERROR_PARAM;
    }
    if (gPhaseController.planValid == 0U) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    *plan = gPhaseController.activePlan;
    return PHASE_CONTROL_SUCCESS;
}

int8_t phaseControllerTrigger(eBreathTriggerReason triggerReason, uint32_t nowMs)
{
    uint32_t lExpirationElapsedMs;

    if ((triggerReason != BREATH_TRIGGER_REASON_PRESSURE) &&
        (triggerReason != BREATH_TRIGGER_REASON_FLOW) &&
        (triggerReason != BREATH_TRIGGER_REASON_APNEA_BACKUP)) {
        return PHASE_CONTROL_ERROR_PARAM;
    }
    if (gPhaseController.runState == PHASE_INSP && phaseControllerHighLevelReadyGet(nowMs) &&
        ((triggerReason == BREATH_TRIGGER_REASON_PRESSURE && gPhaseController.activePlan.allowedTriggerType == VENT_TRIGGER_PRESSURE) ||
         (triggerReason == BREATH_TRIGGER_REASON_FLOW && gPhaseController.activePlan.allowedTriggerType == VENT_TRIGGER_FLOW))) {
        apneaEnginePatientTriggerNotify(nowMs);
        return PHASE_CONTROL_SUCCESS;
    }
    if ((gPhaseController.planValid == 0U) ||
        (gPhaseController.runState != PHASE_EXP)) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    /* Timed ST breaths must not wait indefinitely for patient-trigger readiness.
     * They still obey the minimum expiration guard below. */
    if ((gPhaseController.expirationCaptureComplete == 0U) &&
        !((triggerReason == BREATH_TRIGGER_REASON_APNEA_BACKUP) &&
          (breathPlanHasTraits(&gPhaseController.activePlan, BREATH_MODE_BACKUP_NO_CAPTURE) ||
           (gPhaseController.activePlan.mandatoryIntervalMs != 0U)))) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    if (((triggerReason == BREATH_TRIGGER_REASON_PRESSURE) &&
         (gPhaseController.activePlan.allowedTriggerType != VENT_TRIGGER_PRESSURE)) ||
        ((triggerReason == BREATH_TRIGGER_REASON_FLOW) &&
         (gPhaseController.activePlan.allowedTriggerType != VENT_TRIGGER_FLOW))) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    lExpirationElapsedMs = nowMs - gPhaseController.expirationStartedMs;
    if (lExpirationElapsedMs < gPhaseController.activePlan.minimumExpiratoryTimeMs) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    if (breathPlanHasTraits(&gPhaseController.activePlan, BREATH_MODE_TIMED_RELEASE) &&
        triggerReason != BREATH_TRIGGER_REASON_APNEA_BACKUP &&
        gPhaseController.activePlan.triggerReason != BREATH_TRIGGER_REASON_APNEA_BACKUP) {
        /* Patient effort at the low level never shortens the timed release. */
        apneaEnginePatientTriggerNotify(nowMs);
        return PHASE_CONTROL_SUCCESS;
    }
    return phaseControllerInspirationStart(triggerReason, nowMs);
}

/** Begin expiration and preserve the reason that ended inspiration. */
static void phaseControllerExpirationStart(eBreathCycleReason cycleReason,
                                           uint32_t nowMs)
{
    float lPeakPressure = gPhaseController.activePlan.inspiratoryPressureCmh2o;

    if (lPeakPressure < gPhaseController.activePlan.peepCmh2o) {
        lPeakPressure = gPhaseController.activePlan.peepCmh2o;
    }
    if (breathPlanIsHighLevel(&gPhaseController.activePlan)) {
        /* A complete low-level interval begins at the actual high-to-low transition. */
        gPhaseController.mandatoryReferenceMs = nowMs;
        gPhaseController.mandatoryDelayMs = gPhaseController.activePlan.expiratoryTimeMs;
    }
    gPhaseController.cycleReason = cycleReason;
    gPhaseController.expirationStartedMs = nowMs;
    gPhaseController.expirationCaptureComplete = 0U;
    (void)phaseControlSet(PHASE_REF_PRESSURE, lPeakPressure);
    gPhaseController.runState = PHASE_EXP;
}

int8_t phaseControllerExpirationCaptureNotify(void) {
    if ((gPhaseController.planValid == 0U) ||
        (gPhaseController.runState != PHASE_EXP)) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    gPhaseController.expirationCaptureComplete = 1U;
    return PHASE_CONTROL_SUCCESS;
}

uint8_t phaseControllerExpirationReadyGet(void)
{
    return gPhaseController.expirationCaptureComplete;
}

int8_t phaseControllerCycle(eBreathCycleReason cycleReason, uint32_t nowMs)
{
    uint32_t lInspiratoryElapsedMs;

    if ((cycleReason != BREATH_CYCLE_REASON_FLOW) &&
        (cycleReason != BREATH_CYCLE_REASON_MAX_INSPIRATORY_TIME)) {
        return PHASE_CONTROL_ERROR_PARAM;
    }
    if ((gPhaseController.planValid == 0U) ||
        (!breathPlanIsHighLevel(&gPhaseController.activePlan) &&
         ((gPhaseController.activePlan.cycleType != BREATH_CYCLE_TYPE_FLOW) ||
          (gPhaseController.activePlan.breathType != BREATH_TYPE_SPONTANEOUS_PRESSURE_SUPPORT))) ||
        (gPhaseController.runState != PHASE_INSP)) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    lInspiratoryElapsedMs = nowMs - gPhaseController.inspirationStartedMs;
    if ((cycleReason == BREATH_CYCLE_REASON_FLOW) &&
        (lInspiratoryElapsedMs <
         gPhaseController.activePlan.minimumInspiratoryTimeMs)) {
        return PHASE_CONTROL_ERROR_STATE;
    }
    phaseControllerExpirationStart(cycleReason, nowMs);
    return PHASE_CONTROL_SUCCESS;
}

eBreathCycleReason phaseControllerCycleReasonGet(void)
{
    return gPhaseController.cycleReason;
}

/** Return normalized flow and its exact area for the existing piecewise ramp. */
static float phaseControllerFlowCurve(float elapsedMs, float *areaMs) {
    const float lTimes[] = {0.0F, PHASE_FLOW_RISE_HALF_TIME_MS,
                           PHASE_FLOW_RISE_NINETY_TIME_MS, PHASE_FLOW_RISE_FULL_TIME_MS};
    const float lRatios[] = {0.0F, PHASE_FLOW_RISE_HALF_RATIO,
                            PHASE_FLOW_RISE_NINETY_RATIO, 1.0F};
    float lDuration;
    float lRatio;
    uint8_t lIndex;

    *areaMs = 0.0F;
    for (lIndex = 1U; lIndex < 4U; lIndex++) {
        lDuration = lTimes[lIndex] - lTimes[lIndex - 1U];
        if (elapsedMs < lTimes[lIndex]) {
            lDuration = elapsedMs - lTimes[lIndex - 1U];
        }
        lRatio = lRatios[lIndex - 1U] +
            (lRatios[lIndex] - lRatios[lIndex - 1U]) * lDuration /
            (lTimes[lIndex] - lTimes[lIndex - 1U]);
        *areaMs += 0.5F * (lRatios[lIndex - 1U] + lRatio) * lDuration;
        if (elapsedMs <= lTimes[lIndex]) {
            return lRatio;
        }
    }
    *areaMs += elapsedMs - PHASE_FLOW_RISE_FULL_TIME_MS;
    return 1.0F;
}

/** Publish flow and a user-volume trajectory normalized over the delivery ramp. */
static void phaseControllerVolumeInspirationProcess(uint32_t nowMs) {
    float lCurveProgress;
    float lAreaMs;
    float lTotalAreaMs;
    uint32_t lElapsedMs = nowMs - gPhaseController.inspirationStartedMs;

    if (lElapsedMs >= gPhaseController.activePlan.riseTimeMs) {
        gPhaseController.volumePauseActive =
            (uint8_t)(gPhaseController.activePlan.holdTimeMs > 0U);
        (void)phaseControlSet(PHASE_REF_FLOW, 0.0F);
        (void)phaseControlSet(PHASE_REF_VOLUME, gPhaseController.activePlan.targetTidalVolumeMl);
        return;
    }
    lCurveProgress = phaseControllerFlowCurve((float)lElapsedMs, &lAreaMs);
    (void)phaseControllerFlowCurve((float)gPhaseController.activePlan.riseTimeMs, &lTotalAreaMs);
    (void)phaseControlSet(PHASE_REF_VOLUME,
        (lTotalAreaMs > 0.0F) ? gPhaseController.activePlan.targetTidalVolumeMl * lAreaMs / lTotalAreaMs : 0.0F);
    (void)phaseControlSet(PHASE_REF_FLOW,
        gPhaseController.activePlan.inspiratoryFlowLpm * lCurveProgress);
}

/** Process the pressure reference fall from peak pressure to PEEP. */
static void phaseControllerPressureFallProcess(uint32_t expirationElapsedMs)
{
    float lCurveRemaining;
    float lDeltaPressure = gPhaseController.activePlan.inspiratoryPressureCmh2o -
                           gPhaseController.activePlan.peepCmh2o;
    float lRemaining;
    float lTimeProgress;

    if (breathPlanIsHighLevel(&gPhaseController.activePlan) && breathPlanHasTraits(&gPhaseController.activePlan, BREATH_MODE_TIMED_RELEASE)) {
        (void)phaseControlSet(PHASE_REF_PRESSURE, gPhaseController.activePlan.peepCmh2o);
        return;
    }
    if ((gPhaseController.breathStarted == 0U) ||
        (lDeltaPressure <= 0.0F) ||
        (expirationElapsedMs >= PHASE_PRESSURE_FALL_TIME_MS)) {
        (void)phaseControlSet(PHASE_REF_PRESSURE,
                              gPhaseController.activePlan.peepCmh2o);
        return;
    }

    lTimeProgress = (float)expirationElapsedMs /
                    (float)PHASE_PRESSURE_FALL_TIME_MS;
    lRemaining = 1.0F - lTimeProgress;
    /* Lightweight discharge curve: about 39% at T/3 and 21% at T/2. */
    lCurveRemaining = (lRemaining * lRemaining) *
                      (0.65F + (0.35F * lRemaining));
    (void)phaseControlSet(PHASE_REF_PRESSURE,
                          gPhaseController.activePlan.peepCmh2o +
                          (lDeltaPressure * lCurveRemaining));
}

void phaseControllerProcess(uint32_t nowMs)
{
    uint32_t lExpirationElapsedMs;
    uint32_t lRunSequence;

    if (breathSchedulerRunningGet() == 0U) {
        phaseControllerIdleEnter();
        return;
    }
    lRunSequence = breathSchedulerRunSequenceGet();
    if (lRunSequence != gPhaseController.runSequence) {
        phaseControllerIdleEnter();
        gPhaseController.runSequence = lRunSequence;
    }

    switch (gPhaseController.runState) {
        case PHASE_IDLE:
            phaseControllerCompensationStart(nowMs);
            break;

        case PHASE_COMPEN:
            if (phaseControllerCompensationProcess(nowMs) != PHASE_CONTROL_SUCCESS) {
                phaseControllerIdleEnter();
            }
            break;

        case PHASE_INSP:
            if (breathPlanHasTraits(&gPhaseController.activePlan, BREATH_MODE_BILEVEL) &&
                (!(gPhaseController.activePlan.limitSettings->pressureHigh > gPhaseController.activePlan.peepCmh2o &&
                   gPhaseController.activePlan.limitSettings->pressureHigh <= 100.0F) ||
                 controlDataGet(PAT_REAL_PRS) >= gPhaseController.activePlan.limitSettings->pressureHigh)) {
                phaseControllerExpirationStart(BREATH_CYCLE_REASON_PRESSURE_LIMIT, nowMs);
                break;
            }
            if (breathPlanIsVolumeAdaptive(&gPhaseController.activePlan)) {
                float lLimit = gPhaseController.activePlan.limitSettings->pressureHigh -
                               BREATH_PRVC_PRESSURE_MARGIN_CMH2O;
                if (gPhaseController.activePlan.pressureLimitCmh2o < lLimit) {
                    lLimit = gPhaseController.activePlan.pressureLimitCmh2o;
                }
                /* Apply live reductions immediately, including during the volume test. */
                if (!(lLimit > gPhaseController.activePlan.peepCmh2o && lLimit <= 95.0F) ||
                    controlDataGet(PAT_REAL_PRS) >= lLimit) {
                    monitorEngineVolumeLimitedNotify();
                    phaseControllerExpirationStart(BREATH_CYCLE_REASON_PRESSURE_LIMIT, nowMs);
                    break;
                }
            }
            if (gPhaseController.activePlan.breathType == BREATH_TYPE_MANDATORY_VOLUME) {
                phaseControllerVolumeInspirationProcess(nowMs);
            }
            if ((gPhaseController.activePlan.cycleType == BREATH_CYCLE_TYPE_TIME) &&
                ((nowMs - gPhaseController.inspirationStartedMs) >=
                 gPhaseController.activePlan.maximumInspiratoryTimeMs)) {
                phaseControllerExpirationStart(BREATH_CYCLE_REASON_TIME, nowMs);
            }
            break;

        case PHASE_EXP:
            lExpirationElapsedMs = nowMs - gPhaseController.expirationStartedMs;
            phaseControllerPressureFallProcess(lExpirationElapsedMs);
            (void)phaseControlSet(PHASE_REF_FLOW, 0.0F);
            if (gPhaseController.activePlan.mandatoryIntervalMs != 0U) {
                if (((nowMs - gPhaseController.mandatoryReferenceMs) >= gPhaseController.mandatoryDelayMs) &&
                    (lExpirationElapsedMs >= gPhaseController.activePlan.minimumExpiratoryTimeMs)) {
                    eBreathTriggerReason lReason = gPhaseController.activePlan.triggerReason == BREATH_TRIGGER_REASON_APNEA_BACKUP ?
                        BREATH_TRIGGER_REASON_APNEA_BACKUP : BREATH_TRIGGER_REASON_TIME;
                    if (phaseControllerInspirationStart(lReason, nowMs) != PHASE_CONTROL_SUCCESS) {
                        phaseControllerIdleEnter();
                    }
                }
                break;
            }
            if ((gPhaseController.activePlan.timeTriggerEnabled != 0U) &&
                (lExpirationElapsedMs >= gPhaseController.activePlan.expiratoryTimeMs)) {
                if (phaseControllerInspirationStart(BREATH_TRIGGER_REASON_TIME, nowMs) !=
                    PHASE_CONTROL_SUCCESS) {
                    phaseControllerIdleEnter();
                }
            }
            break;

        default:
            phaseControllerIdleEnter();
            break;
    }
}

/**************************End of file********************************/
