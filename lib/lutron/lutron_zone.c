#include "lutron_zone.h"

#define LUTRON_ZONE_URL_SIZE        (48)
#define LUTRON_ZONE_READ_TIMEOUT_MS (10000U)
#define LUTRON_ZONE_SEND_TIMEOUT_MS (10000U)

static const char* const lutron_zone_move_names[] = {
    [LutronZoneMoveRaise] = "Raise",
    [LutronZoneMoveLower] = "Lower",
    [LutronZoneMoveStop] = "Stop",
};

static cJSON* lutron_zone_make_command(cJSON** out_command, const char* command_type) {
    cJSON* body = cJSON_CreateObject();
    *out_command = cJSON_AddObjectToObject(body, "Command");
    cJSON_AddStringToObject(*out_command, "CommandType", command_type);
    return body;
}

LutronZoneKind lutron_zone_kind_from_control_type(const char* control_type) {
    furi_check(control_type);

    LutronZoneKind kind = LutronZoneKindLevel;
    if((strcmp(control_type, "SpectrumTune") == 0) || (strcmp(control_type, "ColorTune") == 0)) {
        kind = LutronZoneKindSpectrum;
    } else if(strcmp(control_type, "WhiteTune") == 0) {
        kind = LutronZoneKindWhiteTune;
    }

    return kind;
}

bool lutron_zone_control_type_is_shade(const char* control_type) {
    furi_check(control_type);
    return (strstr(control_type, "Shade") != NULL) || (strstr(control_type, "Tilt") != NULL) ||
           (strstr(control_type, "Drape") != NULL) || (strstr(control_type, "Venetian") != NULL);
}

bool lutron_zone_kind_has_kelvin(LutronZoneKind kind) {
    return (kind == LutronZoneKindSpectrum) || (kind == LutronZoneKindWhiteTune);
}

cJSON* lutron_zone_make_level_body(LutronZoneKind kind, uint32_t level) {
    furi_check(level <= LUTRON_ZONE_LEVEL_MAX);

    cJSON* command = NULL;
    cJSON* body = NULL;

    if(kind == LutronZoneKindSpectrum) {
        body = lutron_zone_make_command(&command, "GoToSpectrumTuningLevel");
        cJSON* parameters = cJSON_AddObjectToObject(command, "SpectrumTuningLevelParameters");
        cJSON_AddNumberToObject(parameters, "Level", level);
    } else if(kind == LutronZoneKindWhiteTune) {
        body = lutron_zone_make_command(&command, "GoToWhiteTuningLevel");
        cJSON* parameters = cJSON_AddObjectToObject(command, "WhiteTuningLevelParameters");
        cJSON_AddNumberToObject(parameters, "Level", level);
    } else {
        body = lutron_zone_make_command(&command, "GoToLevel");
        cJSON* parameter = cJSON_CreateObject();
        cJSON_AddStringToObject(parameter, "Type", "Level");
        cJSON_AddNumberToObject(parameter, "Value", level);
        cJSON* parameters = cJSON_AddArrayToObject(command, "Parameter");
        cJSON_AddItemToArray(parameters, parameter);
    }

    return body;
}

cJSON* lutron_zone_make_kelvin_body(LutronZoneKind kind, uint32_t kelvin) {
    furi_check(lutron_zone_kind_has_kelvin(kind));
    furi_check((kelvin >= LUTRON_ZONE_KELVIN_MIN) && (kelvin <= LUTRON_ZONE_KELVIN_MAX));

    cJSON* command = NULL;
    cJSON* body = NULL;
    cJSON* white = NULL;

    if(kind == LutronZoneKindSpectrum) {
        body = lutron_zone_make_command(&command, "GoToSpectrumTuningLevel");
        cJSON* parameters = cJSON_AddObjectToObject(command, "SpectrumTuningLevelParameters");
        cJSON* color = cJSON_AddObjectToObject(parameters, "ColorTuningStatus");
        white = cJSON_AddObjectToObject(color, "WhiteTuningLevel");
    } else {
        body = lutron_zone_make_command(&command, "GoToWhiteTuningLevel");
        cJSON* parameters = cJSON_AddObjectToObject(command, "WhiteTuningLevelParameters");
        white = cJSON_AddObjectToObject(parameters, "WhiteTuningLevel");
    }
    cJSON_AddNumberToObject(white, "Kelvin", kelvin);

    return body;
}

bool lutron_zone_kind_has_hue(LutronZoneKind kind) {
    return kind == LutronZoneKindSpectrum;
}

