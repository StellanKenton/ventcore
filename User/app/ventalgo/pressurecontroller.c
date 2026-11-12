/************************************************************************************
* @file     : pressurecontroller.c
* @brief    : Inspiratory pressure controller.
* @details  : Produces bounded blower and expiratory-valve actuator requests.
* @author   :
* @date     : 2026-08-20
* @version  : V1.0.0
* @copyright: Copyright (c) 2050
***********************************************************************************/
#include "pressurecontroller.h"

#include <stddef.h>

#include "calibtrans.h"
#include "controldata.h"
#include "phasecontroller.h"
#include "pid.h"

static stPid gPressureOuterPid;
static stPid gPressureInnerPid;
static uint8_t gPressureControllerReady;
static ePressureControllerState gPressureControllerState;
static stPressureControllerDiagnostic gPressureDiagnostic;
static float gPressureFlowCompensation;
static float gPressureFlowCompensationSlope;
static uint8_t gPressureFlowLeadActive;
static float gPressureHoldPreviousSpeed;
static float gPressureHoldSpeedSlope;
static uint32_t gPressureHoldElapsedMs;
static uint8_t gPressureHoldBrakeActive;
static float gPressureRiseStartPressure;
static uint32_t gPressureRiseElapsedMs;
static uint32_t gPressurePlanSequence;
static uint8_t gPressureHoldSettled;
static uint8_t gPressureHoldTrackPending;
static uint16_t gPressureBlowerTarget;
static float gPressureHoldPreviousPressure;
static float gPressureHoldPressureSlope;

/** Clamp a pressure-controller value to a configured range. */
static float pressureControllerClamp(float value, float minimum, float maximum)
{
    if (value > maximum) {
        return maximum;
    }
    if (value < minimum) {
        return minimum;
    }
    return value;
}

/** Return a rise duration that keeps the pressure reference achievable. */
static uint32_t pressureControllerEffectiveRiseTimeGet(const stBreathPlan *plan)
{
    float lPressureRange;
    float lRiseTimeMs;

    lPressureRange = pressureControllerClamp(
        plan->inspiratoryPressureCmh2o - plan->peepCmh2o,
        0.0F,
        PRESSURE_CONTROLLER_INSP_TARGET_MAX);
    lRiseTimeMs = (lPressureRange * 1000.0F) /
                  PRESSURE_CONTROLLER_REFERENCE_SLEW_MAX;
    if ((lPressureRange >= PRESSURE_CONTROLLER_RISE_MIN_DELTA) &&
        (lPressureRange <= PRESSURE_CONTROLLER_RISE_MIN_DELTA_MAX) &&
        (lRiseTimeMs < PRESSURE_CONTROLLER_RISE_MIN_TIME_MS)) {
        lRiseTimeMs = PRESSURE_CONTROLLER_RISE_MIN_TIME_MS;
    }
    lRiseTimeMs = pressureControllerClamp(
        lRiseTimeMs,
        (float)plan->riseTimeMs,
        (float)plan->maximumInspiratoryTimeMs);
    return (uint32_t)lRiseTimeMs;
}

/** Clear the latest inspiratory diagnostic values. */
static void pressureControllerDiagnosticClear(void)
{
    gPressureDiagnostic.inspTarget = 0.0F;
    gPressureDiagnostic.flowCompensation = 0.0F;
    gPressureDiagnostic.patientCorrection = 0.0F;
    gPressureDiagnostic.innerEffort = 0.0F;
    gPressureDiagnostic.blowerFeedforward = 0.0F;
}

/** Prepare a complete but invalid request before controller calculations. */
static void pressureControllerRequestClear(stActuatorRequest *request)
{
    request->blowerTarget = 0U;
    request->expiratoryValveDuty = 0U;
    request->oxygenValveDuty = 0U;
    request->reliefValveDuty = PRESSURE_CONTROLLER_RELIEF_CLOSED_DUTY;
    request->validMask = 0U;
}

