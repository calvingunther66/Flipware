#include "../cli_main_commands.h"
#include "vgm_la.h"

#include <furi.h>
#include <furi_hal.h>
#include <coproc/coproc.h>
#include <coproc/coproc_bus.h>
#include <lib/toolbox/args.h>
#include <lib/toolbox/compress.h>
#include <lib/toolbox/crc32_calc.h>
#include <lib/toolbox/cli/cli_ansi.h>
#include <lib/toolbox/strint.h>
#include <mbedtls/sha256.h>

// `vgm` CLI: tells about the Video Game Module and drives its breakout pins,
// with CoprocTaskGpio and CoprocTaskBus. The pins are passed through unchecked
// on purpose: the module's whitelist is what refuses them, so a refused pin
// here proves that check works.

#define COPROC_CLI_GPIO_TIMEOUT_MS (500UL)

static void coproc_cli_print_usage(void) {
    printf("Usage:\r\n"
           "vgm info\r\n"
           "vgm gpio <pin> <mode <in|out|up|down>|write <0|1>|read|adc|watch>\r\n"
           "vgm gpio all\r\n"
           "vgm pwm <pin> <Hz> <duty, 0-100>\r\n"
           "vgm i2c <sda> <scl> scan\r\n"
           "vgm i2c <sda> <scl> read <address> <register> <count>\r\n"
           "vgm i2c <sda> <scl> write <address> <byte>...\r\n"
           "vgm spi <sck> <mosi> <miso> <cs> <mode> <Hz> <bytes to read> [byte to write]...\r\n"
           "vgm uart <tx> <rx> <baud>\r\n"
           "vgm release <pin>\r\n"
           "vgm la [samples per second] [samples]\r\n"
           "vgm speed\r\n"
           "  pin: 16, 17, 21-29 (ADC: 26-29; I2C: 16/17, 22/23, 24/25, 26/27, 28/29)\r\n"
           "  Numbers can be decimal or 0x.. ; a pin that SPI doesn't use is -\r\n");
}

static void coproc_cli_info(void) {
    Coproc* coproc = furi_record_open(RECORD_COPROC);
    CoprocCapabilities caps;
    if(!coproc_is_available(coproc)) {
        printf("VGM: not attached\r\n");
    } else if(!coproc_get_capabilities(coproc, &caps)) {
        printf("VGM: stock fw (no coproc)\r\n");
    } else {
        if(coproc_module_is_outdated(coproc)) {
            printf("VGM: Flipware, too old for this firmware: please update it\r\n");
        } else {
            printf("VGM: Flipware %u.%u.%u\r\n", caps.fw_major, caps.fw_minor, caps.fw_patch);
        }
        printf(
            "Link: protocol v%u, %lu baud, window %u, events %s\r\n"
            "Jobs: tasks 0x%lx, up to %u bytes\r\n",
            caps.protocol_version,
            (unsigned long)caps.baud_rate,
            caps.window,
            (caps.features & COPROC_FEATURE_EVENTS) ? "yes" : "no",
            (unsigned long)caps.task_mask,
            caps.max_payload);
    }
    furi_record_close(RECORD_COPROC);
}

// ---- Which jobs are quicker on the module? ----

// As much as fits a message, and its result with it
#define COPROC_CLI_SPEED_SIZE   (4000U)
#define COPROC_CLI_SPEED_ROUNDS (4U)

typedef struct {
    Coproc* coproc;
    uint8_t* input;
    uint8_t* packed;
    uint8_t* output;
    size_t packed_size;
} CoprocCliSpeed;

static bool coproc_cli_speed_crc32(CoprocCliSpeed* speed, size_t size) {
    const uint32_t crc = crc32_calc_buffer(0, speed->input, size);
    memcpy(speed->output, &crc, sizeof(crc));
    return true;
}

static bool coproc_cli_speed_sha256(CoprocCliSpeed* speed, size_t size) {
    mbedtls_sha256_context context;
    mbedtls_sha256_init(&context);
    const bool ok = !mbedtls_sha256_starts(&context, 0) &&
                    !mbedtls_sha256_update(&context, speed->input, size) &&
                    !mbedtls_sha256_finish(&context, speed->output);
    mbedtls_sha256_free(&context);
    return ok;
}

