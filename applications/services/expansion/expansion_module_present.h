#pragma once
/*
 * Lock-free "is a module attached" query for other firmware services.
 *
 * Unlike expansion_is_connected(), this does not round-trip through the
 * expansion control thread, so it is safe to call from the storage thread
 * (the expansion thread itself waits on storage when it loads settings).
 * Firmware-internal: not part of the app SDK.
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** True from module detection until the module disconnects. */
bool expansion_is_module_present(void);

/** True while an expansion module has completed handshake and is connected. */
bool expansion_is_connection_established(void);

/** Monotonically increasing generation counter incremented on each new connection (never 0 once connected). */
uint32_t expansion_get_connection_generation(void);

/** Negotiated UART baud rate for the active connection (0 when disconnected). */
uint32_t expansion_get_connection_baud_rate(void);

/**
 * Ends the current connection, if any, and listens for the module again. Returns at once.
 *
 * For the loader: a link that was made while an app was running has its RPC session in the middle
 * of the heap, and once the app is closed there is no block left that is big enough for Sub-GHz.
 */
void expansion_relink(void);

#ifdef __cplusplus
}
#endif
