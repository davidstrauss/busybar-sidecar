/**
 * @file hue_events.h
 * @brief Parser for the Hue bridge event stream (`/eventstream/clip/v2`).
 *
 * The bridge sends Server-Sent Events whose `data:` lines hold a JSON array of
 * containers (`{"type":"update","data":[resource, ...]}`). This parser splits
 * the decoded body into lines, parses each `data:` line and hands every
 * resource item to a callback. Lines longer than @ref HUE_EVENTS_LINE_SIZE_MAX
 * are dropped with a warning.
 *
 * Not thread safe; feed one instance from one thread.
 */
#pragma once

#include <furi.h>
#include <cjson/cJSON.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUE_EVENTS_LINE_SIZE_MAX (16UL * 1024UL) /**< Longest `data:` line kept. */

/** Opaque parser instance. */
typedef struct HueEvents HueEvents;

/**
 * @brief Called for each resource item of each event.
 *
 * @param[in] container_type container type, e.g. `update`, or `?` if missing
 * @param[in] item resource JSON object, valid only during the call
 * @param[in,out] context user context
 */
typedef void (*HueEventsItemCallback)(const char* container_type, const cJSON* item, void* context);

/**
 * @brief Allocate a parser.
 *
 * @param[in] callback receives each resource item
 * @param[in,out] context context passed to @p callback
 * @returns pointer to the new instance, free with hue_events_free()
 */
HueEvents* hue_events_alloc(HueEventsItemCallback callback, void* context);

/**
 * @brief Free a parser.
 *
 * @param[in,out] instance pointer to the instance
 */
void hue_events_free(HueEvents* instance);

/**
 * @brief Forget any partial line, e.g. before a new connection.
 *
 * @param[in,out] instance pointer to the instance
 */
void hue_events_reset(HueEvents* instance);

/**
 * @brief Feed decoded body bytes; matches @c LanHttpStreamCallback.
 *
 * @param[in] data body bytes
 * @param[in] data_size number of bytes
 * @param[in,out] context the @c HueEvents instance
 */
void hue_events_feed(const char* data, size_t data_size, void* context);

/**
 * @brief Get the number of items passed to the callback since allocation.
 *
 * @param[in] instance pointer to the instance
 * @returns item count
 */
uint32_t hue_events_get_item_count(const HueEvents* instance);

/**
 * @brief Get a string member of an item.
 *
 * @param[in] item JSON object
 * @param[in] key member name
 * @returns the string, valid as long as @p item, or @c NULL if missing or not a string
 */
const char* hue_events_get_string(const cJSON* item, const char* key);

/**
 * @brief Get the event of a `button` resource item.
 *
 * @param[in] item resource JSON object
 * @returns `button.button_report.event`, else `button.last_event`, else @c NULL;
 *          valid as long as @p item. Values include `initial_press`,
 *          `short_release`, `long_press`, `long_release` and `repeat`.
 */
const char* hue_events_get_button_event(const cJSON* item);

#ifdef __cplusplus
}
#endif
