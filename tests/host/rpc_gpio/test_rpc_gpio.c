#include <applications/services/rpc/rpc_i.h>
#include <furi_hal_gpio.h>
#include <furi_hal_power.h>
#include <furi_hal_resources.h>
#include <power/power_service/power.h>

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define MAX_HANDLERS 16

struct RpcSession {
    int dummy;
};

struct Power {
    int dummy;
};

/* ---- Mock GPIO hardware state ---- */

static GPIO_TypeDef g_port_a = {.port_id = 0};
static GPIO_TypeDef g_port_b = {.port_id = 1};
static GPIO_TypeDef g_port_c = {.port_id = 2};

const GpioPin gpio_ext_pc0 = {.port = &g_port_c, .pin = 0};
const GpioPin gpio_ext_pc1 = {.port = &g_port_c, .pin = 1};
const GpioPin gpio_ext_pc3 = {.port = &g_port_c, .pin = 3};
const GpioPin gpio_ext_pb2 = {.port = &g_port_b, .pin = 2};
const GpioPin gpio_ext_pb3 = {.port = &g_port_b, .pin = 3};
const GpioPin gpio_ext_pa4 = {.port = &g_port_a, .pin = 4};
const GpioPin gpio_ext_pa6 = {.port = &g_port_a, .pin = 6};
const GpioPin gpio_ext_pa7 = {.port = &g_port_a, .pin = 7};

typedef struct {
    size_t get_pin_mode_calls;
    size_t init_calls;
    size_t init_simple_calls;
    size_t write_calls;
    size_t read_calls;

    const GpioPin* last_pin;
    GpioMode last_mode;
    GpioPull last_pull;
    GpioSpeed last_speed;
    bool last_write_value;

    uint32_t next_ll_pin_mode;
    bool next_read_value;
} MockHalState;

static MockHalState g_hal;

static void hal_reset(void) {
    memset(&g_hal, 0, sizeof(g_hal));
    g_hal.next_ll_pin_mode = LL_GPIO_MODE_INPUT;
}

static size_t hal_total_calls(void) {
    return g_hal.get_pin_mode_calls + g_hal.init_calls + g_hal.init_simple_calls +
           g_hal.write_calls + g_hal.read_calls;
}

uint32_t LL_GPIO_GetPinMode(const GPIO_TypeDef* port, uint32_t pin) {
    assert(port != NULL);
    (void)pin;
    g_hal.get_pin_mode_calls++;
    return g_hal.next_ll_pin_mode;
}

void furi_hal_gpio_init(const GpioPin* gpio, GpioMode mode, GpioPull pull, GpioSpeed speed) {
    assert(gpio != NULL);
    g_hal.init_calls++;
    g_hal.last_pin = gpio;
    g_hal.last_mode = mode;
    g_hal.last_pull = pull;
    g_hal.last_speed = speed;
}

void furi_hal_gpio_init_simple(const GpioPin* gpio, GpioMode mode) {
    assert(gpio != NULL);
    g_hal.init_simple_calls++;
    g_hal.last_pin = gpio;
    g_hal.last_mode = mode;
}

void furi_hal_gpio_write(const GpioPin* gpio, bool state) {
    assert(gpio != NULL);
    g_hal.write_calls++;
    g_hal.last_pin = gpio;
    g_hal.last_write_value = state;
}

bool furi_hal_gpio_read(const GpioPin* gpio) {
    assert(gpio != NULL);
    g_hal.read_calls++;
    g_hal.last_pin = gpio;
    return g_hal.next_read_value;
}

/* ---- Mock Power / Record ---- */

static Power g_power;

bool furi_hal_power_is_otg_enabled(void) {
    return false;
}

void power_enable_otg(Power* power, bool enable) {
    assert(power == &g_power);
    (void)enable;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_POWER) == 0);
    return &g_power;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_POWER) == 0);
}

/* ---- Mock RPC dispatch & response capture ---- */

