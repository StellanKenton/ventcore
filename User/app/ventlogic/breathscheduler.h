/************************************************************************************
* @file     : breathscheduler.h
* @brief    : Breath scheduler interface.
* @details  : Declares breath plans selected from ventilation modes.
* @author   :
* @date     :
* @version  :
* @copyright: Copyright (c) 2050
***********************************************************************************/
#ifndef USER_APP_VENTLOGIC_BREATHSCHEDULER_H
#define USER_APP_VENTLOGIC_BREATHSCHEDULER_H

#include <stdint.h>

#include "settingdata.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BREATH_CONTROL_SUCCESS              1
#define BREATH_CONTROL_ERROR_PARAM         (-1)
#define BREATH_CONTROL_ERROR_SETTINGS      (-2)
#define BREATH_CONTROL_ERROR_UNSUPPORTED   (-3)
#define BREATH_CONTROL_ERROR_STATE         (-4)
#define BREATH_PEEP_LOCK_TIME_MS           192U
#define BREATH_PRESSURE_CONTROL_HEADROOM      9.0F
#define BREATH_SIMV_ADULT_WINDOW_MS         5000U
#define BREATH_SIMV_CHILD_WINDOW_MS         1500U
#define BREATH_PSV_MIN_INSPIRATORY_TIME_MS    200U
#define BREATH_PSV_MAX_INSPIRATORY_TIME_MS   2000U
#define BREATH_VOLUME_FLOW_RISE_AREA_LOSS_MS       41.45F
#define BREATH_VOLUME_STARTUP_LOSS_TIME_ML_MS   30000.0F
#define BREATH_VOLUME_STARTUP_VOLUME_LOSS_MAX_ML    30.0F
#define BREATH_VOLUME_MIN_EFFECTIVE_FLOW_TIME_MS    1.0F
/* Initial outer-loop tuning, to be validated on the test lung. */
#define BREATH_VOLUME_FILTER_ALPHA                  0.5F
#define BREATH_VOLUME_CORRECTION_GAIN               1.0F
#define BREATH_VOLUME_STARTUP_CORRECTION_GAIN       0.8F
#define BREATH_VOLUME_CORRECTION_STEP_RATIO         0.25F
#define BREATH_VOLUME_CORRECTION_LIMIT_RATIO        0.30F
#define BREATH_VOLUME_ERROR_DEADBAND_RATIO          0.005F
/* Set to 1 to restore the legacy flow compensation path. */
#ifndef BREATH_VOLUME_FLOW_COMPENSATION_ENABLE
#define BREATH_VOLUME_FLOW_COMPENSATION_ENABLE      0
#endif
#define BREATH_VOLUME_TIME_STEP_MS                  20.0F
#define BREATH_VOLUME_TIME_LIMIT_RATIO              0.30F
#define BREATH_PRVC_PRESSURE_MARGIN_CMH2O           5.0F
#define BREATH_PRVC_STARTUP_STEP_CMH2O             10.0F
#define BREATH_PRVC_NORMAL_STEP_CMH2O               3.0F
#define BREATH_PRVC_TRIAL_PAUSE_PERCENT            10.0F
#define BREATH_PRVC_RISE_TIME_MS                    200U

/* Mode traits: engines test these behaviour bits instead of naming ventilation modes. */
#define BREATH_MODE_TRIGGER              0x0001U /* Patient pressure/flow triggers are evaluated. */
#define BREATH_MODE_APNEA                0x0002U /* Apnea Engine monitors patient effort. */
#define BREATH_MODE_TIMED_BACKUP         0x0004U /* Backup is a timed cycle restarted by every inspiration. */
#define BREATH_MODE_BACKUP_NO_CAPTURE    0x0008U /* Backup may start before expiration capture completes. */
#define BREATH_MODE_BILEVEL              0x0010U /* Timed high/low levels capped by the alarm pressure limit. */
#define BREATH_MODE_HIGH_SYNC            0x0020U /* High level may end on a flow cycle inside its sync window. */
#define BREATH_MODE_TIMED_RELEASE        0x0040U /* Levels switch only on time; release steps straight to low. */
#define BREATH_MODE_VOLUME_GUARANTEE     0x0080U /* Mandatory breaths regulate pressure to a volume target. */
#define BREATH_MODE_VOLUME_SUPPORT       0x0100U /* Support breaths regulate pressure to a volume target. */
#define BREATH_MODE_PC_TUNED             0x0200U /* Bench-tuned pressure control, plateau and latched PEEP display. */
#define BREATH_MODE_PRESSURE_HOLD        0x0400U /* Mandatory pressure plateau uses hold slope and settled latch. */
#define BREATH_MODE_SUPPORT_ONLY         0x0800U /* Plan limit caps support; PEEP shown from quiet expiration. */

typedef struct stBreathPrvcFeedback {
    float pressureCmh2o;
    float complianceMlPerCmh2o;
    float resistanceCmh2oPerLps;
    uint32_t lastSequence;
    uint8_t breathCount; /* Saturates at four, including the initial trial breath. */
    uint8_t consumed;
} stBreathPrvcFeedback;

