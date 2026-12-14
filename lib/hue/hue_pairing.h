/**
 * @file hue_pairing.h
 * @brief Pair with a Hue bridge using its link button.
 *
 * Reads the bridge id from the unauthenticated config (checking only that the
 * certificate chains to a Signify root), then asks for an application key
 * every 2 s for up to 30 s while the user presses the link button.
 */
#pragma once

#include "hue_bridge.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Steps of pairing, in order. */
typedef enum {
    HuePairingStepConnecting, /**< Reading the bridge id. */
    HuePairingStepFound, /**< Bridge found; the message names it. */
    HuePairingStepPressButton, /**< Waiting for the link button (30 s). */
} HuePairingStep;

/** Progress for the user: the step and a sentence describing it. */
typedef void (*HuePairingProgressCallback)(HuePairingStep step, const char* message, void* context);

/** Return @c true to give up waiting for the button. */
typedef bool (*HuePairingShouldStopCallback)(void* context);

/** Callbacks of hue_pairing_pair(); any may be NULL. */
typedef struct {
    HuePairingProgressCallback progress;
    HuePairingShouldStopCallback should_stop;
    void* context;
} HuePairingCallbacks;

/**
 * @brief Pair with the bridge at @p host.
 *
 * Set the same should-stop callback on @p http so that a request in flight is
 * cancelled too. Does not store the result: call hue_bridge_save().
 *
 * @param[in,out] http connection to use
 * @param[in] host bridge IPv4 address
 * @param[in] callbacks progress and cancellation
 * @param[out] out the paired record (secret keys included), filled on success
 * @param[out] error why it failed
 * @returns @c true when paired
 */
bool hue_pairing_pair(
    LanHttp* http,
    const char* host,
    const HuePairingCallbacks* callbacks,
    HueBridge* out,
    FuriString* error);

#ifdef __cplusplus
}
#endif
