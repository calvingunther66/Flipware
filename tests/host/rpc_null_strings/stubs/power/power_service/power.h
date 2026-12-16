#pragma once

#define RECORD_POWER "power"

typedef struct Power Power;

typedef enum {
    PowerBootModeNormal = 0,
    PowerBootModeDfu = 1,
    PowerBootModeUpdateStart = 2,
} PowerBootMode;

void power_reboot(Power* power, PowerBootMode mode);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);