void pressureControllerInit(void)
{
    int8_t lInnerStatus;
    int8_t lOuterStatus;

    lOuterStatus = pidInit(&gPressureOuterPid,
                           PRESSURE_CONTROLLER_OUTER_KP,
                           PRESSURE_CONTROLLER_OUTER_KI,
                           PRESSURE_CONTROLLER_OUTER_KD,
                           PRESSURE_CONTROLLER_SAMPLE_PERIOD_S,
                           PRESSURE_CONTROLLER_OUTER_CORRECTION_MIN,
                           PRESSURE_CONTROLLER_OUTER_CORRECTION_MAX);
    lInnerStatus = pidInit(&gPressureInnerPid,
                           PRESSURE_CONTROLLER_INNER_KP,
                           PRESSURE_CONTROLLER_INNER_KI,
                           PRESSURE_CONTROLLER_INNER_KD,
                           PRESSURE_CONTROLLER_SAMPLE_PERIOD_S,
                           PRESSURE_CONTROLLER_EFFORT_MIN,
                           PRESSURE_CONTROLLER_EFFORT_MAX);
    gPressureControllerReady = (uint8_t)((lOuterStatus == PID_STATUS_OK) &&
                                         (lInnerStatus == PID_STATUS_OK));
    gPressureControllerState = PRESSURE_CONTROLLER_IDLE;
    gPressureFlowCompensation = 0.0F;
    gPressureFlowCompensationSlope = 0.0F;
    gPressureFlowLeadActive = 0U;
    gPressureHoldPreviousSpeed = 0.0F;
    gPressureHoldSpeedSlope = 0.0F;
    gPressureHoldElapsedMs = 0U;
    gPressureHoldBrakeActive = 0U;
    gPressureRiseStartPressure = 0.0F;
    gPressureRiseElapsedMs = 0U;
    gPressurePlanSequence = 0U;
    gPressureHoldSettled = 0U;
    gPressureHoldTrackPending = 0U;
    gPressureBlowerTarget = 0U;
    pressureControllerDiagnosticClear();
}

ePressureControllerState pressureControllerStateGet(void)
{
    return gPressureControllerState;
}

/** Reset inspiration state when a new rise begins. */
static void pressureControllerStateEnter(ePressureControllerState state)
{
    if (gPressureControllerState == state) {
        return;
    }
    gPressureControllerState = state;
    if (state == PRESSURE_CONTROLLER_INSP_RISE) {
        gPressureHoldSettled = 0U;
        gPressureHoldTrackPending = 0U;
        (void)pidSetTunings(&gPressureInnerPid,
                            PRESSURE_CONTROLLER_INNER_KP,
                            PRESSURE_CONTROLLER_INNER_KI,
                            PRESSURE_CONTROLLER_INNER_KD);
        (void)pidSetTunings(&gPressureOuterPid,
                            PRESSURE_CONTROLLER_OUTER_KP,
                            PRESSURE_CONTROLLER_OUTER_KI,
                            PRESSURE_CONTROLLER_OUTER_KD);
        (void)pidReset(&gPressureOuterPid);
        (void)pidReset(&gPressureInnerPid);
        gPressureFlowCompensation = 0.0F;
        gPressureFlowCompensationSlope = 0.0F;
        gPressureFlowLeadActive = 0U;
        gPressureHoldBrakeActive = 0U;
        gPressureRiseStartPressure = controlDataGet(PAT_REAL_PRS);
        gPressureRiseElapsedMs = 0U;
    } else if (state == PRESSURE_CONTROLLER_INSP_HOLD) {
        gPressureHoldElapsedMs = 0U;
        gPressureHoldPreviousSpeed = controlDataGet(RAW_BLOWER_SPEED);
        gPressureHoldSpeedSlope = 0.0F;
        gPressureHoldPreviousPressure = controlDataGet(PAT_REAL_PRS);
        gPressureHoldPressureSlope = 0.0F;
        (void)pidSetTunings(&gPressureOuterPid,
                            PRESSURE_CONTROLLER_OUTER_HOLD_KP,
                            PRESSURE_CONTROLLER_OUTER_KI,
                            PRESSURE_CONTROLLER_OUTER_KD);
    } else if (state == PRESSURE_CONTROLLER_IDLE) {
        (void)pidReset(&gPressureOuterPid);
        (void)pidReset(&gPressureInnerPid);
        pressureControllerDiagnosticClear();
    }
}

