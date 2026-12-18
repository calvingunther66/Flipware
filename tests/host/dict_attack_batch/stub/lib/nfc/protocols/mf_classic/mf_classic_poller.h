#pragma once

typedef enum {
    MfClassicNestedPhaseNone,
    MfClassicNestedPhaseAnalyzePRNG,
    MfClassicNestedPhaseDictAttack,
    MfClassicNestedPhaseDictAttackVerify,
    MfClassicNestedPhaseDictAttackResume,
    MfClassicNestedPhaseCalibrate,
    MfClassicNestedPhaseRecalibrate,
    MfClassicNestedPhaseCollectNtEnc,
    MfClassicNestedPhaseFinished,
} MfClassicNestedPhase;

typedef enum {
    MfClassicPrngTypeUnknown,
    MfClassicPrngTypeNoTag,
    MfClassicPrngTypeWeak,
    MfClassicPrngTypeHard,
} MfClassicPrngType;

typedef enum {
    MfClassicBackdoorUnknown,
    MfClassicBackdoorNone,
    MfClassicBackdoorAuth1,
    MfClassicBackdoorAuth2,
    MfClassicBackdoorAuth3,
} MfClassicBackdoor;
