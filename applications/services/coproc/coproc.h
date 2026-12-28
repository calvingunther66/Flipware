/**
 * @file coproc.h
 * @brief Compute-offload coprocessor service.
 *
 * Dispatches small, well-defined tasks to a connected expansion module's own
 * microcontroller (e.g. the Video Game Module's RP2040) over the expansion
 * link's Coproc channel (@see expansion_protocol.h), with automatic fallback
 * to a locally-registered software implementation whenever no module is
 * connected or the task isn't supported.
 *
 * The module can also send events of its own accord (pin edges, keys typed into
 * the desktop...), see coproc_events_enable().
 *
 * @warning Read this before reaching for it as a performance tool: the link is
 * a 2 Mbaud UART, so a byte takes at least 5 us to cross it, 320 cycles of the
 * Flipper's own CPU. Work that takes less than that per byte (CRC, hashing,
 * unpacking) is faster done locally. Offloading pays off for a small job or
 * result with much computing behind it.
 */
#pragma once

#include <core/pubsub.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief FURI record key to access the coproc object.
 */
#define RECORD_COPROC "coproc"

/**
 * @brief Coproc opaque type declaration.
 */
typedef struct Coproc Coproc;

/**
 * @brief Enumeration of supported task types.
 *
 * When a Flipware-compatible expansion module connects, it announces its
 * capabilities via a COPROC_TASK_HELLO frame (protocol v2), reporting its
 * firmware version, protocol version, and a bitmask of supported tasks.
 * coproc_supports() checks that negotiated bitmask rather than assuming
 * every connected module supports all tasks, keeping full backward
 * compatibility with stock VGM firmware 0.1.0.
 */
typedef enum {
    CoprocTaskCrc32, /**< CRC-32, IEEE 802.3 polynomial. Pipeline smoke test; not a speed win, see warning above. */
    CoprocTaskCompressHeatshrink, /**< Heatshrink LZSS compression. */
    CoprocTaskDecompressHeatshrink, /**< Heatshrink LZSS decompression. */
    /** Type and point through the module's own USB port, see CoprocHidCmd.
     * Events: what is typed and pointed at in the VGM desktop's viewer. */
    CoprocTaskHidInject = 3,
    /** Remote GPIO expander on the VGM breakout, see CoprocGpioOp.
     * Events: pin edges. */
    CoprocTaskGpio = 4,
    /** Used by coproc_events_enable(). Events: job progress,
     * [u16 job_id LE][u8 percent]. */
    CoprocTaskEvents = 5,
    CoprocTaskMotion = 6, /**< Reserved. */
    /** PWM, I2C, SPI and a UART on the VGM breakout, see coproc_bus.h.
     * Events: what the UART receives. */
    CoprocTaskBus = 7,
    CoprocTaskBench = 8, /**< Reserved. */
    CoprocTaskDesktop = 9, /**< Reserved. */
    /* The tasks from CoprocTaskHidInject on act on the module's hardware and
     * have no local fallback: coproc_run() returns false without a module. */
    CoprocTaskCount,
} CoprocTaskType;

/**
 * @brief Capability hello task type and wire format constants.
 *
 * Sent by a Flipware-compatible expansion module as an unsolicited
 * ExpansionFrameTypeCoproc result frame (job_id = 0, task_type =
 * COPROC_TASK_HELLO, flags = First | Last) after baud-rate negotiation.
 * The payload is CoprocCapabilities, little-endian; baud_rate may be missing.
 */
#define COPROC_TASK_HELLO       (0xFFU)
#define COPROC_PROTOCOL_VERSION (2U)
#define COPROC_HELLO_MIN_SIZE   (12U)
#define COPROC_HELLO_FULL_SIZE  (16U)

/** @brief CoprocCapabilities::features bits */
#define COPROC_FEATURE_EVENTS (1U << 0) /**< Sends events. */
#define COPROC_FEATURE_WINDOW (1U << 1) /**< CoprocCapabilities::window counts. */

/** @brief What the connected module can do. */
typedef struct {
    uint8_t
        protocol_version; /**< 1: a module from before the hello, see coproc_get_capabilities() */
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint32_t task_mask; /**< Bit N set: CoprocTaskType N is supported. */
    uint16_t max_payload; /**< Biggest job or result, in bytes. */
    uint8_t window; /**< Coproc chunks that it takes unconfirmed. */
    uint8_t features; /**< COPROC_FEATURE_* bits. */
    uint32_t baud_rate; /**< Of the link. */
} CoprocCapabilities;