/** Calculate the inspiratory target through the patient-pressure outer loop. */
static int8_t pressureControllerOuterLoopProcess(const stBreathPlan *plan,
                                                 ePressureControllerState state,
                                                 float *inspTarget)
{
    float lFlow;
    float lFlowCompensation;
    float lFlowCompensationMaximum;
    float lPreviousFlowCompensation = gPressureFlowCompensation;
    float lPeepCompensation = 0.0F;
    float lInspCorrection;
    float lPatientPressure;
    float lPatientReference;
    float lPressureLimit;
    float lRiseDelta;
    float lRiseLead;
    float lRiseProgress;
    uint32_t lRiseTimeMs;
    int8_t lStatus;

    if ((plan == NULL) || (inspTarget == NULL)) {
        return PID_ERROR_PARAM;
    }

    /* PAC alarm thresholds do not cap the pressure-control target. */
    lPressureLimit = breathPlanHasTraits(plan, BREATH_MODE_PC_TUNED) ?
                     PRESSURE_CONTROLLER_INSP_TARGET_MAX :
                     plan->limitSettings->pressureHigh;
    if (breathPlanHasTraits(plan, BREATH_MODE_SUPPORT_ONLY) &&
        (plan->pressureLimitCmh2o < lPressureLimit)) {
        lPressureLimit = plan->pressureLimitCmh2o;
    }
    if (breathPlanIsVolumeAdaptive(plan)) {
        lPressureLimit = plan->limitSettings->pressureHigh - BREATH_PRVC_PRESSURE_MARGIN_CMH2O;
        if (plan->pressureLimitCmh2o < lPressureLimit) {
            lPressureLimit = plan->pressureLimitCmh2o;
        }
        if (!(lPressureLimit > plan->peepCmh2o && lPressureLimit <= 95.0F)) {
            return ACTUATOR_REQUEST_ERROR_STATE;
        }
    }
    lPatientReference = pressureControllerClamp(phaseControlGet(PHASE_REF_PRESSURE),
                                                 plan->limitSettings->pressureLow,
                                                 lPressureLimit);
    lPatientPressure = controlDataGet(PAT_REAL_PRS);
    lFlow = controlDataGet(INSP_REAL_FLOW) * PRESSURE_CONTROLLER_FLOW_INPUT_SCALE;
    /* PAC high-flow filling can exceed the legacy 70 L/min model ceiling. */
    lFlow = pressureControllerClamp(lFlow, 0.0F,
        breathPlanHasTraits(plan, BREATH_MODE_PC_TUNED) ? PRESSURE_CONTROLLER_PAC_FLOW_INPUT_MAX :
        PRESSURE_CONTROLLER_FLOW_INPUT_MAX);
    lFlowCompensation = (PRESSURE_CONTROLLER_FLOW_FF_LINEAR * lFlow) +
                        (PRESSURE_CONTROLLER_FLOW_FF_QUADRATIC * lFlow * lFlow);
    lFlowCompensationMaximum = (plan->inspiratoryPressureCmh2o - plan->peepCmh2o) *
                               PRESSURE_CONTROLLER_FLOW_FF_DELTA_RATIO;
    /* Blend additional head/lead above the validated low-PEEP operating range. */
    if (breathPlanHasTraits(plan, BREATH_MODE_PC_TUNED) &&
        (plan->inspiratoryPressureCmh2o > PRESSURE_CONTROLLER_PAC_GAIN_REFERENCE)) {
        lPeepCompensation = pressureControllerClamp(
            (plan->peepCmh2o - PRESSURE_CONTROLLER_PAC_FLOW_PEEP_BASE) /
            PRESSURE_CONTROLLER_PAC_FLOW_PEEP_SPAN, 0.0F, 1.0F);
        lFlowCompensationMaximum += plan->peepCmh2o * lPeepCompensation *
                                   PRESSURE_CONTROLLER_FLOW_FF_DELTA_RATIO;
        lFlowCompensation *= 1.0F + lPeepCompensation *
                            (PRESSURE_CONTROLLER_PAC_FLOW_FF_SCALE - 1.0F);
    }
    lFlowCompensationMaximum = pressureControllerClamp(lFlowCompensationMaximum,
                                                        0.0F,
                                                        breathPlanHasTraits(plan, BREATH_MODE_PC_TUNED) ?
                                                        PRESSURE_CONTROLLER_PAC_FLOW_FF_MAX :
                                                        PRESSURE_CONTROLLER_FLOW_FF_MAX);
    lFlowCompensation = pressureControllerClamp(lFlowCompensation,
                                                0.0F,
                                                lFlowCompensationMaximum);
    if ((state == PRESSURE_CONTROLLER_INSP_HOLD) &&
        (lFlowCompensation > gPressureFlowCompensation)) {
        lFlowCompensation = gPressureFlowCompensation;
    }
    if (state == PRESSURE_CONTROLLER_INSP_HOLD) {
        /* The measured flow is already filtered; avoid another lag while the
         * high-pressure lung fills and the required pipe-loss head falls. */
        gPressureFlowCompensation +=
            (breathPlanHasTraits(plan, BREATH_MODE_PC_TUNED) &&
             (plan->inspiratoryPressureCmh2o > PRESSURE_CONTROLLER_PAC_GAIN_REFERENCE) ?
             PRESSURE_CONTROLLER_PAC_FLOW_FF_HOLD_FILTER_GAIN :
             PRESSURE_CONTROLLER_FLOW_FF_HOLD_FILTER_GAIN) *
            (lFlowCompensation - gPressureFlowCompensation);
    } else {
        gPressureFlowCompensation += PRESSURE_CONTROLLER_FLOW_FF_RISE_FILTER_GAIN *
                                     (lFlowCompensation - gPressureFlowCompensation);
    }

    lFlowCompensation = gPressureFlowCompensation;
    if ((lPeepCompensation > 0.0F) &&
        (state == PRESSURE_CONTROLLER_INSP_HOLD) && (gPressureHoldSettled == 0U)) {
        /* Advance falling pipe loss to account for the blower's deceleration lag.
         * Differentiate the flow model, never delayed patient-pressure feedback. */
        gPressureFlowCompensationSlope += PRESSURE_CONTROLLER_PAC_FLOW_SLOPE_GAIN *
            ((gPressureFlowCompensation - lPreviousFlowCompensation) /
             PRESSURE_CONTROLLER_SAMPLE_PERIOD_S - gPressureFlowCompensationSlope);
        if (lPatientPressure >= lPatientReference - PRESSURE_CONTROLLER_PAC_FLOW_LEAD_ENTRY_BAND) {
            gPressureFlowLeadActive = 1U;
        }
        if (gPressureFlowLeadActive != 0U) {
            lFlowCompensation += lPeepCompensation * pressureControllerClamp(
                gPressureFlowCompensationSlope * PRESSURE_CONTROLLER_PAC_FLOW_LEAD_TIME_S,
                -PRESSURE_CONTROLLER_PAC_FLOW_LEAD_MAX, 0.0F);
            lFlowCompensation = pressureControllerClamp(lFlowCompensation, 0.0F,
                                                       gPressureFlowCompensation);
        }
    }

    lStatus = pidUpdate(&gPressureOuterPid,
                        lPatientReference,
                        lPatientPressure,
                        &lInspCorrection);
    if (lStatus != PID_STATUS_OK) {
        return lStatus;
    }

    lRiseLead = 0.0F;
    if ((state == PRESSURE_CONTROLLER_INSP_RISE) &&
        (plan->riseTimeMs > 0U)) {
        lRiseTimeMs = pressureControllerEffectiveRiseTimeGet(plan);
        lRiseProgress = pressureControllerClamp(
            (float)gPressureRiseElapsedMs / (float)lRiseTimeMs,
            0.0F,
            1.0F);
        lRiseDelta = pressureControllerClamp(
            (plan->inspiratoryPressureCmh2o - plan->peepCmh2o) -
            PRESSURE_CONTROLLER_RISE_LEAD_DELTA_DEADBAND,
            0.0F,
            PRESSURE_CONTROLLER_INSP_TARGET_MAX);
        lRiseLead = lRiseDelta *
                    PRESSURE_CONTROLLER_RISE_LEAD_RATIO *
                    (4.0F * lRiseProgress * (1.0F - lRiseProgress));
    }

    *inspTarget = pressureControllerClamp(lPatientReference +
                                          lFlowCompensation +
                                          lInspCorrection +
                                          lRiseLead,
                                          PRESSURE_CONTROLLER_INSP_TARGET_MIN,
                                          pressureControllerClamp(lPressureLimit,
                                                                  PRESSURE_CONTROLLER_INSP_TARGET_MIN,
                                                                  PRESSURE_CONTROLLER_INSP_TARGET_MAX));
    gPressureDiagnostic.inspTarget = *inspTarget;
    gPressureDiagnostic.flowCompensation = lFlowCompensation;
    gPressureDiagnostic.patientCorrection = lInspCorrection;
    return PID_STATUS_OK;
}