cJSON* lutron_zone_make_hue_body(LutronZoneKind kind, uint32_t hue, uint32_t saturation) {
    furi_check(lutron_zone_kind_has_hue(kind));
    furi_check(hue < LUTRON_ZONE_HUE_COUNT);
    furi_check(saturation <= LUTRON_ZONE_SATURATION_MAX);

    cJSON* command = NULL;
    cJSON* body = lutron_zone_make_command(&command, "GoToSpectrumTuningLevel");
    cJSON* parameters = cJSON_AddObjectToObject(command, "SpectrumTuningLevelParameters");
    cJSON* color = cJSON_AddObjectToObject(parameters, "ColorTuningStatus");
    cJSON* hsv = cJSON_AddObjectToObject(color, "HSVTuningLevel");
    cJSON_AddNumberToObject(hsv, "Hue", hue);
    cJSON_AddNumberToObject(hsv, "Saturation", saturation);

    return body;
}

cJSON* lutron_zone_make_move_body(LutronZoneMove move) {
    furi_check(move < COUNT_OF(lutron_zone_move_names));
    cJSON* command = NULL;
    return lutron_zone_make_command(&command, lutron_zone_move_names[move]);
}

bool lutron_zone_read_kind(
    LutronLeap* leap,
    uint32_t zone_id,
    LutronZoneKind* out_kind,
    bool* out_is_shade,
    FuriString* out_name,
    FuriString* error) {
    furi_check(leap);
    furi_check(out_kind);
    furi_check(error);

    char url[LUTRON_ZONE_URL_SIZE];
    snprintf(url, sizeof(url), "/zone/%lu", zone_id);

    cJSON* response =
        lutron_leap_request(leap, "ReadRequest", url, NULL, LUTRON_ZONE_READ_TIMEOUT_MS);
    const cJSON* zone = lutron_leap_get_body_item(response, "Zone");
    const cJSON* control_type = cJSON_GetObjectItemCaseSensitive(zone, "ControlType");
    const cJSON* name = cJSON_GetObjectItemCaseSensitive(zone, "Name");
    bool is_read = false;

    if(response == NULL) {
        furi_string_printf(error, "Reading zone %lu: %s", zone_id, lutron_leap_get_error(leap));
    } else if(lutron_leap_get_status(response) != LUTRON_LEAP_STATUS_OK) {
        furi_string_printf(
            error, "No zone %lu (status %d)", zone_id, lutron_leap_get_status(response));
    } else if(!cJSON_IsString(control_type)) {
        furi_string_printf(error, "Zone %lu has no control type", zone_id);
    } else {
        *out_kind = lutron_zone_kind_from_control_type(control_type->valuestring);
        if(out_is_shade != NULL) {
            *out_is_shade = lutron_zone_control_type_is_shade(control_type->valuestring);
        }
        if(out_name != NULL) {
            furi_string_set_str(out_name, cJSON_IsString(name) ? name->valuestring : "?");
        }
        is_read = true;
    }

    cJSON_Delete(response);
    return is_read;
}

bool lutron_zone_post(LutronLeap* leap, uint32_t zone_id, cJSON* body) {
    furi_check(leap);
    furi_check(body);

    char url[LUTRON_ZONE_URL_SIZE];
    snprintf(url, sizeof(url), "/zone/%lu/commandprocessor", zone_id);
    return lutron_leap_post(leap, "CreateRequest", url, body);
}

bool lutron_zone_command(LutronLeap* leap, uint32_t zone_id, cJSON* body, FuriString* error) {
    furi_check(leap);
    furi_check(body);
    furi_check(error);

    char url[LUTRON_ZONE_URL_SIZE];
    snprintf(url, sizeof(url), "/zone/%lu/commandprocessor", zone_id);

    cJSON* response =
        lutron_leap_request(leap, "CreateRequest", url, body, LUTRON_ZONE_SEND_TIMEOUT_MS);
    const int status = lutron_leap_get_status(response);
    const bool is_accepted = (status == LUTRON_LEAP_STATUS_CREATED) ||
                             (status == LUTRON_LEAP_STATUS_OK);

    if(response == NULL) {
        furi_string_printf(error, "Zone %lu: %s", zone_id, lutron_leap_get_error(leap));
    } else if(!is_accepted) {
        furi_string_printf(error, "Zone %lu refused the command (status %d)", zone_id, status);
    }

    cJSON_Delete(response);
    return is_accepted;
}
