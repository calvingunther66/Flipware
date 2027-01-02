#pragma once

typedef struct FuriPubSub FuriPubSub;

FuriPubSub* furi_pubsub_alloc(void);
void furi_pubsub_publish(FuriPubSub* pubsub, void* message);