/** Calculate the actuator effort through the inspiratory-pressure inner loop. */
static int8_t pressureControllerInnerLoopProcess(float inspTarget, float *effort)
{
    return pidUpdate(&gPressureInnerPid,inspTarget,controlDataGet(INSP_REAL_PRS),effort);
}

/** Vent bounded excess pressure during inspiratory hold. */
static void pressureControllerHoldReliefProcess(const stBreathPlan *plan, stActuatorRequest *request)
{
    float lExcessPressure;
    float lPatientPressure = controlDataGet(PAT_REAL_PRS);
    float lValveOpening;

    lExcessPressure = lPatientPressure -
                      phaseControlGet(PHASE_REF_PRESSURE);
    if (breathPlanHasTraits(plan, BREATH_MODE_PRESSURE_HOLD) && plan->breathType == BREATH_TYPE_MANDATORY_PRESSURE) {
        /* As in expiration capture, close before falling pressure crosses target. */
        gPressureHoldPressureSlope += PRESSURE_CONTROLLER_HOLD_SLOPE_FILTER_GAIN *
            (((lPatientPressure - gPressureHoldPreviousPressure) /
              PRESSURE_CONTROLLER_SAMPLE_PERIOD_S) - gPressureHoldPressureSlope);
        gPressureHoldPreviousPressure = lPatientPressure;
        lExcessPressure += pressureControllerClamp(
            gPressureHoldPressureSlope * PRESSURE_CONTROLLER_HOLD_PREDICTION_TIME_S,
            -PRESSURE_CONTROLLER_HOLD_PREDICTION_MAX,
            PRESSURE_CONTROLLER_HOLD_PREDICTION_MAX);
    }
    if (lExcessPressure <= PRESSURE_CONTROLLER_HOLD_RELIEF_DEADBAND) {
        return;
    }
    lValveOpening = (lExcessPressure - PRESSURE_CONTROLLER_HOLD_RELIEF_DEADBAND) *
                    PRESSURE_CONTROLLER_HOLD_RELIEF_GAIN;
    lValveOpening = pressureControllerClamp(lValveOpening,
                                             0.0F,
                                             PRESSURE_CONTROLLER_HOLD_RELIEF_MAX_OPENING);
    request->expiratoryValveDuty =
        (uint8_t)((float)PRESSURE_CONTROLLER_EXP_VALVE_CLOSED_DUTY - lValveOpening);
}