struct stBreathResult;

typedef enum {
    BREATH_TYPE_NONE = 0,
    BREATH_TYPE_MANDATORY_PRESSURE,
    BREATH_TYPE_MANDATORY_VOLUME,
    BREATH_TYPE_SPONTANEOUS_PRESSURE_SUPPORT,
    BREATH_TYPE_COUNT,
} eBreathType;

typedef enum {
    BREATH_TRIGGER_REASON_NONE = 0,
    BREATH_TRIGGER_REASON_TIME,
    BREATH_TRIGGER_REASON_PRESSURE,
    BREATH_TRIGGER_REASON_FLOW,
    BREATH_TRIGGER_REASON_APNEA_BACKUP,
    BREATH_TRIGGER_REASON_COUNT,
} eBreathTriggerReason;

typedef enum {
    BREATH_CYCLE_TYPE_NONE = 0,
    BREATH_CYCLE_TYPE_TIME,
    BREATH_CYCLE_TYPE_FLOW,
    BREATH_CYCLE_TYPE_COUNT,
} eBreathCycleType;

typedef enum {
    BREATH_CYCLE_REASON_NONE = 0,
    BREATH_CYCLE_REASON_TIME,
    BREATH_CYCLE_REASON_FLOW,
    BREATH_CYCLE_REASON_MAX_INSPIRATORY_TIME,
    BREATH_CYCLE_REASON_PRESSURE_LIMIT,
    BREATH_CYCLE_REASON_ABORT,
    BREATH_CYCLE_REASON_COUNT,
} eBreathCycleReason;

typedef struct stBreathPlan {
    uint32_t sequence;
    uint32_t configurationSequence;
    eVentMode mode;
    eBreathType breathType;
    eBreathTriggerReason triggerReason;
    eVentTriggerType allowedTriggerType;
    float peepCmh2o;
    float inspiratoryPressureCmh2o;
    float inspiratoryFlowLpm;
    float targetTidalVolumeMl;
    float deliveryTargetMl;
    float filteredVtiMl;
    float volumeCorrectionMl;
    float fio2Percent;
    float pressureLimitCmh2o;
    /** Shared live limits; changes take effect without replacing the active plan. */
    const stVentLimitSettings *limitSettings;
    float pressureTriggerCmh2o;
    float flowTriggerLpm;
    eBreathCycleType cycleType;
    float cycleOffPercent;
    uint32_t riseTimeMs;
    uint32_t holdTimeMs;
    uint32_t minimumInspiratoryTimeMs;
    uint32_t maximumInspiratoryTimeMs;
    uint32_t expiratoryTimeMs;
    uint32_t minimumExpiratoryTimeMs;
    uint32_t apneaTimeMs;
    uint32_t backupBreathIntervalMs;
    uint32_t mandatoryIntervalMs; /* SIMV clock is independent of support breaths. */
    uint32_t syncWindowMs;
    uint8_t timeTriggerEnabled;
} stBreathPlan;

/** Return the BREATH_MODE_* traits of a mode; unknown or unimplemented modes have none.
 *  This table is the only place that maps ventilation modes to engine behaviour. */
static inline uint16_t breathSchedulerModeTraitsGet(eVentMode mode) {
    static const uint16_t lTraits[VENT_MD_COUNT] = {
        [VENT_MD_PAC] = BREATH_MODE_TRIGGER | BREATH_MODE_PC_TUNED | BREATH_MODE_PRESSURE_HOLD,
        [VENT_MD_VAC] = BREATH_MODE_TRIGGER,
        [VENT_MD_CPAP_PSV] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA | BREATH_MODE_SUPPORT_ONLY,
        [VENT_MD_PSV_ST] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA | BREATH_MODE_TIMED_BACKUP |
                           BREATH_MODE_BACKUP_NO_CAPTURE | BREATH_MODE_SUPPORT_ONLY,
        [VENT_MD_P_SIMV] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA | BREATH_MODE_PRESSURE_HOLD,
        [VENT_MD_V_SIMV] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA,
        [VENT_MD_PRVC] = BREATH_MODE_TRIGGER | BREATH_MODE_VOLUME_GUARANTEE,
        [VENT_MD_PRVC_SIMV] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA | BREATH_MODE_VOLUME_GUARANTEE,
        [VENT_MD_VS] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA | BREATH_MODE_BACKUP_NO_CAPTURE |
                       BREATH_MODE_VOLUME_SUPPORT,
        [VENT_MD_BAPAP] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA | BREATH_MODE_BILEVEL | BREATH_MODE_HIGH_SYNC,
        [VENT_MD_APRV] = BREATH_MODE_TRIGGER | BREATH_MODE_APNEA | BREATH_MODE_BILEVEL | BREATH_MODE_TIMED_RELEASE,
    };

    return ((unsigned int)mode < (unsigned int)VENT_MD_COUNT) ? lTraits[mode] : 0U;
}

