#pragma once
/*
 * What a decoder found, one line each. OK goes to one of them.
 */
#include "../helpers/bench_decoders.h"

#include <gui/view.h>

typedef struct NoteList NoteList;
typedef void (*NoteListCallback)(void* context, uint16_t index);

NoteList* note_list_alloc(void);
void note_list_free(NoteList* list);
View* note_list_get_view(NoteList* list);
void note_list_set_callback(NoteList* list, NoteListCallback callback, void* context);
// Selects the first note at or after the sample.
void note_list_set(
    NoteList* list,
    const BenchCapture* capture,
    const BenchDecoded* decoded,
    uint32_t sample);