/**
 * @brief CoprocTaskGpio wire format.
 *
 * Input: one or more records of COPROC_GPIO_RECORD_SIZE bytes,
 * [u8 CoprocGpioOp][u8 pin][u8 arg]. Output: one record of the same size per
 * input record, in order, [u8 CoprocGpioStatus][u16 value LE].
 *
 * Pins are RP2040 GPIO numbers. The module only accepts its breakout pins,
 * GPIO 16, 17 and 21-29 (ADC on 26-29), and refuses any other pin per record
 * with CoprocGpioStatusBadPin. GPIO 21, 24 and 25 also drive the VGM's RGB
 * LED, which stays off a pin once its mode has been set.
 *
 * Keep in sync with app/coproc_gpio.h in the VGM firmware.
 */
#define COPROC_GPIO_RECORD_SIZE (3U)

typedef enum {
    CoprocGpioOpMode = 0, /**< arg: CoprocGpioMode */
    CoprocGpioOpWrite = 1, /**< arg: 0 = low, else high. Pin must be in output mode. */
    CoprocGpioOpRead = 2, /**< value: 0 or 1 */
    CoprocGpioOpAdc = 3, /**< value: raw 12-bit sample, 3.3 V full scale. Pins 26-29 only. */
    CoprocGpioOpEdge = 4, /**< arg: CoprocGpioEdge bits to send events for, 0 = none. */
} CoprocGpioOp;

typedef enum {
    CoprocGpioEdgeRise = (1 << 0),
    CoprocGpioEdgeFall = (1 << 1),
} CoprocGpioEdge;

/**
 * @brief Records of a CoprocTaskGpio event, oldest first:
 * [u8 pin][u8 level after the edge][u32 time LE], in microseconds of the
 * module's own clock. Pin COPROC_GPIO_EDGE_LOST: edges were lost here.
 */
#define COPROC_GPIO_EDGE_RECORD_SIZE (6U)
#define COPROC_GPIO_EDGE_LOST        (0xFFU)

typedef enum {
    CoprocGpioModeInput = 0,
    CoprocGpioModeOutput = 1,
    CoprocGpioModePullUp = 2,
    CoprocGpioModePullDown = 3,
} CoprocGpioMode;

typedef enum {
    CoprocGpioStatusOk = 0,
    CoprocGpioStatusBadPin = 1, /**< Not a breakout pin, refused. */
    CoprocGpioStatusBadOp = 2,
    CoprocGpioStatusBadArg = 3,
    CoprocGpioStatusNoAdc = 4, /**< ADC on a pin without an ADC channel. */
    CoprocGpioStatusNotOutput = 5, /**< Write to a pin that isn't in output mode. */
} CoprocGpioStatus;

/**
 * @brief CoprocTaskHidInject wire format.
 *
 * Input: records of [u8 CoprocHidCmd][u16 payload length LE][payload]. Output:
 * one byte, 0 if a computer has taken all of it. Records of an unknown type
 * are skipped. coproc_hid.h has functions that make these.
 *
 * Keep in sync with app/coproc_hid.h in the VGM firmware.
 */
typedef enum {
    CoprocHidCmdKeyPress = 0x01, /**< u16 HID keyboard usage */
    CoprocHidCmdKeyRelease = 0x02, /**< u16 HID keyboard usage */
    CoprocHidCmdMouseMove = 0x04, /**< i8 dx, i8 dy */
    CoprocHidCmdMouseButton = 0x05, /**< u8 button (0 left, 1 right, 2 middle), u8 down */
    CoprocHidCmdMouseScroll = 0x06, /**< i8 delta */
    CoprocHidCmdConsumerPress = 0x07, /**< u16 HID consumer usage */
    CoprocHidCmdReleaseAll = 0x08, /**< none */
    CoprocHidCmdConsumerRelease = 0x09, /**< u16 HID consumer usage */
    CoprocHidCmdStatus = 0x0A, /**< none; fails the job if no computer is attached */
    CoprocHidCmdLeds =
        0x0B, /**< none; adds a byte to the output: bit 0 Num, 1 Caps, 2 Scroll Lock */
} CoprocHidCmd;

/**
 * @brief Local fallback implementation function type.
 *
 * Same buffer-in/buffer-out shape as the offloaded task itself.
 *
 * @param[in] input pointer to the task input.
 * @param[in] input_size size of the task input, in bytes.
 * @param[out] output pointer to the caller-allocated output buffer.
 * @param[in,out] output_size capacity of the output buffer on entry, actual result size on exit.
 * @param[in,out] context pointer to a user-defined object, as passed to coproc_register_fallback().
 * @returns true on success.
 */
typedef bool (*CoprocFallbackFn)(
    const uint8_t* input,
    size_t input_size,
    uint8_t* output,
    size_t* output_size,
    void* context);

