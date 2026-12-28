#pragma once
/*
 * The jobs of CoprocTaskBench. Must match app/bench/bench_job.h in the VGM
 * firmware, which also describes the arguments of each job.
 */

#define BENCH_LINK_VERSION 1

typedef enum {
    BenchLinkInfo = 0x00,
    BenchLinkLogicStart = 0x01,
    BenchLinkLogicStatus = 0x02,
    BenchLinkLogicStop = 0x03,
    BenchLinkLogicRead = 0x04,
    BenchLinkLogicFree = 0x05,
    BenchLinkScopeStart = 0x10,
    BenchLinkScopeRead = 0x11,
    BenchLinkScopeStop = 0x12,
    BenchLinkGenPwm = 0x20,
    BenchLinkGenPattern = 0x21,
    BenchLinkGenUart = 0x22,
    BenchLinkGenI2c = 0x23,
    BenchLinkGenSpi = 0x24,
    BenchLinkGenReplay = 0x25,
    BenchLinkGenStop = 0x26,
    BenchLinkGenStatus = 0x27,
    BenchLinkScreen = 0x30,
    BenchLinkScreenKey = 0x31,
} BenchLinkOp;

typedef enum {
    BenchLinkOk = 0,
    BenchLinkBadRequest = 1,
    BenchLinkBusy = 2, // PulseView has the analyzer, or no hardware is free
    BenchLinkBadRate = 3,
    BenchLinkNoMemory = 4,
    BenchLinkBadState = 5,
    // Ours: the job didn't get there or back
    BenchLinkLost = 0xFF,
} BenchLinkStatus;

#define BENCH_LINK_LOOP       0x01
#define BENCH_LINK_OPEN_DRAIN 0x02
#define BENCH_LINK_INVERTED   0x04

typedef enum {
    BenchStateIdle,
    BenchStateArmed, // waiting for the trigger
    BenchStateRunning,
    BenchStateDone,
    BenchStateFailed,
} BenchState;

// What BenchLinkScreenKey takes
typedef enum {
    BenchScreenKeyUp = 1,
    BenchScreenKeyDown,
    BenchScreenKeyLeft,
    BenchScreenKeyRight,
    BenchScreenKeyTrigger,
    BenchScreenKeyHold,
} BenchScreenKey;

#define BENCH_CHANNELS 11
#define BENCH_ANALOG   4 // GPIO 26-29, which are channels 4-7
