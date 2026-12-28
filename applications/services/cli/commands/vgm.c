#include "../cli_main_commands.h"
#include "vgm_la.h"

#include <furi.h>
#include <coproc/coproc.h>
#include <lib/toolbox/args.h>

// `vgm` CLI: tells about the Video Game Module and drives the Video Game Module's breakout GPIO through
// CoprocTaskGpio. One record per command. The pin is passed through
// unchecked on purpose: the module's whitelist is what refuses it, so a
// refused pin here proves that check works.

#define COPROC_CLI_GPIO_TIMEOUT_MS (500UL)

static void coproc_cli_print_usage(void) {
    printf("Usage:\r\n"
           "vgm info\r\n"
           "vgm gpio <pin> <mode <in|out|up|down>|write <0|1>|read|adc|watch>\r\n"
           "  pin: 16, 17, 21-29 (ADC: 26-29)\r\n"
           "vgm la [samples per second] [samples]\r\n");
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

static void coproc_cli_gpio(PipeSide* pipe, FuriString* args) {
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
    } else {
        coproc_cli_print_usage();
    }

    furi_string_free(cmd);
}

CLI_COMMAND_INTERFACE(vgm, coproc_cli, CliCommandFlagDefault, 2048, CLI_APPID);