/** Run the shared pressure loops and produce the base inspiratory request. */
static int8_t pressureControllerClosedLoopProcess(const stBreathPlan *plan,
                                                  ePressureControllerState state,
                                                  stActuatorRequest *request)
{
    float lBlowerFeedforward;
    float lEffort;
    float lInspTarget;
    float lPreviousIntegral;

    if (pressureControllerOuterLoopProcess(plan, state, &lInspTarget) !=
        PID_STATUS_OK) {
        return ACTUATOR_REQUEST_ERROR_STATE;
    }
    if (calibtransPrsSpeed(lInspTarget, &lBlowerFeedforward) !=
        CALIBTRANS_STATUS_OK) {
        return ACTUATOR_REQUEST_ERROR_STATE;
    }
    if (gPressureHoldTrackPending != 0U) {
        if (pidTrackOutput(&gPressureInnerPid, lInspTarget,
                           controlDataGet(INSP_REAL_PRS),
                           ((float)gPressureBlowerTarget - lBlowerFeedforward) /
                           (float)PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE) != PID_STATUS_OK) {
            return ACTUATOR_REQUEST_ERROR_STATE;
        }
        gPressureHoldTrackPending = 0U;
    }
    lPreviousIntegral = gPressureInnerPid.integral;
    if (pressureControllerInnerLoopProcess(lInspTarget, &lEffort) != PID_STATUS_OK) {
        return ACTUATOR_REQUEST_ERROR_STATE;
    }

    gPressureDiagnostic.innerEffort = lEffort;
    gPressureDiagnostic.blowerFeedforward = lBlowerFeedforward;
    lEffort = (lEffort * PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE) +
              lBlowerFeedforward;
    /* Brake residual deceleration as flow loss vanishes; this transient
     * correction stays outside the PI integral and fades as speed settles. */
    if (breathPlanHasTraits(plan, BREATH_MODE_PC_TUNED) && (gPressureHoldBrakeActive != 0U)) {
        lEffort += pressureControllerClamp(
            -gPressureHoldSpeedSlope * PRESSURE_CONTROLLER_SETTLED_BRAKE_TIME_S,
            0.0F, PRESSURE_CONTROLLER_SETTLED_BRAKE_MAX) * pressureControllerClamp(
            (plan->inspiratoryPressureCmh2o + PRESSURE_CONTROLLER_SETTLED_BRAKE_BAND -
             controlDataGet(PAT_REAL_PRS)) / PRESSURE_CONTROLLER_SETTLED_BRAKE_BAND,
            0.0F, 1.0F) * pressureControllerClamp(
            (PRESSURE_CONTROLLER_SETTLED_BRAKE_FLOW_MAX - controlDataGet(PAT_REAL_FLOW)) /
            (PRESSURE_CONTROLLER_SETTLED_BRAKE_FLOW_MAX - PRESSURE_CONTROLLER_SETTLED_FLOW_MAX),
            0.0F, 1.0F);
        gPressureDiagnostic.innerEffort = (lEffort - lBlowerFeedforward) /
                                         PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE;
    }
    if (((lEffort > (float)PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE) &&
         (gPressureInnerPid.integral > lPreviousIntegral)) ||
        ((lEffort < 0.0F) && (gPressureInnerPid.integral < lPreviousIntegral))) {
        gPressureInnerPid.integral = lPreviousIntegral;
    }
    lEffort = pressureControllerClamp(lEffort,
                                      0.0F,
                                      (float)PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE);
    request->blowerTarget = (uint16_t)lEffort;
    gPressureBlowerTarget = request->blowerTarget;
    request->expiratoryValveDuty = PRESSURE_CONTROLLER_EXP_VALVE_CLOSED_DUTY;
    request->validMask = ACTUATOR_REQUEST_VALID_BREATH_OUTPUTS;
    return ACTUATOR_REQUEST_SUCCESS;
}