static bool coproc_cli_speed_heatshrink(CoprocCliSpeed* speed, size_t size, bool pack) {
    Compress* compress =
        compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    const size_t capacity = COPROC_CLI_SPEED_SIZE + 16;
    size_t result = 0;
    const bool ok =
        pack ? compress_encode(compress, speed->input, size, speed->packed, capacity, &result) :
               compress_decode(compress, speed->packed, size, speed->output, capacity, &result);
    compress_free(compress);
    if(ok && pack) speed->packed_size = result;
    return ok;
}

static bool coproc_cli_speed_compress(CoprocCliSpeed* speed, size_t size) {
    return coproc_cli_speed_heatshrink(speed, size, true);
}

static bool coproc_cli_speed_decompress(CoprocCliSpeed* speed, size_t size) {
    return coproc_cli_speed_heatshrink(speed, size, false);
}

static bool coproc_cli_speed_job(
    CoprocCliSpeed* speed,
    CoprocTaskType task,
    const uint8_t* input,
    size_t size) {
    size_t result_size = COPROC_CLI_SPEED_SIZE + 16;
    bool offloaded = false;
    return coproc_run(
               speed->coproc, task, input, size, speed->output, &result_size, 2000, &offloaded) &&
           offloaded;
}

// In microseconds for one round; 0 if it failed
static uint32_t coproc_cli_speed_time(uint32_t start) {
    const uint32_t cycles = DWT->CYCCNT - start;
    const uint32_t time = cycles / furi_hal_cortex_instructions_per_microsecond();
    return MAX(time / COPROC_CLI_SPEED_ROUNDS, 1UL);
}

static void coproc_cli_speed_print(uint32_t microseconds) {
    if(microseconds) {
        printf(
            "%5lu.%02lu ms",
            (unsigned long)microseconds / 1000,
            (unsigned long)microseconds % 1000 / 10);
    } else {
        printf("%11s", "-");
    }
}

static void coproc_cli_speed(void) {
    static const struct {
        const char* name;
        bool (*local)(CoprocCliSpeed* speed, size_t size);
        CoprocTaskType task; // COUNT: the module doesn't do it
    } jobs[] = {
        {"CRC-32", coproc_cli_speed_crc32, CoprocTaskCrc32},
        {"Compress", coproc_cli_speed_compress, CoprocTaskCompressHeatshrink},
        {"Decompress", coproc_cli_speed_decompress, CoprocTaskDecompressHeatshrink},
        {"SHA-256", coproc_cli_speed_sha256, CoprocTaskCount},
    };

    CoprocCliSpeed speed = {.coproc = furi_record_open(RECORD_COPROC)};
    speed.input = malloc(COPROC_CLI_SPEED_SIZE);
    speed.packed = malloc(COPROC_CLI_SPEED_SIZE + 16);
    speed.output = malloc(COPROC_CLI_SPEED_SIZE + 16);
    // Like a file of text: words that come again, and numbers that don't
    uint32_t random = 1;
    for(size_t i = 0; i < COPROC_CLI_SPEED_SIZE; i++) {
        static const char text[] = "Frequency: 433920000 Preset: FuriHalSubGhzPresetOok650Async ";
        random = random * 1103515245UL + 12345UL;
        speed.input[i] = i % 100 < 70 ? text[i % (sizeof(text) - 1)] : '0' + (random >> 16) % 10;
    }

    const bool module = coproc_supports(speed.coproc, CoprocTaskCrc32);
    printf("%u bytes      Flipper        VGM\r\n", COPROC_CLI_SPEED_SIZE);
    uint32_t link = 0; // What the bytes alone take
    for(size_t i = 0; i < COUNT_OF(jobs); i++) {
        const bool unpack = jobs[i].task == CoprocTaskDecompressHeatshrink;
        const size_t size = unpack ? speed.packed_size : COPROC_CLI_SPEED_SIZE;
        const uint8_t* input = unpack ? speed.packed : speed.input;

        bool ok = true;
        uint32_t start = DWT->CYCCNT;
        for(size_t round = 0; round < COPROC_CLI_SPEED_ROUNDS; round++) {
            ok = ok && jobs[i].local(&speed, size);
        }
        const uint32_t local = ok ? coproc_cli_speed_time(start) : 0;

        uint32_t remote = 0;
        if(module && jobs[i].task != CoprocTaskCount) {
            start = DWT->CYCCNT;
            for(size_t round = 0; round < COPROC_CLI_SPEED_ROUNDS; round++) {
                ok = ok && coproc_cli_speed_job(&speed, jobs[i].task, input, size);
            }
            remote = ok ? coproc_cli_speed_time(start) : 0;
            if(jobs[i].task == CoprocTaskCrc32) link = remote;
        }

        printf("%-10s", jobs[i].name);
        coproc_cli_speed_print(local);
        if(jobs[i].task == CoprocTaskCount && link) {
            // The module would need the same bytes, so it can't be quicker than this
            printf("  over");
            coproc_cli_speed_print(link);
        } else {
            coproc_cli_speed_print(remote);
        }
        if(local && remote) printf("  %s", remote < local ? "the VGM wins" : "the Flipper wins");
        printf("\r\n");
    }

    if(module) {
        // A job with next to no bytes: what every job costs
        const uint8_t record[COPROC_GPIO_RECORD_SIZE] = {CoprocGpioOpRead, 16, 0};
        bool ok = true;
        const uint32_t start = DWT->CYCCNT;
        for(size_t round = 0; round < COPROC_CLI_SPEED_ROUNDS * 8; round++) {
            ok = ok && coproc_cli_speed_job(&speed, CoprocTaskGpio, record, sizeof(record));
        }
        printf("Smallest job");
        coproc_cli_speed_print(ok ? coproc_cli_speed_time(start) / 8 : 0);
        printf("\r\n");
    } else {
        printf("VGM: %s\r\n", coproc_bus_status_text(CoprocBusStatusNoModule));
    }

    free(speed.output);
    free(speed.packed);
    free(speed.input);
    furi_record_close(RECORD_COPROC);
}

