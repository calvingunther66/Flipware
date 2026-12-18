#pragma once

#define RECORD_NOTIFICATION "notification"

typedef struct NotificationApp NotificationApp;
typedef struct NotificationSequence NotificationSequence;

void notification_message(NotificationApp* instance, const NotificationSequence* sequence);
