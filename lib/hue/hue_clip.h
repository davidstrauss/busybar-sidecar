/**
 * @file hue_clip.h
 * @brief Hue bridge API paths and request bodies shared by the Hue users.
 *
 * CLIP v2 resources live under `/clip/v2/resource/<type>[/<id>]` and need the
 * `hue-application-key` header (see hue_bridge_prepare_request()).
 */
#pragma once

#define HUE_CLIP_PATH_LIGHT         "/clip/v2/resource/light" /**< Light collection. */
#define HUE_CLIP_PATH_SCENE         "/clip/v2/resource/scene" /**< Scene collection. */
#define HUE_CLIP_PATH_BRIDGE        "/clip/v2/resource/bridge" /**< Bridge resource. */
#define HUE_CLIP_PATH_EVENT_STREAM  "/eventstream/clip/v2" /**< Server-Sent Events stream. */
#define HUE_CLIP_PATH_PUBLIC_CONFIG "/api/0/config" /**< Unauthenticated bridge info. */
#define HUE_CLIP_PATH_PAIR          "/api" /**< Application key request (link button). */
#define HUE_CLIP_PATH_RESOURCE_SIZE (96) /**< Buffer size for a collection path plus an id. */

#define HUE_CLIP_BODY_RECALL    "{\"recall\":{\"action\":\"active\"}}" /**< Scene: activate. */
#define HUE_CLIP_BODY_LIGHT_ON  "{\"on\":{\"on\":true}}" /**< Light: switch on. */
#define HUE_CLIP_BODY_LIGHT_OFF "{\"on\":{\"on\":false}}" /**< Light: switch off. */

#define HUE_CLIP_HTTP_STATUS_OK (200) /**< Success status of every CLIP call. */