/** Produce the steady inspiratory-hold request. */
static int8_t pressureControllerHoldProcess(const stBreathPlan *plan,
                                            stActuatorRequest *request)
{
    float lBlowerSpeed;
    int8_t lStatus;

    (void)phaseControlSet(PHASE_REF_PRESSURE,
                          plan->inspiratoryPressureCmh2o);
    gPressureHoldElapsedMs += PRESSURE_CONTROLLER_SAMPLE_PERIOD_MS;
    /* Only brake an early filling tail; late deceleration is needed for expiration. */
    if ((gPressureFlowLeadActive != 0U) &&
        (controlDataGet(PAT_REAL_FLOW) < PRESSURE_CONTROLLER_SETTLED_BRAKE_FLOW_MAX) &&
        (gPressureRiseElapsedMs + gPressureHoldElapsedMs +
         PRESSURE_CONTROLLER_SETTLED_BRAKE_REMAIN_MS <= plan->maximumInspiratoryTimeMs)) {
        gPressureHoldBrakeActive = 1U;
    }
    lBlowerSpeed = controlDataGet(RAW_BLOWER_SPEED);
    if ((lBlowerSpeed > 0.0F) &&
        (lBlowerSpeed <= (float)PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE)) {
        if ((gPressureHoldPreviousSpeed > 0.0F) &&
            (gPressureHoldPreviousSpeed <= (float)PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE)) {
            gPressureHoldSpeedSlope += PRESSURE_CONTROLLER_SETTLED_SPEED_FILTER *
                ((lBlowerSpeed - gPressureHoldPreviousSpeed) /
                 PRESSURE_CONTROLLER_SAMPLE_PERIOD_S - gPressureHoldSpeedSlope);
        } else {
            gPressureHoldSpeedSlope = 0.0F;
        }
        gPressureHoldPreviousSpeed = lBlowerSpeed;
    } else {
        gPressureHoldPreviousSpeed = 0.0F;
        gPressureHoldSpeedSlope = 0.0F;
    }
    /* Latch lower bandwidth in the PAC filling tail; reset on the next rise. */
    if (breathPlanHasTraits(plan, BREATH_MODE_PRESSURE_HOLD) && (plan->breathType == BREATH_TYPE_MANDATORY_PRESSURE) && (gPressureHoldSettled == 0U) &&
        (controlDataGet(PAT_REAL_FLOW) <= PRESSURE_CONTROLLER_SETTLED_FLOW_MAX) &&
        (controlDataGet(PAT_REAL_PRS) >= plan->inspiratoryPressureCmh2o -
         PRESSURE_CONTROLLER_SETTLED_PRESSURE_BAND) &&
        (controlDataGet(PAT_REAL_PRS) <= plan->inspiratoryPressureCmh2o +
         PRESSURE_CONTROLLER_SETTLED_PRESSURE_BAND)) {
        (void)pidSetTunings(&gPressureOuterPid,
                            PRESSURE_CONTROLLER_SETTLED_OUTER_KP,
                            PRESSURE_CONTROLLER_OUTER_KI,
                            PRESSURE_CONTROLLER_OUTER_KD);
        (void)pidSetTunings(&gPressureInnerPid,
                            PRESSURE_CONTROLLER_SETTLED_INNER_KP,
                            PRESSURE_CONTROLLER_SETTLED_INNER_KI,
                            PRESSURE_CONTROLLER_INNER_KD);
        gPressureHoldSettled = 1U;
        gPressureHoldTrackPending = 1U;
        /* Transfer the remaining flow feedforward into the tracked PI output. */
        gPressureFlowCompensation = 0.0F;
        /* Track actual speed to arrest delayed deceleration, with bounded correction.
         * Missing or invalid feedback falls back to the last valid command. */
        lBlowerSpeed = controlDataGet(RAW_BLOWER_SPEED);
        if ((lBlowerSpeed > 0.0F) &&
            (lBlowerSpeed <= (float)PRESSURE_CONTROLLER_BLOWER_SPEED_SCALE)) {
            gPressureBlowerTarget = (uint16_t)pressureControllerClamp(
                lBlowerSpeed,
                (float)gPressureBlowerTarget - PRESSURE_CONTROLLER_SETTLED_TRACK_MAX_STEP,
                (float)gPressureBlowerTarget + PRESSURE_CONTROLLER_SETTLED_TRACK_MAX_STEP);
        }
    }
    lStatus = pressureControllerClosedLoopProcess(plan,
                                                  PRESSURE_CONTROLLER_INSP_HOLD,
                                                  request);
    if (lStatus == ACTUATOR_REQUEST_SUCCESS) {
        pressureControllerHoldReliefProcess(plan, request);
    }
    return lStatus;
}

