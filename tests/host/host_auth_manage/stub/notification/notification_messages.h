#pragma once
#define RECORD_NOTIFICATION "notification"
typedef struct NotificationApp NotificationApp;
typedef struct {
    int dummy;
} NotificationSequence;
extern const NotificationSequence sequence_display_backlight_on;
extern const NotificationSequence sequence_single_vibro;
extern const NotificationSequence sequence_error;
void notification_message(NotificationApp* app, const NotificationSequence* sequence);
