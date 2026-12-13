/**
 * @file wiim_presets.h
 * @brief Parser for the preset list a WiiM / LinkPlay device returns over UPnP.
 *
 * The device answers `PlayQueue#GetKeyMapping` with a SOAP envelope whose
 * `QueueContext` argument holds an XML-escaped `KeyList` document:
 * `<KeyList><MaxNumber>N</MaxNumber><Key0/><Key1><Name>…</Name>…</Key1>…</KeyList>`.
 * Key numbers are the 1-based preset numbers used by `MCUKeyShortClick:N`.
 *
 * Pure string processing; no allocation outlives the call.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIIM_PRESETS_NAME_SIZE (128) /**< Longer preset names are truncated. */

/**
 * @brief Called once per preset slot that has a name, in document order.
 *
 * @param[in] number 1-based preset number
 * @param[in] name zero-terminated, unescaped name, valid only during the call
 * @param[in,out] context user context
 */
typedef void (*WiimPresetsCallback)(uint32_t number, const char* name, void* context);

/**
 * @brief Parse a GetKeyMapping SOAP response.
 *
 * @param[in] response zero-terminated SOAP response body
 * @param[in] callback receives each named preset
 * @param[in,out] context context passed to @p callback
 * @param[out] out_max_number receives the `MaxNumber` value, or 0 if absent
 * @returns @c true if a KeyList was found
 */
bool wiim_presets_parse(
    const char* response,
    WiimPresetsCallback callback,
    void* context,
    uint32_t* out_max_number);

#ifdef __cplusplus
}
#endif
