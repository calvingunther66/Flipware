#pragma once

typedef struct NotificationApp NotificationApp;
typedef struct NotificationSequence {
    int unused;
} NotificationSequence;

#define RECORD_NOTIFICATION "notification"

extern const NotificationSequence sequence_empty;

static inline void
    notification_message_block(NotificationApp* app, const NotificationSequence* seq) {
    (void)app;
    (void)seq;
}