/** Produce the rising inspiratory-pressure request. */
static int8_t pressureControllerRiseProcess(const stBreathPlan *plan,
                                            stActuatorRequest *request)
{
    float lCurveProgress;
    float lPressureRange;
    float lTimeProgress;
    uint32_t lRiseTimeMs;

    lRiseTimeMs = pressureControllerEffectiveRiseTimeGet(plan);
    if ((lRiseTimeMs == 0U) ||
        (gPressureRiseElapsedMs >= lRiseTimeMs)) {
        pressureControllerStateEnter(PRESSURE_CONTROLLER_INSP_HOLD);
        return pressureControllerHoldProcess(plan, request);
    }

    lTimeProgress = (float)gPressureRiseElapsedMs / (float)lRiseTimeMs;
    lCurveProgress = (lTimeProgress * lTimeProgress) *
                     (3.0F - (2.0F * lTimeProgress));
    lPressureRange = plan->inspiratoryPressureCmh2o -
                     gPressureRiseStartPressure;
    (void)phaseControlSet(PHASE_REF_PRESSURE,
                          gPressureRiseStartPressure +
                          (lPressureRange * lCurveProgress));
    gPressureRiseElapsedMs += PRESSURE_CONTROLLER_SAMPLE_PERIOD_MS;
    return pressureControllerClosedLoopProcess(plan,
                                               PRESSURE_CONTROLLER_INSP_RISE,
                                               request);
}