static const char* const coproc_cli_gpio_errors[] = {
    [CoprocGpioStatusBadPin] = "not a VGM breakout pin",
    [CoprocGpioStatusBadOp] = "unknown op",
    [CoprocGpioStatusBadArg] = "bad argument",
    [CoprocGpioStatusNoAdc] = "pin has no ADC (26-29 only)",
    [CoprocGpioStatusNotOutput] = "pin is not an output (vgm gpio <pin> mode out)",
};

static bool coproc_cli_parse_mode(const char* word, uint8_t* mode) {
    if(!strcmp(word, "in") || !strcmp(word, "input")) {
        *mode = CoprocGpioModeInput;
    } else if(!strcmp(word, "out") || !strcmp(word, "output")) {
        *mode = CoprocGpioModeOutput;
    } else if(!strcmp(word, "up") || !strcmp(word, "pullup") || !strcmp(word, "pull-up")) {
        *mode = CoprocGpioModePullUp;
    } else if(!strcmp(word, "down") || !strcmp(word, "pulldown") || !strcmp(word, "pull-down")) {
        *mode = CoprocGpioModePullDown;
    } else {
        return false;
    }
    return true;
}

// Sends one record. On success the module has answered it, `value` holds what
// it said, and it is this function that reports anything else.
static bool coproc_cli_gpio_run(Coproc* coproc, const uint8_t* record, uint16_t* value) {
    const uint8_t pin = record[1];
    uint8_t result[COPROC_GPIO_RECORD_SIZE] = {0};
    size_t result_size = sizeof(result);
    if(!coproc_is_available(coproc)) {
        printf("VGM: not attached\r\n");
        return false;
    }
    if(!coproc_supports(coproc, CoprocTaskGpio)) {
        printf("VGM: no GPIO coproc (install Flipware VGM fw)\r\n");
        return false;
    }
    if(!coproc_run(
           coproc,
           CoprocTaskGpio,
           record,
           COPROC_GPIO_RECORD_SIZE,
           result,
           &result_size,
           COPROC_CLI_GPIO_TIMEOUT_MS,
           NULL) ||
       result_size != COPROC_GPIO_RECORD_SIZE) {
        printf("VGM: GPIO request timed out\r\n");
        return false;
    }

    const uint8_t status = result[0];
    if(status != CoprocGpioStatusOk) {
        if(status < COUNT_OF(coproc_cli_gpio_errors) && coproc_cli_gpio_errors[status]) {
            printf("GPIO %u: refused: %s\r\n", pin, coproc_cli_gpio_errors[status]);
        } else {
            printf("GPIO %u: unknown status\r\n", pin);
        }
        return false;
    }
    *value = (uint16_t)(result[1] | (result[2] << 8));
    return true;
}