typedef struct {
    pb_size_t tag;
    RpcHandler handler;
} RegisteredHandler;

static RegisteredHandler g_handlers[MAX_HANDLERS];
static size_t g_handler_count = 0;

typedef struct {
    size_t send_count;
    size_t send_empty_count;
    uint32_t last_command_id;
    PB_CommandStatus last_status;
    pb_size_t last_which_content;
    PB_Main last_response;
} MockRpcCapture;

static MockRpcCapture g_rpc;

static void rpc_reset(void) {
    memset(&g_rpc, 0, sizeof(g_rpc));
}

void rpc_add_handler(RpcSession* session, pb_size_t message_tag, RpcHandler* handler) {
    assert(session != NULL);
    assert(handler != NULL);
    assert(g_handler_count < MAX_HANDLERS);
    g_handlers[g_handler_count].tag = message_tag;
    g_handlers[g_handler_count].handler = *handler;
    g_handler_count++;
}

static const RpcHandler* find_handler(pb_size_t tag) {
    for(size_t i = 0; i < g_handler_count; i++) {
        if(g_handlers[i].tag == tag) {
            return &g_handlers[i].handler;
        }
    }
    return NULL;
}

void rpc_send(RpcSession* session, PB_Main* main_message) {
    (void)session;
    (void)main_message;
    assert(0 && "unexpected rpc_send call");
}

void rpc_send_and_release(RpcSession* session, PB_Main* main_message) {
    assert(session != NULL);
    assert(main_message != NULL);
    g_rpc.send_count++;
    g_rpc.last_command_id = main_message->command_id;
    g_rpc.last_status = main_message->command_status;
    g_rpc.last_which_content = main_message->which_content;
    g_rpc.last_response = *main_message;
}

void rpc_send_and_release_empty(RpcSession* session, uint32_t command_id, PB_CommandStatus status) {
    assert(session != NULL);
    g_rpc.send_empty_count++;
    g_rpc.last_command_id = command_id;
    g_rpc.last_status = status;
    g_rpc.last_which_content = PB_Main_empty_tag;
}

static void dispatch(RpcSession* session, const PB_Main* req) {
    const RpcHandler* handler = find_handler(req->which_content);
    assert(handler != NULL);
    assert(handler->message_handler != NULL);
    handler->message_handler(req, handler->context);
    (void)session;
}

/* ---- Helpers ---- */

static const PB_Gpio_GpioPin VALID_PINS[] = {
    PB_Gpio_GpioPin_PC0,
    PB_Gpio_GpioPin_PC1,
    PB_Gpio_GpioPin_PC3,
    PB_Gpio_GpioPin_PB2,
    PB_Gpio_GpioPin_PB3,
    PB_Gpio_GpioPin_PA4,
    PB_Gpio_GpioPin_PA6,
    PB_Gpio_GpioPin_PA7,
};

static const GpioPin* EXPECTED_HAL_PINS[] = {
    &gpio_ext_pc0,
    &gpio_ext_pc1,
    &gpio_ext_pc3,
    &gpio_ext_pb2,
    &gpio_ext_pb3,
    &gpio_ext_pa4,
    &gpio_ext_pa6,
    &gpio_ext_pa7,
};

static const int32_t INVALID_PIN_VALUES[] = {-1, -100, 8, 99, INT32_MAX, INT32_MIN};
static const int32_t INVALID_MODE_VALUES[] = {-1, -42, 2, 99, INT32_MAX, INT32_MIN};
static const int32_t INVALID_PULL_VALUES[] = {-1, -7, 3, 99, INT32_MAX, INT32_MIN};

/* ---- Test cases ---- */