/** Return 1 when every bit in traits is set for the plan's mode. */
static inline uint8_t breathPlanHasTraits(const stBreathPlan *plan, uint16_t traits) {
    return (uint8_t)((breathSchedulerModeTraitsGet(plan->mode) & traits) == traits);
}

/** Identify a regular mandatory-pressure breath, excluding support and apnea backup. */
static inline uint8_t breathPlanIsRegularPressure(const stBreathPlan *plan) {
    return (uint8_t)(plan->breathType == BREATH_TYPE_MANDATORY_PRESSURE &&
        plan->triggerReason != BREATH_TRIGGER_REASON_APNEA_BACKUP);
}

/** Identify the high level that may flow-cycle early, excluding low-level PSV and apnea backup. */
static inline uint8_t breathPlanIsBapapHigh(const stBreathPlan *plan) {
    return (uint8_t)(breathPlanHasTraits(plan, BREATH_MODE_HIGH_SYNC) && breathPlanIsRegularPressure(plan));
}

/** Identify normal high-level pressure holds, excluding apnea backup. */
static inline uint8_t breathPlanIsHighLevel(const stBreathPlan *plan) {
    return (uint8_t)(breathPlanHasTraits(plan, BREATH_MODE_BILEVEL) && breathPlanIsRegularPressure(plan));
}

/** Identify volume-guaranteed mandatory breaths, excluding SIMV support and apnea backup. */
static inline uint8_t breathPlanIsPrvc(const stBreathPlan *plan) {
    return (uint8_t)(breathPlanHasTraits(plan, BREATH_MODE_VOLUME_GUARANTEE) &&
        (plan->breathType == BREATH_TYPE_MANDATORY_VOLUME || plan->breathType == BREATH_TYPE_MANDATORY_PRESSURE) &&
        plan->triggerReason != BREATH_TRIGGER_REASON_APNEA_BACKUP);
}

/** Identify normal volume-adaptive breaths; apnea targets remain independent. */
static inline uint8_t breathPlanIsVolumeAdaptive(const stBreathPlan *plan) {
    return (uint8_t)(breathPlanIsPrvc(plan) || (breathPlanHasTraits(plan, BREATH_MODE_VOLUME_SUPPORT) &&
        plan->breathType == BREATH_TYPE_SPONTANEOUS_PRESSURE_SUPPORT &&
        plan->triggerReason != BREATH_TRIGGER_REASON_APNEA_BACKUP));
}

typedef struct stBreathVolumeFeedback {
    float filteredVtiMl;
    float filteredAppliedCorrectionMl;
    float correctionMl;
    float pressureLimitCmh2o;
    uint32_t lastSequence;
    uint8_t initialized;
    uint8_t consumed;
} stBreathVolumeFeedback;

/** Clear VAC/PRVC/VS learning after stop, settings changes or sensor re-zeroing. */
void breathSchedulerVolumeReset(void);

/** Consume one completed proximal VTI in VentTask before loading the next plan. */
void breathSchedulerVolumeFeedback(const stBreathPlan *plan, float vtiMl, uint8_t valid);

/** Consume one completed PRVC/VS result in VentTask before selecting the next plan. */
void breathSchedulerPrvcFeedback(const stBreathPlan *plan, const struct stBreathResult *result);

/** Configure the scheduler and leave it idle. */
int8_t breathSchedulerInit(void);

/** Start ventilation with the selected mode settings. */
int8_t breathSchedulerStart(eVentMode mode);

/** Stop ventilation immediately. */
int8_t breathSchedulerStop(void);

/** Set a ventilation mode directly for the venttest console command. */
int8_t breathSchedulerTestModeSet(uint8_t mode);

/** Set the running state directly for the venttest console command. */
int8_t breathSchedulerTestRunSet(uint8_t run);

/** Get the currently configured ventilation mode. */
eVentMode breathSchedulerModeGet(void);

/** Return the live apnea alarm interval used by the Apnea Engine for a mode. */
uint32_t breathSchedulerApneaAlarmMsGet(eVentMode mode);

/** Return 0 when the mode's live settings disable apnea backup breaths, otherwise 1. */
uint8_t breathSchedulerApneaBackupEnabledGet(eVentMode mode);

/** Return 1 while ventilation is running, otherwise 0. */
uint8_t breathSchedulerRunningGet(void);

/** Return the sequence incremented on each stopped-to-running transition. */
uint32_t breathSchedulerRunSequenceGet(void);

/** Apply the latest settings for the selected ventilation mode. */
int8_t breathSchedulerSettingsUpdate(eVentMode mode);

/** Select and copy the next breath plan for the supplied trigger reason. */
int8_t breathSchedulerNextPlanGet(eBreathTriggerReason triggerReason, stBreathPlan *plan);

/** Select a SIMV pressure-support breath while preserving the patient trigger reason. */
int8_t breathSchedulerSupportPlanGet(eBreathTriggerReason triggerReason, stBreathPlan *plan);

/** Apply live setting changes to the next-breath template. */
void breathSchedulerProcess(void);

#ifdef __cplusplus
}
#endif

#endif /* USER_APP_VENTLOGIC_BREATHSCHEDULER_H */
/**************************End of file********************************/
