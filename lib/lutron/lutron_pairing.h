/**
 * @file lutron_pairing.h
 * @brief Pair with a Lutron processor and keep the result.
 *
 * A processor signs a client certificate for anyone who asks on its pairing
 * port within a short time after its pairing button is pressed. The request
 * is made over TLS with Lutron's published pairing certificate, which is
 * built in from an ignored file (see `task lutron:assets`).
 *
 * Pairing makes a 2048-bit RSA key on the device, sends a certificate
 * request for it, and keeps the signed certificate, the key and the
 * processor's root on the SD card. Whoever can read the card can act as
 * this client toward the processor.
 */
#pragma once

#include "lutron_leap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUTRON_PAIRING_HOST_SIZE (16) /**< IPv4 address with terminator. */

/** Credentials of a paired client. */
typedef struct {
    char host[LUTRON_PAIRING_HOST_SIZE]; /**< Processor address. */
    FuriString* key_pem; /**< Our private key. */
    FuriString* cert_pem; /**< Our certificate, signed by the processor. */
    FuriString* ca_pem; /**< Roots that the processor's certificate chains to. */
} LutronPairing;

/** Steps of pairing, in order. */
typedef enum {
    LutronPairingStepMakingKey, /**< Making the RSA key; can take a minute or two. */
    LutronPairingStepConnecting, /**< Opening the pairing service. */
    LutronPairingStepPressButton, /**< Waiting for the processor's button (3 minutes). */
    LutronPairingStepRequesting, /**< Button pressed, asking for a certificate. */
    LutronPairingStepChecking, /**< Trying the new certificate on the API. */
} LutronPairingStep;

/** Progress of a long step, for the user: the step and a sentence describing it. */
typedef void (
    *LutronPairingProgressCallback)(LutronPairingStep step, const char* message, void* context);

/** @brief Allocate empty credentials. */
LutronPairing* lutron_pairing_alloc(void);

/** @brief Free credentials, wiping the key. */
void lutron_pairing_free(LutronPairing* instance);

/**
 * @brief The credentials as TLS options; valid while @p instance is unchanged.
 *
 * @param[in] instance credentials
 * @param[out] out filled options
 */
void lutron_pairing_get_tls(const LutronPairing* instance, LutronLeapTls* out);

/** @brief True if Lutron's pairing certificate was built in. */
bool lutron_pairing_is_supported(void);

/**
 * @brief Pair with a processor.
 *
 * Takes a few minutes at most: making the key, then waiting up to three
 * minutes for the pairing button. Checks the result by pinging the paired
 * API before returning.
 *
 * @param[out] instance credentials, filled on success
 * @param[in,out] leap a closed connection to use; closed again on return
 * @param[in] host processor address
 * @param[in] progress progress callback
 * @param[in] context passed to @p progress
 * @param[out] error why it failed
 * @return true when paired
 */
bool lutron_pairing_pair(
    LutronPairing* instance,
    LutronLeap* leap,
    const char* host,
    LutronPairingProgressCallback progress,
    void* context,
    FuriString* error);

/**
 * @brief Load the stored credentials.
 *
 * @param[out] instance credentials
 * @return true if there were complete ones
 */
bool lutron_pairing_load(LutronPairing* instance);

/**
 * @brief Store the credentials, replacing earlier ones.
 *
 * @param[in] instance credentials
 * @return true on success
 */
bool lutron_pairing_save(const LutronPairing* instance);

/**
 * @brief Delete the stored credentials.
 *
 * @return true on success
 */
bool lutron_pairing_remove(void);

#ifdef __cplusplus
}
#endif