/**
 * @brief Check whether an expansion module is connected and reachable for offload.
 *
 * @param[in,out] instance pointer to the Coproc instance.
 * @returns true if a module is connected.
 */
bool coproc_is_available(Coproc* instance);

/**
 * @brief Check whether the connected module (if any) supports the given task.
 *
 * @param[in,out] instance pointer to the Coproc instance.
 * @param[in] task task type to check.
 * @returns true if a module is connected and would be attempted for this task.
 */
bool coproc_supports(Coproc* instance, CoprocTaskType task);

/**
 * @brief Get what the connected module can do.
 *
 * A module that uses 2,000,000 baud without having said hello has Flipware's
 * firmware from before protocol version 2: protocol_version is 1 then, and
 * coproc_module_is_outdated() says true.
 *
 * @param[in,out] instance pointer to the Coproc instance.
 * @param[out] out filled in on success.
 * @returns false if no module is connected, or one that doesn't take jobs
 *          (with the stock firmware, for example).
 */
bool coproc_get_capabilities(Coproc* instance, CoprocCapabilities* out);

/**
 * @brief Check whether the module's Flipware firmware is too old for this
 * Flipper's firmware, so that the user should update it.
 *
 * @param[in,out] instance pointer to the Coproc instance.
 * @returns false also if there is no module, or one with the stock firmware.
 */
bool coproc_module_is_outdated(Coproc* instance);

/**
 * @brief A message that the module sent of its own accord.
 *
 * task_type is a CoprocTaskType, whose description says what is in `data`.
 * COPROC_TASK_HELLO: a module has connected and `data` is its
 * CoprocCapabilities. A module that restarted has forgotten which events were
 * enabled, so call coproc_events_enable() again then (from another thread).
 */
typedef struct {
    uint8_t task_type;
    const uint8_t* data; /**< Only valid during the callback. */
    size_t data_size;
} CoprocEvent;

/**
 * @brief Get the pubsub that publishes CoprocEvent.
 *
 * The callbacks run on the thread that serves the link. Copy what you need and
 * return quickly, and don't call into coproc.h from there.
 */
FuriPubSub* coproc_get_pubsub(Coproc* instance);

/**
 * @brief Ask for a task's events, or stop asking.
 *
 * Counted: call it once with true and once with false. Without a module it
 * still counts; see COPROC_TASK_HELLO in CoprocEvent for when one comes.
 *
 * @param[in,out] instance pointer to the Coproc instance.
 * @param[in] task the task whose events are wanted.
 * @param[in] enable whether they are.
 * @returns true if a connected module now sends them. Always false with
 *          enable = false.
 */
bool coproc_events_enable(Coproc* instance, CoprocTaskType task, bool enable);

/**
 * @brief Register (or replace) the local software fallback for a task type.
 *
 * @param[in,out] instance pointer to the Coproc instance.
 * @param[in] task task type to register a fallback for.
 * @param[in] fn pointer to the fallback function, or NULL to unregister.
 * @param[in] context pointer to a user-defined object, passed to the fallback function.
 */
void coproc_register_fallback(
    Coproc* instance,
    CoprocTaskType task,
    CoprocFallbackFn fn,
    void* context);

/**
 * @brief Run a task, offloading to the connected module if possible.
 *
 * Blocks the calling thread. If a module is connected, attempts to offload
 * the task and waits up to timeout_ms for a result; on any failure (no
 * module, a job bigger than it takes, send error, timeout, or the module reporting an error) falls back
 * to the registered local implementation for this task, if any, with no
 * further time limit of its own.
 *
 * @param[in,out] instance pointer to the Coproc instance.
 * @param[in] task task type to run.
 * @param[in] input pointer to the task input.
 * @param[in] input_size size of the task input, in bytes.
 * @param[out] output pointer to the caller-allocated output buffer.
 * @param[in,out] output_size capacity of the output buffer on entry, actual result size on exit.
 * @param[in] timeout_ms maximum time to wait for an offloaded result before falling back, in milliseconds.
 * @param[out] was_offloaded if non-NULL, set to true if this specific call actually completed via the
 * module, false if it used the local fallback (or failed before reaching either) - reflects what
 * happened for THIS call, not just current module connectivity.
 * @returns true on success (offloaded or via fallback), false if both were unavailable or failed.
 */
bool coproc_run(
    Coproc* instance,
    CoprocTaskType task,
    const uint8_t* input,
    size_t input_size,
    uint8_t* output,
    size_t* output_size,
    uint32_t timeout_ms,
    bool* was_offloaded);

#ifdef __cplusplus
}
#endif
