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
 * @warning Read this before reaching for it as a performance tool: the link
 * is a 1.8-2 Mbaud stop-and-wait UART (1,843,200 baud with the stock module,
 * 2,000,000 with Flipware's VGM firmware), roughly 20-100x slower per byte
 * than running the same work on the Flipper's own CPU for straightforward
 * per-byte tasks (CRC, hashing, compression). It only pays off for tasks
 * with a small job/result and a large amount of compute per byte
 * transferred (e.g. keyspace search). CoprocTaskCrc32 in particular is
 * wired up purely to exercise the pipeline end-to-end, not as a speed win.
 */
#pragma once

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
    /** Reserved: the VGM firmware already uses id 3 for HID inject
     * (COPROC_TASK_HID_INJECT). No Flipper-side caller yet; no local fallback. */
    CoprocTaskHidInject = 3,
    /** Remote GPIO expander on the VGM breakout, see CoprocGpioOp. No local
     * fallback: coproc_run() returns false when no module answers. */
    CoprocTaskGpio = 4,
    CoprocTaskCount,
} CoprocTaskType;

/**
 * @brief Capability hello task type and wire format constants.
 *
 * Sent by a Flipware-compatible expansion module as an unsolicited
 * ExpansionFrameTypeCoproc result frame (job_id = 0, task_type =
 * COPROC_TASK_HELLO, flags = First | Last) after baud-rate negotiation:
 *
 *   [0]      u8  protocol_version  (>= COPROC_PROTOCOL_VERSION)
 *   [1]      u8  fw_major
 *   [2]      u8  fw_minor
 *   [3]      u8  fw_patch
 *   [4..7]   u32 task_mask (LE)    bit N set => CoprocTaskType N supported
 *   [8..9]   u16 max_payload (LE)  maximum reassembled message size in bytes
 *   [10..11] u16 reserved (LE)     0
 *   [12..15] u32 baud_rate (LE)    optional; negotiated link baud rate
 */
#define COPROC_TASK_HELLO       (0xFFU)
#define COPROC_PROTOCOL_VERSION (2U)
#define COPROC_HELLO_MIN_SIZE   (12U)
#define COPROC_HELLO_FULL_SIZE  (16U)

typedef struct {
    uint8_t protocol_version;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint32_t task_mask;
    uint16_t max_payload;
    uint16_t reserved;
    uint32_t baud_rate;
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
 * LED, so the module's LED status code may overwrite them.
 *
 * Keep in sync with app/coproc_gpio.h in the VGM firmware.
 */
#define COPROC_GPIO_RECORD_SIZE (3U)

typedef enum {
    CoprocGpioOpMode = 0, /**< arg: CoprocGpioMode */
    CoprocGpioOpWrite = 1, /**< arg: 0 = low, else high. Pin must be in output mode. */
    CoprocGpioOpRead = 2, /**< value: 0 or 1 */
    CoprocGpioOpAdc = 3, /**< value: raw 12-bit sample, 3.3 V full scale. Pins 26-29 only. */
} CoprocGpioOp;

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
 * module, send error, timeout, or the module reporting an error) falls back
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