static void test_valid_set_pin_mode(RpcSession* session) {
    for(size_t i = 0; i < sizeof(VALID_PINS) / sizeof(VALID_PINS[0]); i++) {
        /* OUTPUT mode: initializes as OutputPushPull and writes low */
        hal_reset();
        rpc_reset();
        PB_Main req = {
            .command_id = 100 + (uint32_t)i,
            .which_content = PB_Main_gpio_set_pin_mode_tag,
            .content.gpio_set_pin_mode =
                {
                    .pin = VALID_PINS[i],
                    .mode = PB_Gpio_GpioPinMode_OUTPUT,
                },
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_OK);
        assert(g_hal.init_simple_calls == 1);
        assert(g_hal.write_calls == 1);
        assert(g_hal.last_pin == EXPECTED_HAL_PINS[i]);
        assert(g_hal.last_mode == GpioModeOutputPushPull);
        assert(g_hal.last_write_value == false);

        /* INPUT mode: initializes as Input without writing */
        hal_reset();
        rpc_reset();
        req.command_id = 200 + (uint32_t)i;
        req.content.gpio_set_pin_mode.mode = PB_Gpio_GpioPinMode_INPUT;
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_OK);
        assert(g_hal.init_simple_calls == 1);
        assert(g_hal.write_calls == 0);
        assert(g_hal.last_pin == EXPECTED_HAL_PINS[i]);
        assert(g_hal.last_mode == GpioModeInput);
    }
}

