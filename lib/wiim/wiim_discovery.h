/**
 * @file wiim_discovery.h
 * @brief Collect WiiM / LinkPlay players from mDNS answers.
 *
 * Players advertise the DNS-SD service `_linkplay._tcp`. A query for it is
 * answered with one frame per player holding a PTR record that names the
 * player (`<name>._linkplay._tcp.local`) and, as additional records, its SRV,
 * TXT and A records. This module turns the records of those frames into a
 * list of player names and IPv4 addresses. Sending the query is the caller's
 * job (lwIP `mdns_search_service()` with @ref WIIM_DISCOVERY_SERVICE).
 *
 * Feed every record of a frame in order, flagging the first and the last;
 * a player is taken when its frame holds both its PTR record and an A record.
 *
 * Pure byte processing; no allocation.
 */
#pragma once

#include <lan_http/lan_http.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIIM_DISCOVERY_SERVICE     "_linkplay" /**< DNS-SD service name, protocol TCP. */
#define WIIM_DISCOVERY_PLAYERS_MAX (8) /**< Players kept; further ones are dropped. */
#define WIIM_DISCOVERY_NAME_SIZE   (64) /**< Longest kept name, terminator included. */

#define WIIM_DISCOVERY_RECORD_A   (1) /**< DNS record type A. */
#define WIIM_DISCOVERY_RECORD_PTR (12) /**< DNS record type PTR. */

/** One player found. */
typedef struct {
    char name[WIIM_DISCOVERY_NAME_SIZE]; /**< Advertised name, control characters replaced. */
    char host[LAN_HTTP_IPV4_SIZE]; /**< IPv4 address. */
} WiimDiscoveryPlayer;

/** Collected players and the frame being read. */
typedef struct {
    WiimDiscoveryPlayer players[WIIM_DISCOVERY_PLAYERS_MAX]; /**< Players found, by first answer. */
    size_t count; /**< Number of valid entries in @c players. */
    WiimDiscoveryPlayer pending; /**< Player of the current frame. */
    bool is_pending_player; /**< The current frame named a player. */
    const char* service; /**< DNS-SD service matched, @ref WIIM_DISCOVERY_SERVICE by default. */
} WiimDiscovery;

/**
 * @brief Forget all players.
 *
 * @param[out] instance collector to clear
 */
void wiim_discovery_reset(WiimDiscovery* instance);

/**
 * @brief Forget all players and collect another DNS-SD service instead.
 *
 * Lets the collector find other devices the same way, e.g. Lutron
 * processors (`_lutron`).
 *
 * @param[out] instance collector to clear
 * @param[in] service service name without `._tcp`, kept by reference
 */
void wiim_discovery_reset_for_service(WiimDiscovery* instance, const char* service);

/**
 * @brief Add one record of an mDNS answer frame.
 *
 * @param[in,out] instance collector
 * @param[in] type DNS record type
 * @param[in] data record data; for PTR the uncompressed target name in DNS
 *                 label encoding, for A the four address bytes
 * @param[in] size number of bytes in @p data
 * @param[in] is_frame_first @c true for the first record of a frame
 * @param[in] is_frame_last @c true for the last record of a frame
 */
void wiim_discovery_add_record(
    WiimDiscovery* instance,
    uint16_t type,
    const uint8_t* data,
    size_t size,
    bool is_frame_first,
    bool is_frame_last);

/**
 * @brief Take the player of a frame whose last record never arrived.
 *
 * Call once after the search has stopped.
 *
 * @param[in,out] instance collector
 */
void wiim_discovery_finish(WiimDiscovery* instance);

#ifdef __cplusplus
}
#endif
