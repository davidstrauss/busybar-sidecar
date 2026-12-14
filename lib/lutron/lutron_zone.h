/**
 * @file lutron_zone.h
 * @brief Read and command Lutron zones (lights, shades) over LEAP.
 *
 * A zone is one load: a dimmer, a switch, a shade or a tunable light. It is
 * commanded with a CreateRequest to `/zone/<id>/commandprocessor`; the command
 * depends on the zone's ControlType, which lutron_zone_set_level() reads
 * first.
 */
#pragma once

#include "lutron_leap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUTRON_ZONE_LEVEL_MAX      (100U) /**< Full on, or a shade fully open. */
#define LUTRON_ZONE_KELVIN_MIN     (1400U) /**< Warmest white accepted. */
#define LUTRON_ZONE_KELVIN_MAX     (10000U) /**< Coolest white accepted. */
#define LUTRON_ZONE_HUE_COUNT      (360U) /**< Hues are 0..359 degrees. */
#define LUTRON_ZONE_SATURATION_MAX (100U) /**< Fully saturated colour. */

/** How a zone is commanded, from its ControlType. */
typedef enum {
    LutronZoneKindLevel, /**< Dimmed, Switched, Shade and others: GoToLevel. */
    LutronZoneKindSpectrum, /**< SpectrumTune, ColorTune: GoToSpectrumTuningLevel. */
    LutronZoneKindWhiteTune, /**< WhiteTune: GoToWhiteTuningLevel. */
} LutronZoneKind;

/** Commands for a moving load. */
typedef enum {
    LutronZoneMoveRaise,
    LutronZoneMoveLower,
    LutronZoneMoveStop,
} LutronZoneMove;

/**
 * @brief How to command a zone of the given ControlType.
 *
 * @param[in] control_type e.g. "Dimmed", "SpectrumTune"
 * @return the kind; unknown types are commanded by level
 */
LutronZoneKind lutron_zone_kind_from_control_type(const char* control_type);

/**
 * @brief Whether a ControlType is a shade, drape or blind.
 *
 * @param[in] control_type e.g. "Shade"
 * @return true for moving loads
 */
bool lutron_zone_control_type_is_shade(const char* control_type);

/**
 * @brief Whether a kind takes a colour temperature.
 *
 * @param[in] kind zone kind
 * @return true for tunable whites and spectrum lights
 */
bool lutron_zone_kind_has_kelvin(LutronZoneKind kind);

/**
 * @brief The body of a level command.
 *
 * @param[in] kind zone kind
 * @param[in] level 0..@ref LUTRON_ZONE_LEVEL_MAX
 * @return the body, to be freed with cJSON_Delete()
 */
cJSON* lutron_zone_make_level_body(LutronZoneKind kind, uint32_t level);

/**
 * @brief The body of a colour temperature command.
 *
 * @param[in] kind zone kind; must take a colour temperature
 * @param[in] kelvin @ref LUTRON_ZONE_KELVIN_MIN..@ref LUTRON_ZONE_KELVIN_MAX
 * @return the body, to be freed with cJSON_Delete()
 */
cJSON* lutron_zone_make_kelvin_body(LutronZoneKind kind, uint32_t kelvin);

/**
 * @brief Whether a kind takes a colour from the spectrum (Ketra).
 *
 * @param[in] kind zone kind
 * @return true for spectrum lights
 */
bool lutron_zone_kind_has_hue(LutronZoneKind kind);

/**
 * @brief The body of a spectrum colour command.
 *
 * @param[in] kind zone kind; must take a hue
 * @param[in] hue 0..@ref LUTRON_ZONE_HUE_COUNT - 1 degrees
 * @param[in] saturation 0..@ref LUTRON_ZONE_SATURATION_MAX
 * @return the body, to be freed with cJSON_Delete()
 */
cJSON* lutron_zone_make_hue_body(LutronZoneKind kind, uint32_t hue, uint32_t saturation);

/**
 * @brief The body of a raise, lower or stop command.
 *
 * @param[in] move the command
 * @return the body, to be freed with cJSON_Delete()
 */
cJSON* lutron_zone_make_move_body(LutronZoneMove move);

/**
 * @brief Read a zone's definition and tell how to command it.
 *
 * @param[in,out] leap open connection
 * @param[in] zone_id zone number
 * @param[out] out_kind the kind
 * @param[out] out_is_shade whether it is a moving load, or NULL
 * @param[out] out_name the zone's name, or NULL
 * @param[out] error why it failed
 * @return true on success
 */
bool lutron_zone_read_kind(
    LutronLeap* leap,
    uint32_t zone_id,
    LutronZoneKind* out_kind,
    bool* out_is_shade,
    FuriString* out_name,
    FuriString* error);

/**
 * @brief Post a command body to a zone without waiting for the answer.
 *
 * @param[in,out] leap open connection
 * @param[in] zone_id zone number
 * @param[in] body command body; ownership passes to this call
 * @return true when queued
 */
bool lutron_zone_post(LutronLeap* leap, uint32_t zone_id, cJSON* body);

/**
 * @brief Send a command body to a zone and check that it was accepted.
 *
 * @param[in,out] leap open connection
 * @param[in] zone_id zone number
 * @param[in] body command body; ownership passes to this call
 * @param[out] error why it failed
 * @return true when accepted
 */
bool lutron_zone_command(LutronLeap* leap, uint32_t zone_id, cJSON* body, FuriString* error);

#ifdef __cplusplus
}
#endif
