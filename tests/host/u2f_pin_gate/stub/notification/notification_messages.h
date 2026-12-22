#pragma once

typedef struct NotificationApp NotificationApp;
typedef struct NotificationSequence {
    const char* name;
} NotificationSequence;

extern const NotificationSequence sequence_success;
extern const NotificationSequence sequence_error;
extern const NotificationSequence sequence_display_backlight_on;
extern const NotificationSequence sequence_single_vibro;
extern const NotificationSequence sequence_blink_magenta_10;
extern const NotificationSequence sequence_set_green_255;
extern const NotificationSequence sequence_set_red_255;
extern const NotificationSequence sequence_reset_rgb;

void notification_message(NotificationApp* app, const NotificationSequence* sequence);
void notification_message_block(NotificationApp* app, const NotificationSequence* sequence);
