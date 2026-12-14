#pragma once
#include <stdint.h>

typedef struct Gui Gui;
typedef struct View View;
typedef struct ViewStack ViewStack;
typedef struct ViewDispatcher ViewDispatcher;
typedef struct TextInput TextInput;
typedef struct Widget Widget;
typedef struct WidgetElement WidgetElement;
typedef struct Loading Loading;
typedef struct BrowserWorker BrowserWorker;
typedef struct FuriPubSubSubscription FuriPubSubSubscription;
typedef struct FuriThread FuriThread;
typedef struct FuriTimer FuriTimer;

typedef enum {
    InputKeyUp,
    InputKeyDown,
    InputKeyRight,
    InputKeyLeft,
    InputKeyOk,
    InputKeyBack,
} InputKey;