static void coproc_cli_gpio_edges(const void* message, void* context) {
    const CoprocEvent* event = message;
    FuriMessageQueue* queue = context;
    if(event->task_type != CoprocTaskGpio) return;
    for(size_t i = 0; i + COPROC_GPIO_EDGE_RECORD_SIZE <= event->data_size;
        i += COPROC_GPIO_EDGE_RECORD_SIZE) {
        furi_message_queue_put(queue, event->data + i, 0);
    }
}

static void coproc_cli_gpio_watch(PipeSide* pipe, Coproc* coproc, uint8_t pin) {
    FuriMessageQueue* queue = furi_message_queue_alloc(32, COPROC_GPIO_EDGE_RECORD_SIZE);
    FuriPubSubSubscription* subscription =
        furi_pubsub_subscribe(coproc_get_pubsub(coproc), coproc_cli_gpio_edges, queue);
    const uint8_t start[COPROC_GPIO_RECORD_SIZE] = {
        CoprocGpioOpEdge, pin, CoprocGpioEdgeRise | CoprocGpioEdgeFall};
    const uint8_t stop[COPROC_GPIO_RECORD_SIZE] = {CoprocGpioOpEdge, pin, 0};
    uint16_t value;

    if(!coproc_events_enable(coproc, CoprocTaskGpio, true)) {
        printf("VGM: no events (install or update the Flipware VGM fw)\r\n");
    } else if(coproc_cli_gpio_run(coproc, start, &value)) {
        printf("GPIO %u: watching, Ctrl+C to stop\r\n", pin);
        uint32_t last = 0;
        while(!cli_is_pipe_broken_or_is_etx_next_char(pipe) && coproc_is_available(coproc)) {
            uint8_t edge[COPROC_GPIO_EDGE_RECORD_SIZE];
            if(furi_message_queue_get(queue, edge, 100) != FuriStatusOk) continue;
            uint32_t time;
            memcpy(&time, &edge[2], sizeof(time));
            if(edge[0] == COPROC_GPIO_EDGE_LOST) {
                printf("(some edges lost)\r\n");
            } else {
                printf("GPIO %u: %u, +%lu us\r\n", edge[0], edge[1], (unsigned long)(time - last));
            }
            last = time;
        }
        if(coproc_is_available(coproc)) coproc_cli_gpio_run(coproc, stop, &value);
    }

    coproc_events_enable(coproc, CoprocTaskGpio, false);
    furi_pubsub_unsubscribe(coproc_get_pubsub(coproc), subscription);
    furi_message_queue_free(queue);
}

// All pins with one job: a record for each
static void coproc_cli_gpio_all(void) {
    static const uint8_t pins[] = {16, 17, 21, 22, 23, 24, 25, 26, 27, 28, 29};
    uint8_t records[COUNT_OF(pins) * COPROC_GPIO_RECORD_SIZE] = {0};
    for(size_t i = 0; i < COUNT_OF(pins); i++) {
        records[i * COPROC_GPIO_RECORD_SIZE] = CoprocGpioOpRead;
        records[i * COPROC_GPIO_RECORD_SIZE + 1] = pins[i];
    }
    uint8_t result[sizeof(records)];
    size_t result_size = sizeof(result);
    Coproc* coproc = furi_record_open(RECORD_COPROC);
    if(coproc_run(
           coproc,
           CoprocTaskGpio,
           records,
           sizeof(records),
           result,
           &result_size,
           COPROC_CLI_GPIO_TIMEOUT_MS,
           NULL) &&
       result_size == sizeof(result)) {
        for(size_t i = 0; i < COUNT_OF(pins); i++) {
            printf("GPIO %u: %u\r\n", pins[i], result[i * COPROC_GPIO_RECORD_SIZE + 1]);
        }
    } else {
        printf("VGM: %s\r\n", coproc_bus_status_text(CoprocBusStatusNoModule));
    }
    furi_record_close(RECORD_COPROC);
}

// Reads the next word as a number of at most `max`
static bool coproc_cli_number(FuriString* args, uint32_t max, uint32_t* value) {
    FuriString* word = furi_string_alloc();
    bool ok = false;
    if(args_read_string_and_trim(args, word)) {
        const char* text = furi_string_get_cstr(word);
        char* end = NULL;
        if(!strcmp(text, "-") && max == UINT8_MAX) {
            *value = COPROC_BUS_PIN_NONE;
            ok = true;
        } else {
            ok = strint_to_uint32(text, &end, value, 0) == StrintParseNoError && !*end &&
                 *value <= max;
        }
    }
    furi_string_free(word);
    return ok;
}

