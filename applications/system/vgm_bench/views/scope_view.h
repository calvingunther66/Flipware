#pragma once
/*
 * The scope's screen: 8 by 5 divisions of 16 by 10 pixels. Left and Right
 * change the time a division is, Up and Down the trigger level. OK stops and
 * goes on, a long OK is for the settings.
 */
#include <gui/view.h>

#define SCOPE_POINTS 128
#define SCOPE_INPUTS 2

typedef enum {
    ScopeViewSlower,
    ScopeViewFaster,
    ScopeViewLevelUp,
    ScopeViewLevelDown,
    ScopeViewHold,
    ScopeViewSettings,
} ScopeViewEvent;

typedef struct {
    const char* problem; // shown in place of everything
    uint16_t values[SCOPE_INPUTS][SCOPE_POINTS]; // 0-4095
    uint8_t input_count;
    bool have; // values are there
    bool triggered;
    bool use_trigger;
    bool hold;
    uint16_t level; // 0-4095
    uint16_t full; // the reading at the top of the screen
    uint32_t division_us;
} ScopeViewState;

typedef struct ScopeView ScopeView;
typedef void (*ScopeViewCallback)(void* context, ScopeViewEvent event);

ScopeView* scope_view_alloc(void);
void scope_view_free(ScopeView* scope);
View* scope_view_get_view(ScopeView* scope);
void scope_view_set_callback(ScopeView* scope, ScopeViewCallback callback, void* context);
void scope_view_set(ScopeView* scope, const ScopeViewState* state);