static void test_invalid_set_pin_mode(RpcSession* session) {
    /* Invalid pin + valid mode */
    for(size_t i = 0; i < sizeof(INVALID_PIN_VALUES) / sizeof(INVALID_PIN_VALUES[0]); i++) {
        hal_reset();
        rpc_reset();
        PB_Main req = {
            .command_id = 300 + (uint32_t)i,
            .which_content = PB_Main_gpio_set_pin_mode_tag,
            .content.gpio_set_pin_mode =
                {
                    .pin = (PB_Gpio_GpioPin)INVALID_PIN_VALUES[i],
                    .mode = PB_Gpio_GpioPinMode_INPUT,
                },
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(hal_total_calls() == 0);
    }

    /* Valid pin + invalid mode */
    for(size_t i = 0; i < sizeof(INVALID_MODE_VALUES) / sizeof(INVALID_MODE_VALUES[0]); i++) {
        hal_reset();
        rpc_reset();
        PB_Main req = {
            .command_id = 400 + (uint32_t)i,
            .which_content = PB_Main_gpio_set_pin_mode_tag,
            .content.gpio_set_pin_mode =
                {
                    .pin = PB_Gpio_GpioPin_PC0,
                    .mode = (PB_Gpio_GpioPinMode)INVALID_MODE_VALUES[i],
                },
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(hal_total_calls() == 0);
    }

    /* Both pin and mode invalid */
    hal_reset();
    rpc_reset();
    PB_Main req = {
        .command_id = 499,
        .which_content = PB_Main_gpio_set_pin_mode_tag,
        .content.gpio_set_pin_mode =
            {
                .pin = (PB_Gpio_GpioPin)99,
                .mode = (PB_Gpio_GpioPinMode)-1,
            },
    };
    dispatch(session, &req);
    assert(g_rpc.send_empty_count == 1);
    assert(g_rpc.send_count == 0);
    assert(g_rpc.last_command_id == 499);
    assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
    assert(hal_total_calls() == 0);
}

static void test_valid_write_pin(RpcSession* session) {
    for(size_t i = 0; i < sizeof(VALID_PINS) / sizeof(VALID_PINS[0]); i++) {
        hal_reset();
        rpc_reset();
        g_hal.next_ll_pin_mode = LL_GPIO_MODE_OUTPUT;
        PB_Main req = {
            .command_id = 500 + (uint32_t)i,
            .which_content = PB_Main_gpio_write_pin_tag,
            .content.gpio_write_pin =
                {
                    .pin = VALID_PINS[i],
                    .value = 1,
                },
        };
        dispatch(session, &req);
        assert(g_rpc.send_count == 1);
        assert(g_rpc.send_empty_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_OK);
        assert(g_hal.get_pin_mode_calls == 1);
        assert(g_hal.write_calls == 1);
        assert(g_hal.last_pin == EXPECTED_HAL_PINS[i]);
        assert(g_hal.last_write_value == true);
    }

    /* Mode mismatch on valid pin */
    hal_reset();
    rpc_reset();
    g_hal.next_ll_pin_mode = LL_GPIO_MODE_INPUT;
    PB_Main req = {
        .command_id = 550,
        .which_content = PB_Main_gpio_write_pin_tag,
        .content.gpio_write_pin = {.pin = PB_Gpio_GpioPin_PA4, .value = 1},
    };
    dispatch(session, &req);
    assert(g_rpc.send_count == 1);
    assert(g_rpc.last_status == PB_CommandStatus_ERROR_GPIO_MODE_INCORRECT);
    assert(g_hal.get_pin_mode_calls == 1);
    assert(g_hal.write_calls == 0);
}

static void test_invalid_write_pin(RpcSession* session) {
    for(size_t i = 0; i < sizeof(INVALID_PIN_VALUES) / sizeof(INVALID_PIN_VALUES[0]); i++) {
        hal_reset();
        rpc_reset();
        g_hal.next_ll_pin_mode = LL_GPIO_MODE_OUTPUT;
        PB_Main req = {
            .command_id = 600 + (uint32_t)i,
            .which_content = PB_Main_gpio_write_pin_tag,
            .content.gpio_write_pin =
                {
                    .pin = (PB_Gpio_GpioPin)INVALID_PIN_VALUES[i],
                    .value = 1,
                },
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(hal_total_calls() == 0);
    }
}

static void test_valid_read_pin(RpcSession* session) {
    for(size_t i = 0; i < sizeof(VALID_PINS) / sizeof(VALID_PINS[0]); i++) {
        hal_reset();
        rpc_reset();
        g_hal.next_ll_pin_mode = LL_GPIO_MODE_INPUT;
        g_hal.next_read_value = (i % 2 == 0);
        PB_Main req = {
            .command_id = 700 + (uint32_t)i,
            .which_content = PB_Main_gpio_read_pin_tag,
            .content.gpio_read_pin = {.pin = VALID_PINS[i]},
        };
        dispatch(session, &req);
        assert(g_rpc.send_count == 1);
        assert(g_rpc.send_empty_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_OK);
        assert(g_rpc.last_which_content == PB_Main_gpio_read_pin_response_tag);
        assert(g_rpc.last_response.content.gpio_read_pin_response.value == (uint32_t)(i % 2 == 0));
        assert(g_hal.get_pin_mode_calls == 1);
        assert(g_hal.read_calls == 1);
        assert(g_hal.last_pin == EXPECTED_HAL_PINS[i]);
    }

    /* Mode mismatch on valid pin */
    hal_reset();
    rpc_reset();
    g_hal.next_ll_pin_mode = LL_GPIO_MODE_OUTPUT;
    PB_Main req = {
        .command_id = 750,
        .which_content = PB_Main_gpio_read_pin_tag,
        .content.gpio_read_pin = {.pin = PB_Gpio_GpioPin_PB2},
    };
    dispatch(session, &req);
    assert(g_rpc.send_count == 1);
    assert(g_rpc.last_status == PB_CommandStatus_ERROR_GPIO_MODE_INCORRECT);
    assert(g_hal.get_pin_mode_calls == 1);
    assert(g_hal.read_calls == 0);
}

static void test_invalid_read_pin(RpcSession* session) {
    for(size_t i = 0; i < sizeof(INVALID_PIN_VALUES) / sizeof(INVALID_PIN_VALUES[0]); i++) {
        hal_reset();
        rpc_reset();
        PB_Main req = {
            .command_id = 800 + (uint32_t)i,
            .which_content = PB_Main_gpio_read_pin_tag,
            .content.gpio_read_pin = {.pin = (PB_Gpio_GpioPin)INVALID_PIN_VALUES[i]},
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(hal_total_calls() == 0);
    }
}

static void test_valid_get_pin_mode(RpcSession* session) {
    for(size_t i = 0; i < sizeof(VALID_PINS) / sizeof(VALID_PINS[0]); i++) {
        hal_reset();
        rpc_reset();
        g_hal.next_ll_pin_mode = LL_GPIO_MODE_OUTPUT;
        PB_Main req = {
            .command_id = 900 + (uint32_t)i,
            .which_content = PB_Main_gpio_get_pin_mode_tag,
            .content.gpio_get_pin_mode = {.pin = VALID_PINS[i]},
        };
        dispatch(session, &req);
        assert(g_rpc.send_count == 1);
        assert(g_rpc.send_empty_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_OK);
        assert(g_rpc.last_which_content == PB_Main_gpio_get_pin_mode_response_tag);
        assert(
            g_rpc.last_response.content.gpio_get_pin_mode_response.mode ==
            PB_Gpio_GpioPinMode_OUTPUT);
        assert(g_hal.get_pin_mode_calls == 1);
    }

    /* Unknown hardware pin mode on valid pin */
    hal_reset();
    rpc_reset();
    g_hal.next_ll_pin_mode = LL_GPIO_MODE_ANALOG;
    PB_Main req = {
        .command_id = 950,
        .which_content = PB_Main_gpio_get_pin_mode_tag,
        .content.gpio_get_pin_mode = {.pin = PB_Gpio_GpioPin_PA7},
    };
    dispatch(session, &req);
    assert(g_rpc.send_count == 1);
    assert(g_rpc.last_status == PB_CommandStatus_ERROR_GPIO_UNKNOWN_PIN_MODE);
    assert(g_hal.get_pin_mode_calls == 1);
}

static void test_invalid_get_pin_mode(RpcSession* session) {
    for(size_t i = 0; i < sizeof(INVALID_PIN_VALUES) / sizeof(INVALID_PIN_VALUES[0]); i++) {
        hal_reset();
        rpc_reset();
        PB_Main req = {
            .command_id = 1000 + (uint32_t)i,
            .which_content = PB_Main_gpio_get_pin_mode_tag,
            .content.gpio_get_pin_mode = {.pin = (PB_Gpio_GpioPin)INVALID_PIN_VALUES[i]},
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(hal_total_calls() == 0);
    }
}

static void test_valid_set_input_pull(RpcSession* session) {
    const PB_Gpio_GpioInputPull valid_pulls[] = {
        PB_Gpio_GpioInputPull_NO,
        PB_Gpio_GpioInputPull_UP,
        PB_Gpio_GpioInputPull_DOWN,
    };
    const GpioPull expected_hal_pulls[] = {
        GpioPullNo,
        GpioPullUp,
        GpioPullDown,
    };

    for(size_t i = 0; i < sizeof(VALID_PINS) / sizeof(VALID_PINS[0]); i++) {
        for(size_t j = 0; j < sizeof(valid_pulls) / sizeof(valid_pulls[0]); j++) {
            hal_reset();
            rpc_reset();
            g_hal.next_ll_pin_mode = LL_GPIO_MODE_INPUT;
            PB_Main req = {
                .command_id = 1100 + (uint32_t)(i * 10 + j),
                .which_content = PB_Main_gpio_set_input_pull_tag,
                .content.gpio_set_input_pull =
                    {
                        .pin = VALID_PINS[i],
                        .pull_mode = valid_pulls[j],
                    },
            };
            dispatch(session, &req);
            assert(g_rpc.send_empty_count == 1);
            assert(g_rpc.send_count == 0);
            assert(g_rpc.last_command_id == req.command_id);
            assert(g_rpc.last_status == PB_CommandStatus_OK);
            assert(g_hal.get_pin_mode_calls == 1);
            assert(g_hal.init_calls == 1);
            assert(g_hal.last_pin == EXPECTED_HAL_PINS[i]);
            assert(g_hal.last_mode == GpioModeInput);
            assert(g_hal.last_pull == expected_hal_pulls[j]);
            assert(g_hal.last_speed == GpioSpeedLow);
        }
    }

    /* Mode mismatch on valid pin and valid pull */
    hal_reset();
    rpc_reset();
    g_hal.next_ll_pin_mode = LL_GPIO_MODE_OUTPUT;
    PB_Main req = {
        .command_id = 1250,
        .which_content = PB_Main_gpio_set_input_pull_tag,
        .content.gpio_set_input_pull =
            {
                .pin = PB_Gpio_GpioPin_PC1,
                .pull_mode = PB_Gpio_GpioInputPull_UP,
            },
    };
    dispatch(session, &req);
    assert(g_rpc.send_empty_count == 1);
    assert(g_rpc.last_status == PB_CommandStatus_ERROR_GPIO_MODE_INCORRECT);
    assert(g_hal.get_pin_mode_calls == 1);
    assert(g_hal.init_calls == 0);
}

static void test_invalid_set_input_pull(RpcSession* session) {
    /* Invalid pin + valid pull */
    for(size_t i = 0; i < sizeof(INVALID_PIN_VALUES) / sizeof(INVALID_PIN_VALUES[0]); i++) {
        hal_reset();
        rpc_reset();
        g_hal.next_ll_pin_mode = LL_GPIO_MODE_INPUT;
        PB_Main req = {
            .command_id = 1300 + (uint32_t)i,
            .which_content = PB_Main_gpio_set_input_pull_tag,
            .content.gpio_set_input_pull =
                {
                    .pin = (PB_Gpio_GpioPin)INVALID_PIN_VALUES[i],
                    .pull_mode = PB_Gpio_GpioInputPull_UP,
                },
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(hal_total_calls() == 0);
    }

    /* Valid pin + invalid pull */
    for(size_t i = 0; i < sizeof(INVALID_PULL_VALUES) / sizeof(INVALID_PULL_VALUES[0]); i++) {
        hal_reset();
        rpc_reset();
        g_hal.next_ll_pin_mode = LL_GPIO_MODE_INPUT;
        PB_Main req = {
            .command_id = 1400 + (uint32_t)i,
            .which_content = PB_Main_gpio_set_input_pull_tag,
            .content.gpio_set_input_pull =
                {
                    .pin = PB_Gpio_GpioPin_PC0,
                    .pull_mode = (PB_Gpio_GpioInputPull)INVALID_PULL_VALUES[i],
                },
        };
        dispatch(session, &req);
        assert(g_rpc.send_empty_count == 1);
        assert(g_rpc.send_count == 0);
        assert(g_rpc.last_command_id == req.command_id);
        assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(hal_total_calls() == 0);
    }

    /* Both pin and pull invalid */
    hal_reset();
    rpc_reset();
    PB_Main req = {
        .command_id = 1499,
        .which_content = PB_Main_gpio_set_input_pull_tag,
        .content.gpio_set_input_pull =
            {
                .pin = (PB_Gpio_GpioPin)-1,
                .pull_mode = (PB_Gpio_GpioInputPull)99,
            },
    };
    dispatch(session, &req);
    assert(g_rpc.send_empty_count == 1);
    assert(g_rpc.send_count == 0);
    assert(g_rpc.last_command_id == 1499);
    assert(g_rpc.last_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
    assert(hal_total_calls() == 0);
}

int main(void) {
    RpcSession session = {0};
    rpc_system_gpio_alloc(&session);

    test_valid_set_pin_mode(&session);
    test_invalid_set_pin_mode(&session);

    test_valid_write_pin(&session);
    test_invalid_write_pin(&session);

    test_valid_read_pin(&session);
    test_invalid_read_pin(&session);

    test_valid_get_pin_mode(&session);
    test_invalid_get_pin_mode(&session);

    test_valid_set_input_pull(&session);
    test_invalid_set_input_pull(&session);

    printf("rpc_gpio host tests passed\n");
    return 0;
}