static bool coproc_cli_pins(FuriString* args, uint8_t* pins, size_t count) {
    for(size_t i = 0; i < count; i++) {
        uint32_t pin;
        if(!coproc_cli_number(args, UINT8_MAX, &pin)) return false;
        pins[i] = pin;
    }
    return true;
}

// The bytes to write are the rest of the line. At most `size` of them.
static bool coproc_cli_bytes(FuriString* args, uint8_t* bytes, size_t size, size_t* count) {
    *count = 0;
    while(furi_string_size(args)) {
        uint32_t byte;
        if(*count == size || !coproc_cli_number(args, 0xFF, &byte)) return false;
        bytes[(*count)++] = byte;
    }
    return true;
}

static void coproc_cli_print_bytes(const uint8_t* bytes, size_t size) {
    for(size_t i = 0; i < size; i++) {
        printf("%02x%s", bytes[i], (i % 16 == 15 || i + 1 == size) ? "\r\n" : " ");
    }
}

static bool coproc_cli_bus_ok(CoprocBusStatus status) {
    if(status == CoprocBusStatusOk) return true;
    printf("VGM: %s\r\n", coproc_bus_status_text(status));
    return false;
}

#define COPROC_CLI_MAX_BYTES (256U)

static bool coproc_cli_pwm(Coproc* coproc, FuriString* args) {
    uint8_t pin;
    uint32_t hz, actual;
    float duty;
    if(!coproc_cli_pins(args, &pin, 1) || !coproc_cli_number(args, UINT32_MAX, &hz) ||
       !args_read_float_and_trim(args, &duty) || duty < 0.0f || duty > 100.0f) {
        return false;
    }
    const uint16_t hundredths = (uint16_t)(duty * 100.0f + 0.5f);
    if(coproc_cli_bus_ok(coproc_bus_pwm(coproc, pin, hz, hundredths, &actual))) {
        printf(
            "GPIO %u: %lu Hz, %u.%02u %%\r\n",
            pin,
            (unsigned long)actual,
            hundredths / 100,
            hundredths % 100);
    }
    return true;
}

static bool coproc_cli_i2c(Coproc* coproc, FuriString* args) {
    uint8_t pins[2];
    FuriString* word = furi_string_alloc();
    uint8_t* bytes = malloc(COPROC_CLI_MAX_BYTES);
    uint32_t address = 0, reg = 0, count = 0;
    size_t size = 0;
    bool usage = !coproc_cli_pins(args, pins, 2) || !args_read_string_and_trim(args, word);
    const bool scan = !furi_string_cmp_str(word, "scan");
    const bool read = !furi_string_cmp_str(word, "read");
    if(usage || scan) {
    } else if(read) {
        usage = !coproc_cli_number(args, 0x7F, &address) || !coproc_cli_number(args, 0xFF, &reg) ||
                !coproc_cli_number(args, COPROC_CLI_MAX_BYTES, &count) || !count;
    } else {
        usage = furi_string_cmp_str(word, "write") || !coproc_cli_number(args, 0x7F, &address) ||
                !coproc_cli_bytes(args, bytes, COPROC_CLI_MAX_BYTES, &size) || !size;
    }

    uint8_t bus;
    if(!usage &&
       coproc_cli_bus_ok(coproc_bus_i2c_open(coproc, pins[0], pins[1], 100000, &bus, NULL))) {
        CoprocBusStatus status;
        if(scan) {
            size = 112;
            status = coproc_bus_i2c_scan(coproc, bus, bytes, &size);
        } else if(read) {
            const uint8_t from = reg;
            status = coproc_bus_i2c_transfer(coproc, bus, address, &from, 1, bytes, count, 100);
        } else {
            status = coproc_bus_i2c_transfer(coproc, bus, address, bytes, size, NULL, 0, 100);
        }
        // Not left open: the pins would not be free for another command
        coproc_bus_release(coproc, pins[0]);

        if(!coproc_cli_bus_ok(status)) {
            // It said why
        } else if(scan) {
            printf("I2C devices: %zu\r\n", size);
            coproc_cli_print_bytes(bytes, size);
        } else if(read) {
            coproc_cli_print_bytes(bytes, count);
        } else {
            printf("I2C: %zu bytes written\r\n", size);
        }
    }
    free(bytes);
    furi_string_free(word);
    return !usage;
}

