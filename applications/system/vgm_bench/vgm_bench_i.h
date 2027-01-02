#pragma once

#include "vgm_bench.h"
#include "helpers/bench_client.h"
#include "helpers/bench_decoders.h"
#include "helpers/bench_pins.h"
#include "helpers/bench_wave.h"
#include "scenes/vgm_bench_scene.h"
#include "views/note_list.h"
#include "views/remote_view.h"
#include "views/scope_view.h"
#include "views/wave_view.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/modules/byte_input.h>
#include <gui/modules/dialog_ex.h>
#include <gui/modules/number_input.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_input.h>
#include <gui/modules/variable_item_list.h>
#include <gui/view_dispatcher.h>

#define BENCH_MESSAGE_SIZE 48 // bytes that the generator can send

typedef enum {
    VgmBenchViewSubmenu,
    VgmBenchViewList,
    VgmBenchViewDialog,
    VgmBenchViewText,
    VgmBenchViewBytes,
    VgmBenchViewNumber,
    VgmBenchViewWave,
    VgmBenchViewNotes,
    VgmBenchViewScope,
    VgmBenchViewRemote,
    VgmBenchViewCount,
} VgmBenchView;

typedef enum {
    BenchTriggerNone,
    BenchTriggerRising,
    BenchTriggerFalling,
    BenchTriggerEdge,
    BenchTriggerHigh,
    BenchTriggerLow,
    BenchTriggerCount,
} BenchTrigger;

typedef enum {
    BenchMessageUart,
    BenchMessageI2c,
    BenchMessageSpi,
    BenchMessageCount,
} BenchMessageKind;

// The choices in the setup lists, mostly as an index of what the scene offers
typedef struct {
    uint8_t pins;
    uint8_t rate;
    uint8_t length;
    uint8_t trigger;
    uint8_t trigger_channel;
    uint8_t before;
} BenchLogicSetup;

typedef struct {
    uint8_t input; // 0-3
    uint8_t second; // 0: none, else input + 1
    uint8_t trigger; // off, rising, falling
    uint8_t range;
    uint8_t division;
    uint16_t level; // 0-4095
    bool hold;
} BenchScopeSetup;

typedef struct {
    uint8_t channel;
    uint32_t frequency;
    uint8_t duty; // percent
} BenchPwmSetup;

typedef struct {
    uint8_t channels[3]; // the last may be BENCH_DECODER_NO_CHANNEL
    uint8_t speed;
    uint8_t mode; // UART: format, SPI: mode, I2C: address
    uint8_t repeat;
    uint8_t data[BENCH_MESSAGE_SIZE + 1];
    uint8_t size;
} BenchMessageSetup;

typedef struct {
    bool known; // was set up before
    uint8_t inputs[BENCH_DECODER_INPUTS_MAX];
    uint8_t options[BENCH_DECODER_OPTIONS_MAX];
} BenchDecoderSetup;

struct VgmBench {
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    Submenu* submenu;
    VariableItemList* list;
    DialogEx* dialog;
    TextInput* text_input;
    ByteInput* byte_input;
    NumberInput* number_input;
    WaveView* wave_view;
    NoteList* note_list;
    ScopeView* scope_view;
    RemoteView* remote_view;

    BenchClient* client;

    BenchLogicSetup logic;
    BenchCapture capture;
    bool capture_cut; // memory ran out before its end

    BenchDecoders* decoders; // loaded when first needed
    BenchDecoderSetup decoder_setups[BENCH_DECODERS_MAX];
    uint8_t decoder;
    BenchDecoded decoded;

    BenchScopeSetup scope;
    ScopeViewState scope_state;

    BenchPwmSetup pwm;
    BenchMessageSetup messages[BenchMessageCount];
    BenchMessageKind message;
    bool generating;

    const char* message_header;
    char message_text[96];
    char value_text[32];
};

// Goes to a scene that shows this until OK or Back.
void vgm_bench_show(VgmBench* app, const char* header, const char* text);
// The same when there is no module with the Bench; true when there is one.
bool vgm_bench_is_ready(VgmBench* app);

// Frees what was captured and decoded.
void vgm_bench_forget(VgmBench* app);

// For the lists: a pin of the module. extra adds a last choice, "None".
VariableItem* vgm_bench_add_pin(
    VgmBench* app,
    const char* label,
    VariableItemChangeCallback changed,
    uint8_t channel,
    bool extra);
void vgm_bench_show_pin(VariableItem* item, uint8_t channel);
// For the lists: a value that is one of some texts
VariableItem* vgm_bench_add_choice(
    VgmBench* app,
    const char* label,
    const char* const* names,
    uint8_t count,
    VariableItemChangeCallback changed,
    uint8_t value);
// Sends the index of an entered item as a custom event.
void vgm_bench_list_entered(void* context, uint32_t index);
// The same for a submenu
void vgm_bench_submenu_chosen(void* context, uint32_t index);
