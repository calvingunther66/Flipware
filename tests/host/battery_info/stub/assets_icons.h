#pragma once

#include <stdint.h>

typedef struct Icon {
    uint8_t width;
    uint8_t height;
    const uint8_t* pixels; /* 1 byte per pixel (0 or 1), width * height, optional */
} Icon;

extern const Icon I_BatteryBody_52x28;
extern const Icon I_FaceCharging_29x14;
extern const Icon I_FaceConfused_29x14;
extern const Icon I_FaceNopower_29x14;
extern const Icon I_FaceNormal_29x14;
extern const Icon I_Battery_16x16;
extern const Icon I_Temperature_16x16;
extern const Icon I_Voltage_16x16;
extern const Icon I_Health_16x16;
extern const Icon I_ButtonLeft_4x7;
extern const Icon I_ButtonRight_4x7;