int8_t pressureControllerProcess(const stBreathPlan *plan, stActuatorRequest *request)
{
    ePhaseControllerState lPhase;

    if ((plan == NULL) || (request == NULL)) {
        return ACTUATOR_REQUEST_ERROR_PARAM;
    }
    pressureControllerRequestClear(request);
    if (gPressureControllerReady == 0U) {
        return ACTUATOR_REQUEST_ERROR_STATE;
    }
    if (plan->limitSettings == NULL) {
        return ACTUATOR_REQUEST_ERROR_STATE;
    }
    if ((plan->breathType != BREATH_TYPE_MANDATORY_PRESSURE) &&
        (plan->breathType != BREATH_TYPE_SPONTANEOUS_PRESSURE_SUPPORT)) {
        return ACTUATOR_REQUEST_ERROR_PARAM;
    }

    lPhase = phaseControllerStateGet();
    if (plan->sequence != gPressurePlanSequence) {
        gPressurePlanSequence = plan->sequence;
        gPressureControllerState = PRESSURE_CONTROLLER_IDLE;
    }
    switch (lPhase) {
        case PHASE_INSP:
            break;
        case PHASE_IDLE:
        case PHASE_EXP:
        default:
            pressureControllerStateEnter(PRESSURE_CONTROLLER_IDLE);
            return ACTUATOR_REQUEST_ERROR_STATE;
    }
    switch (gPressureControllerState) {
        case PRESSURE_CONTROLLER_IDLE:
            pressureControllerStateEnter(PRESSURE_CONTROLLER_INSP_RISE);
            /* Blower pressure sensitivity rises with operating pressure. Keep the PAC
             * filling loop below the delayed actuator bandwidth before low-flow capture. */
            if (breathPlanHasTraits(plan, BREATH_MODE_PC_TUNED)) {
                float lGainScale = pressureControllerClamp(
                    PRESSURE_CONTROLLER_PAC_GAIN_REFERENCE / pressureControllerClamp(
                        plan->inspiratoryPressureCmh2o, PRESSURE_CONTROLLER_PAC_GAIN_REFERENCE,
                        PRESSURE_CONTROLLER_INSP_TARGET_MAX),
                    PRESSURE_CONTROLLER_PAC_GAIN_MIN_SCALE, 1.0F);
                (void)pidSetTunings(&gPressureInnerPid,
                                    PRESSURE_CONTROLLER_INNER_KP * pressureControllerClamp(
                                        lGainScale * lGainScale,
                                        PRESSURE_CONTROLLER_PAC_GAIN_MIN_SCALE, 1.0F),
                                    PRESSURE_CONTROLLER_INNER_KI,
                                    PRESSURE_CONTROLLER_INNER_KD);
            }
            return pressureControllerRiseProcess(plan, request);
        case PRESSURE_CONTROLLER_INSP_RISE:
            return pressureControllerRiseProcess(plan, request);
        case PRESSURE_CONTROLLER_INSP_HOLD:
            return pressureControllerHoldProcess(plan, request);
        default:
            pressureControllerStateEnter(PRESSURE_CONTROLLER_IDLE);
            return ACTUATOR_REQUEST_ERROR_STATE;
    }
}

void pressureControllerDiagnosticGet(stPressureControllerDiagnostic *diagnostic)
{
    if (diagnostic == NULL) {
        return;
    }
    *diagnostic = gPressureDiagnostic;
}

/**************************End of file********************************/