static bool coproc_cli_spi(Coproc* coproc, FuriString* args) {
    uint8_t pins[4];
    uint32_t mode, count;
    CoprocBusSpi spi;
    uint8_t* bytes = malloc(COPROC_CLI_MAX_BYTES * 2);
    size_t size;
    const bool usage = !coproc_cli_pins(args, pins, 4) || !coproc_cli_number(args, 3, &mode) ||
                       !coproc_cli_number(args, UINT32_MAX, &spi.hz) ||
                       !coproc_cli_number(args, COPROC_CLI_MAX_BYTES, &count) ||
                       !coproc_cli_bytes(args, bytes, COPROC_CLI_MAX_BYTES, &size);
    if(!usage) {
        spi.sck = pins[0];
        spi.mosi = pins[1];
        spi.miso = pins[2];
        spi.cs = pins[3];
        spi.mode = mode;
        uint32_t actual;
        if(coproc_cli_bus_ok(coproc_bus_spi_open(coproc, &spi, &actual))) {
            uint8_t* in = bytes + COPROC_CLI_MAX_BYTES;
            const CoprocBusStatus status =
                coproc_bus_spi_transfer(coproc, 0, bytes, size, in, count);
            coproc_bus_release(coproc, spi.sck);
            if(coproc_cli_bus_ok(status)) {
                printf("SPI: %lu Hz, %zu bytes written\r\n", (unsigned long)actual, size);
                coproc_cli_print_bytes(in, count);
            }
        }
    }
    free(bytes);
    return !usage;
}

static void coproc_cli_uart_events(const void* message, void* context) {
    const CoprocEvent* event = message;
    if(event->task_type != CoprocTaskBus || event->data_size < 3) return;
    if(event->data[0] != CoprocBusOpUartOpen) return;
    furi_stream_buffer_send(context, event->data + 2, event->data_size - 2, 0);
}

static bool coproc_cli_uart(PipeSide* pipe, Coproc* coproc, FuriString* args) {
    uint8_t pins[2];
    uint32_t baud, actual;
    if(!coproc_cli_pins(args, pins, 2) || !coproc_cli_number(args, UINT32_MAX, &baud)) {
        return false;
    }

    FuriStreamBuffer* received = furi_stream_buffer_alloc(2048, 1);
    FuriPubSubSubscription* subscription =
        furi_pubsub_subscribe(coproc_get_pubsub(coproc), coproc_cli_uart_events, received);
    if(!coproc_events_enable(coproc, CoprocTaskBus, true)) {
        coproc_cli_bus_ok(CoprocBusStatusNoModule);
    } else if(coproc_cli_bus_ok(coproc_bus_uart_open(coproc, pins[0], pins[1], baud, &actual))) {
        printf("UART: %lu baud, Ctrl+C to stop\r\n", (unsigned long)actual);
        fflush(stdout);
        uint8_t bytes[64];
        bool stop = false;
        while(!stop && pipe_state(pipe) == PipeStateOpen && coproc_is_available(coproc)) {
            size_t size = furi_stream_buffer_receive(received, bytes, sizeof(bytes), 20);
            if(size) pipe_send(pipe, bytes, size);

            size = MIN(pipe_bytes_available(pipe), sizeof(bytes));
            if(!size) continue;
            size = pipe_receive(pipe, bytes, size);
            const uint8_t* etx = memchr(bytes, CliKeyETX, size);
            if(etx) {
                stop = true;
                size = etx - bytes;
            }
            if(size && !coproc_cli_bus_ok(coproc_bus_uart_write(coproc, bytes, size))) break;
        }
        if(coproc_is_available(coproc)) coproc_bus_release(coproc, pins[0]);
        printf("\r\n");
    }
    coproc_events_enable(coproc, CoprocTaskBus, false);
    furi_pubsub_unsubscribe(coproc_get_pubsub(coproc), subscription);
    furi_stream_buffer_free(received);
    return true;
}

