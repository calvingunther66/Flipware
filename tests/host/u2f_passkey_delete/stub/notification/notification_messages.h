#pragma once

typedef struct NotificationApp NotificationApp;
typedef struct NotificationSequence {
    const char* name;
} NotificationSequence;

extern const NotificationSequence sequence_success;
extern const NotificationSequence sequence_error;

void notification_message(NotificationApp* app, const NotificationSequence* sequence);
