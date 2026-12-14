#include "wiim_scan.h"

#include <furi.h>
#include <network/network.h>
#include <lwip/tcpip.h>
#include <lwip/apps/mdns.h>

#define TAG "WiimScan"

#define WIIM_SCAN_DURATION_MS (3000U)
#define WIIM_SCAN_REPEAT_MS   (1000U)
#define WIIM_SCAN_STEP_MS     (100U)
#define WIIM_SCAN_QUERIES     (2U)

// Runs in the lwIP thread with the core lock held.
static void wiim_scan_result_callback(
    struct mdns_answer* answer,
    const char* varpart,
    int varlen,
    int flags,
    void* arg) {
    WiimDiscovery* discovery = arg;
    wiim_discovery_add_record(
        discovery,
        answer->info.type,
        (const uint8_t*)varpart,
        (varlen > 0) ? (size_t)varlen : 0,
        (flags & MDNS_SEARCH_RESULT_FIRST) != 0,
        (flags & MDNS_SEARCH_RESULT_LAST) != 0);
}

// Sends a new query, replacing the previous one. Takes the core lock.
static WiimScanStatus
    wiim_scan_query(WiimDiscovery* discovery, uint8_t* request_id, bool is_searching) {
    LOCK_TCPIP_CORE();

    if(is_searching) {
        mdns_search_stop(*request_id);
    }

    struct netif* netif = network_find_netif(NetworkNetifWifi);
    const bool is_connected = (netif != NULL) && netif_is_up(netif) && netif_is_link_up(netif) &&
                              !ip4_addr_isany(netif_ip4_addr(netif));
    const err_t err = is_connected ? mdns_search_service(
                                         NULL,
                                         discovery->service,
                                         DNSSD_PROTO_TCP,
                                         netif,
                                         wiim_scan_result_callback,
                                         discovery,
                                         request_id) :
                                     ERR_IF;

    UNLOCK_TCPIP_CORE();

    WiimScanStatus status = WiimScanStatusOk;
    if(!is_connected) {
        status = WiimScanStatusNoWifi;
    } else if(err != ERR_OK) {
        FURI_LOG_W(TAG, "mDNS search failed (lwIP error %d)", err);
        status = WiimScanStatusFailed;
    }

    return status;
}

WiimScanStatus
    wiim_scan(WiimDiscovery* discovery, WiimScanShouldStopCallback should_stop, void* context) {
    furi_check(discovery);
    furi_check(discovery->service);

    uint8_t request_id = 0;
    bool is_searching = false;
    WiimScanStatus status = WiimScanStatusOk;

    for(uint32_t elapsed_ms = 0;
        (elapsed_ms < WIIM_SCAN_DURATION_MS) && (status == WiimScanStatusOk);
        elapsed_ms += WIIM_SCAN_STEP_MS) {
        const bool is_query_due = ((elapsed_ms % WIIM_SCAN_REPEAT_MS) == 0) &&
                                  ((elapsed_ms / WIIM_SCAN_REPEAT_MS) < WIIM_SCAN_QUERIES);
        if(is_query_due) {
            status = wiim_scan_query(discovery, &request_id, is_searching);
            is_searching = (status == WiimScanStatusOk);
        }

        if(status == WiimScanStatusOk) {
            furi_delay_ms(WIIM_SCAN_STEP_MS);
            if((should_stop != NULL) && should_stop(context)) {
                status = WiimScanStatusCancelled;
            }
        }
    }

    if(is_searching) {
        LOCK_TCPIP_CORE();
        mdns_search_stop(request_id);
        UNLOCK_TCPIP_CORE();
    }

    // No answer is delivered after the stop, so the list is ours again.
    wiim_discovery_finish(discovery);

    return status;
}