static bool coproc_cli_release(Coproc* coproc, FuriString* args) {
    uint8_t pin;
    if(!coproc_cli_pins(args, &pin, 1)) return false;
    if(coproc_cli_bus_ok(coproc_bus_release(coproc, pin))) printf("GPIO %u: ok\r\n", pin);
    return true;
}

static void coproc_cli_bus(PipeSide* pipe, const char* cmd, FuriString* args) {
    Coproc* coproc = furi_record_open(RECORD_COPROC);
    bool good = false;
    if(!strcmp(cmd, "pwm")) {
        good = coproc_cli_pwm(coproc, args);
    } else if(!strcmp(cmd, "i2c")) {
        good = coproc_cli_i2c(coproc, args);
    } else if(!strcmp(cmd, "spi")) {
        good = coproc_cli_spi(coproc, args);
    } else if(!strcmp(cmd, "uart")) {
        good = coproc_cli_uart(pipe, coproc, args);
    } else if(!strcmp(cmd, "release")) {
        good = coproc_cli_release(coproc, args);
    }
    if(!good) coproc_cli_print_usage();
    furi_record_close(RECORD_COPROC);
}

static void coproc_cli_gpio(PipeSide* pipe, FuriString* args) {
    if(!furi_string_cmp_str(args, "all")) {
        coproc_cli_gpio_all();
        return;
    }
    FuriString* word = furi_string_alloc();
    int pin = 0;
    uint8_t record[COPROC_GPIO_RECORD_SIZE] = {0};

    do {
        if(!args_read_int_and_trim(args, &pin) || pin < 0 || pin > 255) {
            coproc_cli_print_usage();
            break;
        }
        if(!args_read_string_and_trim(args, word)) {
            coproc_cli_print_usage();
            break;
        }

        record[1] = (uint8_t)pin;
        const char* cmd = furi_string_get_cstr(word);
        const bool watch = !strcmp(cmd, "watch");
        if(!strcmp(cmd, "mode")) {
            record[0] = CoprocGpioOpMode;
            if(!args_read_string_and_trim(args, word) ||
               !coproc_cli_parse_mode(furi_string_get_cstr(word), &record[2])) {
                coproc_cli_print_usage();
                break;
            }
        } else if(!strcmp(cmd, "write")) {
            int level = 0;
            record[0] = CoprocGpioOpWrite;
            if(!args_read_int_and_trim(args, &level) || (level != 0 && level != 1)) {
                coproc_cli_print_usage();
                break;
            }
            record[2] = (uint8_t)level;
        } else if(!strcmp(cmd, "read")) {
            record[0] = CoprocGpioOpRead;
        } else if(!strcmp(cmd, "adc")) {
            record[0] = CoprocGpioOpAdc;
        } else if(!watch) {
            coproc_cli_print_usage();
            break;
        }

        Coproc* coproc = furi_record_open(RECORD_COPROC);
        uint16_t value = 0;
        if(watch) {
            coproc_cli_gpio_watch(pipe, coproc, record[1]);
        } else if(!coproc_cli_gpio_run(coproc, record, &value)) {
            // It said why
        } else if(record[0] == CoprocGpioOpRead) {
            printf("GPIO %d: %u\r\n", pin, value);
        } else if(record[0] == CoprocGpioOpAdc) {
            printf(
                "GPIO %d: adc %u (%lu mV)\r\n", pin, value, (unsigned long)value * 3300UL / 4095UL);
        } else {
            printf("GPIO %d: ok\r\n", pin);
        }
        furi_record_close(RECORD_COPROC);
    } while(false);

    furi_string_free(word);
}

static void coproc_cli(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);
    FuriString* cmd = furi_string_alloc();

    if(args_read_string_and_trim(args, cmd) && furi_string_cmp_str(cmd, "gpio") == 0) {
        coproc_cli_gpio(pipe, args);
    } else if(furi_string_cmp_str(cmd, "info") == 0) {
        coproc_cli_info();
    } else if(furi_string_cmp_str(cmd, "la") == 0) {
        coproc_cli_la(pipe, args);
    } else if(furi_string_cmp_str(cmd, "speed") == 0) {
        coproc_cli_speed();
    } else {
        coproc_cli_bus(pipe, furi_string_get_cstr(cmd), args);
    }

    furi_string_free(cmd);
}

CLI_COMMAND_INTERFACE(vgm, coproc_cli, CliCommandFlagDefault, 2048, CLI_APPID);
