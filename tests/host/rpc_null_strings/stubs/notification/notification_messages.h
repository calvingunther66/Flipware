#pragma once

#define RECORD_NOTIFICATION "notification"

typedef struct NotificationApp NotificationApp;
typedef struct {
    int dummy;
} NotificationSequence;

extern const NotificationSequence sequence_audiovisual_alert;

void notification_message(NotificationApp* app, const NotificationSequence* sequence);
