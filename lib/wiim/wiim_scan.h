/**
 * @file wiim_scan.h
 * @brief Search the Wi-Fi network for DNS-SD services with lwIP mDNS.
 *
 * Fills a @ref WiimDiscovery collector: WiiM players by default, or any other
 * service chosen with wiim_discovery_reset_for_service() before the call.
 * Blocks for about three seconds; call it from a worker thread.
 */
#pragma once

#include "wiim_discovery.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Outcome of a search. */
typedef enum {
    WiimScanStatusOk, /**< Search ran; the collector holds what answered (maybe nothing). */
    WiimScanStatusNoWifi, /**< Wi-Fi is not connected. */
    WiimScanStatusFailed, /**< lwIP refused the search. */
    WiimScanStatusCancelled, /**< The stop callback asked to stop. */
} WiimScanStatus;

/** Return @c true to end the search early. */
typedef bool (*WiimScanShouldStopCallback)(void* context);

/**
 * @brief Query twice, a second apart, and collect answers for three seconds.
 *
 * @param[in,out] discovery collector, already reset for the wanted service
 * @param[in] should_stop polled every 100 ms, may be NULL
 * @param[in] context passed to @p should_stop
 * @returns how the search ended
 */
WiimScanStatus
    wiim_scan(WiimDiscovery* discovery, WiimScanShouldStopCallback should_stop, void* context);

#ifdef __cplusplus
}
#endif
