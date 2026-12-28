#include "bench_decoders.h"

#include <furi.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>
#include <storage/storage.h>

#define HEAP_RESERVE (16u * 1024u)
#define NOTES_STEP   250u

struct BenchDecoders {
    PluginManager* manager;
    const BenchDecoder* list[BENCH_DECODERS_MAX];
    uint8_t count;
};

BenchDecoders* bench_decoders_alloc(void) {
    BenchDecoders* decoders = malloc(sizeof(BenchDecoders));
    decoders->manager = plugin_manager_alloc(
        BENCH_DECODER_APP_ID, BENCH_DECODER_API_VERSION, firmware_api_interface);
    // Those that don't load are left out.
    plugin_manager_load_all(decoders->manager, APP_DATA_PATH("plugins"));
    const uint32_t count = plugin_manager_get_count(decoders->manager);
    for(uint32_t i = 0; i < count && decoders->count < BENCH_DECODERS_MAX; i++) {
        const BenchDecoder* decoder = plugin_manager_get_ep(decoders->manager, i);
        // By name: the order of files on the card is anything.
        uint8_t place = decoders->count++;
        while(place && strcmp(decoders->list[place - 1]->name, decoder->name) > 0) {
            decoders->list[place] = decoders->list[place - 1];
            place--;
        }
        decoders->list[place] = decoder;
    }
    return decoders;
}

void bench_decoders_free(BenchDecoders* decoders) {
    plugin_manager_free(decoders->manager);
    free(decoders);
}

uint8_t bench_decoders_count(const BenchDecoders* decoders) {
    return decoders->count;
}

const BenchDecoder* bench_decoders_get(const BenchDecoders* decoders, uint8_t index) {
    return decoders->list[index];
}

typedef struct {
    const BenchCapture* capture;
    BenchReader reader;
    BenchDecoded* decoded;
    uint16_t room;
} Run;

static bool run_next(void* context, uint32_t* start, uint32_t* count, uint16_t* value) {
    Run* run = context;
    BenchSpan span;
    if(!bench_reader_next(&run->reader, &span)) return false;
    *start = span.start;
    *count = span.count;
    *value = span.value;
    return true;
}

static void run_rewind(void* context) {
    Run* run = context;
    bench_reader_seek(&run->reader, run->capture, 0);
}

static bool run_note(void* context, const BenchNote* note) {
    Run* run = context;
    BenchDecoded* decoded = run->decoded;
    if(decoded->count == run->room) {
        const size_t size = (run->room + NOTES_STEP) * sizeof(BenchNote);
        if(run->room + NOTES_STEP > BENCH_NOTES_MAX ||
           memmgr_heap_get_max_free_block() < size + HEAP_RESERVE) {
            decoded->cut = true;
            return false;
        }
        decoded->notes = realloc(decoded->notes, size); //-V701
        run->room += NOTES_STEP;
    }
    decoded->notes[decoded->count++] = *note;
    return true;
}

void bench_decoded_clear(BenchDecoded* decoded) {
    free(decoded->notes);
    memset(decoded, 0, sizeof(*decoded));
}

const char* bench_decode(
    const BenchDecoder* decoder,
    const BenchCapture* capture,
    const uint8_t inputs[BENCH_DECODER_INPUTS_MAX],
    const uint8_t options[BENCH_DECODER_OPTIONS_MAX],
    BenchDecoded* decoded) {
    bench_decoded_clear(decoded);
    Run run = {.capture = capture, .decoded = decoded};
    BenchDecoderJob job = {
        .rate = capture->rate,
        .source = &run,
        .next = run_next,
        .rewind = run_rewind,
        .sink = &run,
        .note = run_note,
    };
    memcpy(job.inputs, inputs, sizeof(job.inputs));
    memcpy(job.options, options, sizeof(job.options));
    const char* error = decoder->decode(&job);
    if(error) {
        bench_decoded_clear(decoded);
    } else {
        decoded->decoder = decoder;
    }
    return error;
}
