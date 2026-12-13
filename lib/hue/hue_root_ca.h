/**
 * @file hue_root_ca.h
 * @brief Signify private root CAs that sign Philips Hue Bridge HTTPS certificates.
 *
 * Hue bridges serve HTTPS with a certificate whose subject CN is the bridge id
 * (16 hex digits) and that chains to one of these roots, not to any public CA.
 * Signify publishes them at
 * https://developers.meethue.com/develop/application-design-guidance/using-https/
 * and recommends checking the chain against them and the CN against the bridge id.
 *
 * SHA-256 fingerprints of the DER certificates:
 * - C=NL, O=Philips Hue, CN=root-bridge (2017-01-01 .. 2038-01-19):
 *   f0bd8e6509e82f774d63bc009d5388c969fe3dcf7d6d541d6351b72b898d8acf
 * - C=NL, O=Signify Hue, CN=Hue Root CA 01 (2025-02-25 .. 2050-12-31):
 *   d8b89448b2af8e1676185ac07219ee9dcbc8f01c122a026a2a4b7b5cfe0328b8
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Both roots as one zero-terminated PEM bundle.
 *
 * Static data, valid for the lifetime of the firmware.
 */
extern const char hue_root_ca_pem[];

#ifdef __cplusplus
}
#endif
