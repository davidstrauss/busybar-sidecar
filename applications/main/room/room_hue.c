#include "room_hue.h"

#include <hue/hue_bridge.h>
#include <hue/hue_clip.h>
#include <hue/hue_events.h>
#include <cjson/cJSON.h>
#include <math.h>

#define TAG "RoomHue"

// One TLS client at a time.
#define ROOM_HUE_STACK_SIZE      (12U * 1024U)
#define ROOM_HUE_LIGHTS_MAX      (ROOM_CONFIG_TARGETS_MAX * ROOM_CONFIG_HUE_MAX)
#define ROOM_HUE_STEP_MS         (50U)
#define ROOM_HUE_RETRY_MS        (5000U)
#define ROOM_HUE_GRACE_MS        (30000U) // failures this soon still show "connecting"
#define ROOM_HUE_GRACE_RETRY_MS  (2000U)
#define ROOM_HUE_REFRESH_MS      (15000U) // polling, when the event stream is unavailable
#define ROOM_HUE_STREAM_MS       (10U * 60U * 1000U) // reopened, with a full read, this often
#define ROOM_HUE_STREAM_RETRY_MS (60000U) // after the stream failed, poll this long
#define ROOM_HUE_SEND_MS         (300U) // between rounds of commands, at the least
#define ROOM_HUE_SETTLE_MS       (500U) // quiet after a command before the stream reopens
#define ROOM_HUE_TIMEOUT_MS      (8000U)
#define ROOM_HUE_RESPONSE_MAX    (16U * 1024U)
#define ROOM_HUE_FLAG_STOP       (1U << 0)
#define ROOM_HUE_LEVEL_NONE      (-1)
#define ROOM_HUE_LEVEL_FULL      (100U)
#define ROOM_HUE_MIREK_MIN       (153U)
#define ROOM_HUE_MIREK_MAX       (500U)
#define ROOM_HUE_MIREK_PER_K     (1000000UL)
#define ROOM_HUE_HTTP_NOT_FOUND  (404)
#define ROOM_HUE_BODY_SIZE       (160)
#define ROOM_HUE_XY_SCALE        (10000U) // xy sent as 0.xxxx
#define ROOM_HUE_PATH_GROUP      "/clip/v2/resource/grouped_light"

typedef struct {
    char id[ROOM_CONFIG_HUE_ID_SIZE];
    uint32_t target_mask; // bit per target that lists it

    // Thread only
    bool is_defined;
    bool is_missing;
    bool is_group;

    // Guarded by the mutex
    bool is_known;
    bool has_kelvin;
    bool has_hue;
    bool is_hue; // showing a colour (xy), not a white
    bool is_on;
    uint8_t brightness; // 1..100, kept while off; events report only what changed
    uint16_t kelvin;
    uint16_t hue;
    int16_t pending_level;
    bool has_pending_color;
    RoomColor pending_color;
} RoomHueLight;

struct RoomHue {
    RoomHueCallback callback;
    void* context;
    FuriThread* thread;
    FuriMutex* mutex;

    RoomHueLight lights[ROOM_HUE_LIGHTS_MAX];
    size_t light_count;
    RoomLink link; // guarded by the mutex
    uint32_t trying_since_tick; // thread: start, or when the link was last lost

    // Thread only
    LanHttp* http;
    HueBridge* bridge;
    FuriString* headers;
    FuriString* body;
    FuriString* error;
    HueEvents* events;
    uint32_t last_refresh_tick;
    uint32_t last_send_tick;
    uint32_t stream_retry_tick; // the stream failed: poll until then
    bool has_stream_failed;
    bool has_event_changes;
};

static bool room_hue_is_stopping(void) {
    return (furi_thread_flags_get() & ROOM_HUE_FLAG_STOP) != 0;
}

static bool room_hue_should_stop_callback(void* context) {
    UNUSED(context);
    return room_hue_is_stopping();
}

static bool room_hue_wait(uint32_t ms) {
    furi_thread_flags_wait(ROOM_HUE_FLAG_STOP, FuriFlagWaitAny | FuriFlagNoClear, ms);
    return !room_hue_is_stopping();
}

static uint32_t room_hue_ms_since(uint32_t tick) {
    return (furi_get_tick() - tick) * 1000U / furi_kernel_get_tick_frequency();
}

static void room_hue_set_link(RoomHue* instance, RoomLink link) {
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    const bool is_changed = instance->link != link;
    instance->link = link;
    furi_mutex_release(instance->mutex);

    if(is_changed) {
        instance->callback(instance->context);
    }
}

static uint16_t room_hue_kelvin_to_mirek(uint32_t kelvin) {
    const uint32_t mirek = ROOM_HUE_MIREK_PER_K / MAX(kelvin, 1U);
    return (uint16_t)CLAMP(mirek, ROOM_HUE_MIREK_MAX, ROOM_HUE_MIREK_MIN);
}

// Colour: a saturated hue and the CIE xy the bridge takes, through sRGB and the
// wide gamut conversion Philips documents for its lights.

static float room_hue_linear(float channel) {
    return (channel > 0.04045f) ? powf((channel + 0.055f) / 1.055f, 2.4f) : (channel / 12.92f);
}

static void room_hue_hue_to_xy(uint16_t hue, uint32_t* out_x, uint32_t* out_y) {
    // Fully saturated, full value: one channel at 1, one at 0, one between.
    const float sector = (float)(hue % ROOM_HUE_COUNT) / 60.0f;
    const float between = 1.0f - fabsf(fmodf(sector, 2.0f) - 1.0f);
    float rgb[3] = {0};
    const int index = (int)sector;
    static const uint8_t full[6] = {0, 1, 1, 2, 2, 0};
    static const uint8_t part[6] = {1, 0, 2, 1, 0, 2};
    rgb[full[index]] = 1.0f;
    rgb[part[index]] = between;

    const float r = room_hue_linear(rgb[0]);
    const float g = room_hue_linear(rgb[1]);
    const float b = room_hue_linear(rgb[2]);
    const float x = r * 0.664511f + g * 0.154324f + b * 0.162028f;
    const float y = r * 0.283881f + g * 0.668433f + b * 0.047685f;
    const float z = r * 0.000088f + g * 0.072310f + b * 0.986039f;
    const float sum = MAX(x + y + z, 0.0001f);

    *out_x = (uint32_t)(x / sum * (float)ROOM_HUE_XY_SCALE + 0.5f);
    *out_y = (uint32_t)(y / sum * (float)ROOM_HUE_XY_SCALE + 0.5f);
}

static uint16_t room_hue_xy_to_hue(float x, float y) {
    y = MAX(y, 0.0001f);
    const float big_x = x / y;
    const float big_z = (1.0f - x - y) / y;
    const float r = MAX(big_x * 1.656492f - 0.354851f - big_z * 0.255038f, 0.0f);
    const float g = MAX(-big_x * 0.707196f + 1.655397f + big_z * 0.036152f, 0.0f);
    const float b = MAX(big_x * 0.051713f - 0.121364f + big_z * 1.011530f, 0.0f);

    const float high = MAX(r, MAX(g, b));
    const float span = high - MIN(r, MIN(g, b));
    if(span <= 0.0f) {
        return 0;
    }
    float degrees = (high == r) ? 60.0f * fmodf((g - b) / span, 6.0f) :
                    (high == g) ? 60.0f * ((b - r) / span + 2.0f) :
                                  60.0f * ((r - g) / span + 4.0f);
    if(degrees < 0.0f) {
        degrees += (float)ROOM_HUE_COUNT;
    }
    return (uint16_t)((uint32_t)(degrees + 0.5f) % ROOM_HUE_COUNT);
}

static const char* room_hue_collection(const RoomHueLight* light) {
    return light->is_group ? ROOM_HUE_PATH_GROUP : HUE_CLIP_PATH_LIGHT;
}

// Returns the HTTP status, or 0 if no answer came.
static int room_hue_request(
    RoomHue* instance,
    const char* method,
    const char* collection,
    const char* id,
    const char* body) {
    char path[HUE_CLIP_PATH_RESOURCE_SIZE];
    snprintf(path, sizeof(path), "%s/%s", collection, id);

    LanHttpRequest request;
    hue_bridge_prepare_request(instance->bridge, true, instance->headers, &request);
    request.method = method;
    request.path = path;
    request.body = body;
    request.timeout_ms = ROOM_HUE_TIMEOUT_MS;
    request.response_size_max = ROOM_HUE_RESPONSE_MAX;

    int http_status = 0;
    const LanHttpStatus status =
        lan_http_request(instance->http, &request, &http_status, instance->body, instance->error);
    if(status != LanHttpStatusOk) {
        if(status != LanHttpStatusAborted) {
            FURI_LOG_W(TAG, "%s %s: %s", method, path, furi_string_get_cstr(instance->error));
        }
        http_status = 0;
    }

    return http_status;
}

static uint8_t room_hue_level(const RoomHueLight* light) {
    return light->is_on ? light->brightness : 0;
}

// Applies what a resource reports: a whole one read with GET, or the members
// an event says changed. Takes the mutex. Returns true if what the light shows
// changed.
static bool room_hue_apply_item(RoomHue* instance, RoomHueLight* light, const cJSON* item) {
    const cJSON* on =
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "on"), "on");
    const cJSON* brightness = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(item, "dimming"), "brightness");
    const cJSON* color_temperature = cJSON_GetObjectItemCaseSensitive(item, "color_temperature");
    const cJSON* mirek = cJSON_GetObjectItemCaseSensitive(color_temperature, "mirek");
    const cJSON* mirek_valid = cJSON_GetObjectItemCaseSensitive(color_temperature, "mirek_valid");
    const cJSON* color = cJSON_GetObjectItemCaseSensitive(item, "color");
    const cJSON* xy = cJSON_GetObjectItemCaseSensitive(color, "xy");
    const cJSON* x = cJSON_GetObjectItemCaseSensitive(xy, "x");
    const cJSON* y = cJSON_GetObjectItemCaseSensitive(xy, "y");

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    const RoomHueLight before = *light;

    if(cJSON_IsBool(on)) {
        light->is_on = cJSON_IsTrue(on);
        light->is_known = true;
    }
    if(cJSON_IsNumber(brightness)) {
        light->brightness = (uint8_t)CLAMP(brightness->valuedouble + 0.5, ROOM_HUE_LEVEL_FULL, 1);
    }
    // A grouped light does not report its colour, but takes one.
    light->has_kelvin = light->has_kelvin || light->is_group || cJSON_IsObject(color_temperature);
    light->has_hue = light->has_hue || light->is_group || cJSON_IsObject(color);

    // A valid colour temperature means a white; otherwise a colour shows its xy.
    if(cJSON_IsNumber(mirek) && (mirek->valueint > 0) && !cJSON_IsFalse(mirek_valid)) {
        light->kelvin = (uint16_t)(ROOM_HUE_MIREK_PER_K / (uint32_t)mirek->valueint);
        light->is_hue = false;
    } else if(cJSON_IsNumber(x) && cJSON_IsNumber(y)) {
        const bool is_white = cJSON_IsTrue(mirek_valid);
        if(!is_white) {
            light->hue = room_hue_xy_to_hue((float)x->valuedouble, (float)y->valuedouble);
            light->is_hue = true;
        }
    }

    const bool is_changed = memcmp(&before, light, sizeof(RoomHueLight)) != 0;
    furi_mutex_release(instance->mutex);
    return is_changed;
}

// Applies a GET response.
static bool room_hue_apply(RoomHue* instance, RoomHueLight* light) {
    cJSON* json = cJSON_Parse(furi_string_get_cstr(instance->body));
    const cJSON* data = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(json, "data"), 0);
    const bool is_changed = cJSON_IsObject(data) && room_hue_apply_item(instance, light, data);

    cJSON_Delete(json);
    furi_string_reset(instance->body);
    return is_changed;
}

// Finds out whether an id is a light or a grouped light, and reads it.
// Returns false if the bridge did not answer.
static bool room_hue_define(RoomHue* instance, RoomHueLight* light) {
    int status = room_hue_request(instance, "GET", HUE_CLIP_PATH_LIGHT, light->id, NULL);
    if(status == ROOM_HUE_HTTP_NOT_FOUND) {
        status = room_hue_request(instance, "GET", ROOM_HUE_PATH_GROUP, light->id, NULL);
        light->is_group = true;
    }

    if(status == HUE_CLIP_HTTP_STATUS_OK) {
        light->is_defined = true;
        room_hue_apply(instance, light);
    } else if(status != 0) {
        FURI_LOG_W(TAG, "Hue id %s: HTTP %d; leaving it out", light->id, status);
        light->is_missing = true;
    }

    return status != 0;
}

static bool room_hue_refresh(RoomHue* instance) {
    bool is_online = true;
    bool is_changed = false;

    for(size_t i = 0; (i < instance->light_count) && is_online && !room_hue_is_stopping(); ++i) {
        RoomHueLight* light = &instance->lights[i];
        if(light->is_missing) {
            continue;
        }
        if(!light->is_defined) {
            is_online = room_hue_define(instance, light);
            is_changed = is_changed || light->is_defined;
            continue;
        }

        const int status =
            room_hue_request(instance, "GET", room_hue_collection(light), light->id, NULL);
        is_online = status != 0;
        if(status == HUE_CLIP_HTTP_STATUS_OK) {
            is_changed = room_hue_apply(instance, light) || is_changed;
        }
    }

    instance->last_refresh_tick = furi_get_tick();
    if(is_changed) {
        instance->callback(instance->context);
    }
    return is_online;
}

// Sends the latest wish for each light. Returns false if the bridge did not answer.
static bool room_hue_send_pending(RoomHue* instance) {
    bool is_online = true;

    for(size_t i = 0; (i < instance->light_count) && is_online; ++i) {
        RoomHueLight* light = &instance->lights[i];

        furi_mutex_acquire(instance->mutex, FuriWaitForever);
        const int16_t level = light->pending_level;
        const RoomColor color = light->pending_color;
        const bool has_kelvin = light->has_pending_color && !color.is_hue && light->has_kelvin;
        const bool has_hue = light->has_pending_color && color.is_hue && light->has_hue;
        light->pending_level = ROOM_HUE_LEVEL_NONE;
        light->has_pending_color = false;
        furi_mutex_release(instance->mutex);

        if(!light->is_defined || ((level == ROOM_HUE_LEVEL_NONE) && !has_kelvin && !has_hue)) {
            continue;
        }

        char body[ROOM_HUE_BODY_SIZE];
        if(level == 0) {
            snprintf(body, sizeof(body), "%s", HUE_CLIP_BODY_LIGHT_OFF);
        } else {
            const uint32_t brightness = (level != ROOM_HUE_LEVEL_NONE) ? (uint32_t)level : 0U;
            int size = snprintf(body, sizeof(body), "{\"on\":{\"on\":true}");
            if(brightness > 0) {
                size += snprintf(
                    body + size,
                    sizeof(body) - (size_t)size,
                    ",\"dimming\":{\"brightness\":%lu}",
                    brightness);
            }
            if(has_kelvin) {
                size += snprintf(
                    body + size,
                    sizeof(body) - (size_t)size,
                    ",\"color_temperature\":{\"mirek\":%u}",
                    room_hue_kelvin_to_mirek(color.kelvin));
            } else if(has_hue) {
                uint32_t x = 0;
                uint32_t y = 0;
                room_hue_hue_to_xy(color.hue, &x, &y);
                size += snprintf(
                    body + size,
                    sizeof(body) - (size_t)size,
                    ",\"color\":{\"xy\":{\"x\":0.%04lu,\"y\":0.%04lu}}",
                    x,
                    y);
            }
            snprintf(body + size, sizeof(body) - (size_t)size, "}");
        }

        const int status =
            room_hue_request(instance, "PUT", room_hue_collection(light), light->id, body);
        is_online = status != 0;
        if((status != 0) && (status != HUE_CLIP_HTTP_STATUS_OK)) {
            FURI_LOG_W(TAG, "PUT %s: HTTP %d", light->id, status);
        }
        furi_string_reset(instance->body);
    }

    return is_online;
}

static bool room_hue_has_pending(RoomHue* instance) {
    bool has_pending = false;
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    for(size_t i = 0; (i < instance->light_count) && !has_pending; ++i) {
        has_pending = (instance->lights[i].pending_level != ROOM_HUE_LEVEL_NONE) ||
                      instance->lights[i].has_pending_color;
    }
    furi_mutex_release(instance->mutex);
    return has_pending;
}

// Event stream: the bridge pushes what changes, from any app or switch.

static void room_hue_event_callback(const char* container_type, const cJSON* item, void* context) {
    RoomHue* instance = context;
    const char* id = hue_events_get_string(item, "id");
    if((strcmp(container_type, "update") != 0) || (id == NULL)) {
        return;
    }

    for(size_t i = 0; i < instance->light_count; ++i) {
        RoomHueLight* light = &instance->lights[i];
        if(light->is_defined && (strcmp(light->id, id) == 0) &&
           room_hue_apply_item(instance, light, item)) {
            instance->has_event_changes = true;
        }
    }
}

static void room_hue_stream_data_callback(const char* data, size_t data_size, void* context) {
    RoomHue* instance = context;
    hue_events_feed(data, data_size, instance->events);

    // One notification per chunk, however many lights it changed.
    if(instance->has_event_changes) {
        instance->has_event_changes = false;
        instance->callback(instance->context);
    }
}

// The stream gives way to a command within a poll (100 ms).
static bool room_hue_stream_should_stop_callback(void* context) {
    RoomHue* instance = context;
    return room_hue_is_stopping() || room_hue_has_pending(instance);
}

// Holds the stream open until a command is due or it has been open long
// enough. Returns false if it could not be opened or broke.
static bool room_hue_stream(RoomHue* instance) {
    LanHttpRequest request;
    hue_bridge_prepare_request(instance->bridge, true, instance->headers, &request);
    request.method = "GET";
    request.path = HUE_CLIP_PATH_EVENT_STREAM;

    hue_events_reset(instance->events);
    lan_http_set_should_stop_callback(
        instance->http, room_hue_stream_should_stop_callback, instance);

    int http_status = 0;
    const LanHttpStatus status = lan_http_stream(
        instance->http,
        &request,
        ROOM_HUE_STREAM_MS,
        room_hue_stream_data_callback,
        instance,
        &http_status,
        instance->error);

    lan_http_set_should_stop_callback(instance->http, room_hue_should_stop_callback, NULL);

    const bool is_ok = (status == LanHttpStatusOk) || (status == LanHttpStatusAborted);
    if(!is_ok) {
        FURI_LOG_W(
            TAG,
            "Event stream: %s (HTTP %d); polling for a while",
            furi_string_get_cstr(instance->error),
            http_status);
    }
    return is_ok;
}

// Soon after starting, or after losing the link, Wi-Fi may still be coming up:
// a failure then is shown as still connecting, and retried sooner.
static bool room_hue_is_patient(RoomHue* instance) {
    return room_hue_ms_since(instance->trying_since_tick) < ROOM_HUE_GRACE_MS;
}

static void room_hue_fail(RoomHue* instance) {
    room_hue_set_link(
        instance, room_hue_is_patient(instance) ? RoomLinkConnecting : RoomLinkOffline);
}

static void room_hue_session(RoomHue* instance) {
    if(!hue_bridge_load(instance->bridge)) {
        room_hue_set_link(instance, RoomLinkUnpaired);
        return;
    }

    if(!room_hue_refresh(instance)) {
        room_hue_fail(instance);
        return;
    }
    room_hue_set_link(instance, RoomLinkOnline);

    bool is_online = true;
    while(is_online && !room_hue_is_stopping()) {
        const bool is_polling = instance->has_stream_failed &&
                                ((int32_t)(instance->stream_retry_tick - furi_get_tick()) > 0);

        // A knob turned fast sends its latest value at most every ROOM_HUE_SEND_MS.
        if(room_hue_has_pending(instance) &&
           (room_hue_ms_since(instance->last_send_tick) >= ROOM_HUE_SEND_MS)) {
            is_online = room_hue_send_pending(instance);
            instance->last_send_tick = furi_get_tick();
        } else if(room_hue_ms_since(instance->last_send_tick) < ROOM_HUE_SETTLE_MS) {
            // The knob may still be turning: keep the stream closed.
            room_hue_wait(ROOM_HUE_STEP_MS);
        } else if(is_polling) {
            if(room_hue_ms_since(instance->last_refresh_tick) > ROOM_HUE_REFRESH_MS) {
                is_online = room_hue_refresh(instance);
            } else {
                room_hue_wait(ROOM_HUE_STEP_MS);
            }
        } else if(room_hue_stream(instance)) {
            instance->has_stream_failed = false;
            // Reopened after a long while: read everything, in case an event was missed.
            if(room_hue_ms_since(instance->last_refresh_tick) > ROOM_HUE_STREAM_MS) {
                is_online = room_hue_refresh(instance);
            }
        } else {
            instance->has_stream_failed = true;
            instance->stream_retry_tick =
                furi_get_tick() + furi_ms_to_ticks(ROOM_HUE_STREAM_RETRY_MS);
            // Tells a broken stream from a bridge that is gone.
            is_online = room_hue_refresh(instance);
        }
    }

    if(!room_hue_is_stopping()) {
        instance->trying_since_tick = furi_get_tick();
        room_hue_fail(instance);
    }
}

static int32_t room_hue_thread(void* context) {
    RoomHue* instance = context;

    instance->http = lan_http_alloc();
    instance->bridge = malloc(sizeof(HueBridge));
    instance->headers = furi_string_alloc();
    instance->body = furi_string_alloc();
    instance->error = furi_string_alloc();
    instance->events = hue_events_alloc(room_hue_event_callback, instance);
    lan_http_set_should_stop_callback(instance->http, room_hue_should_stop_callback, NULL);

    do {
        room_hue_session(instance);
    } while(room_hue_wait(
        room_hue_is_patient(instance) ? ROOM_HUE_GRACE_RETRY_MS : ROOM_HUE_RETRY_MS));

    hue_events_free(instance->events);
    furi_string_free(instance->error);
    furi_string_free(instance->body);
    furi_string_free(instance->headers);
    // The application key is a secret.
    memset(instance->bridge, 0, sizeof(HueBridge));
    free(instance->bridge);
    lan_http_free(instance->http);
    return 0;
}

// Public API

static void room_hue_add(RoomHue* instance, const char* id, size_t target) {
    size_t index = 0;
    while((index < instance->light_count) && (strcmp(instance->lights[index].id, id) != 0)) {
        ++index;
    }

    if(index == instance->light_count) {
        furi_check(instance->light_count < ROOM_HUE_LIGHTS_MAX);
        RoomHueLight* light = &instance->lights[instance->light_count++];
        strlcpy(light->id, id, sizeof(light->id));
        light->pending_level = ROOM_HUE_LEVEL_NONE;
    }

    instance->lights[index].target_mask |= 1UL << target;
}

RoomHue* room_hue_alloc(const RoomConfig* config, RoomHueCallback callback, void* context) {
    furi_check(config);
    furi_check(callback);

    RoomHue* instance = malloc(sizeof(RoomHue));
    memset(instance, 0, sizeof(RoomHue));
    instance->callback = callback;
    instance->context = context;
    instance->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->link = RoomLinkConnecting;
    instance->trying_since_tick = furi_get_tick();

    for(size_t t = 0; t < config->target_count; ++t) {
        for(size_t i = 0; i < config->targets[t].hue_count; ++i) {
            room_hue_add(instance, config->targets[t].hue[i], t);
        }
    }

    if(instance->light_count > 0) {
        instance->thread =
            furi_thread_alloc_ex("RoomHue", ROOM_HUE_STACK_SIZE, room_hue_thread, instance);
        furi_thread_start(instance->thread);
    }

    return instance;
}

void room_hue_free(RoomHue* instance) {
    furi_check(instance);

    if(instance->thread != NULL) {
        furi_thread_flags_set(furi_thread_get_id(instance->thread), ROOM_HUE_FLAG_STOP);
        furi_thread_join(instance->thread);
        furi_thread_free(instance->thread);
    }

    furi_mutex_free(instance->mutex);
    free(instance);
}

bool room_hue_has_lights(const RoomHue* instance) {
    furi_check(instance);
    return instance->light_count > 0;
}

RoomLink room_hue_get_link(RoomHue* instance) {
    furi_check(instance);
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    const RoomLink link = instance->link;
    furi_mutex_release(instance->mutex);
    return link;
}

void room_hue_get_target(RoomHue* instance, size_t target, RoomHueTargetState* out) {
    furi_check(instance);
    furi_check(out);

    memset(out, 0, sizeof(RoomHueTargetState));
    bool has_color = false;
    furi_mutex_acquire(instance->mutex, FuriWaitForever);

    for(size_t i = 0; i < instance->light_count; ++i) {
        const RoomHueLight* light = &instance->lights[i];
        if((light->target_mask & (1UL << target)) == 0) {
            continue;
        }
        out->has_lights = true;
        if(!light->is_known) {
            continue;
        }
        out->is_known = true;
        out->has_kelvin = out->has_kelvin || light->has_kelvin;
        out->has_hue = out->has_hue || light->has_hue;
        out->level = MAX(out->level, room_hue_level(light));
        // The first light with a colour speaks for the target.
        if(!has_color && (light->is_hue || (light->kelvin != 0))) {
            has_color = true;
            out->is_hue = light->is_hue;
            out->hue = light->hue;
            out->kelvin = light->kelvin;
        }
    }

    furi_mutex_release(instance->mutex);
}

void room_hue_set_level(RoomHue* instance, size_t target, uint8_t level) {
    furi_check(instance);
    furi_check(level <= ROOM_HUE_LEVEL_FULL);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    for(size_t i = 0; i < instance->light_count; ++i) {
        RoomHueLight* light = &instance->lights[i];
        if(light->target_mask & (1UL << target)) {
            light->pending_level = level;
            light->is_on = (level > 0);
            light->brightness = (level > 0) ? level : light->brightness;
        }
    }
    furi_mutex_release(instance->mutex);
}

void room_hue_set_color(RoomHue* instance, size_t target, const RoomColor* color) {
    furi_check(instance);
    furi_check(color);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    for(size_t i = 0; i < instance->light_count; ++i) {
        RoomHueLight* light = &instance->lights[i];
        const bool takes = color->is_hue ? light->has_hue : light->has_kelvin;
        if(((light->target_mask & (1UL << target)) == 0) || !takes) {
            continue;
        }
        light->pending_color = *color;
        light->has_pending_color = true;
        light->is_hue = color->is_hue;
        if(color->is_hue) {
            light->hue = color->hue;
        } else {
            light->kelvin = color->kelvin;
        }
        // A colour change on a light that is off would not show.
        if(!light->is_on && (light->pending_level == ROOM_HUE_LEVEL_NONE)) {
            light->pending_level = ROOM_HUE_LEVEL_FULL;
            light->is_on = true;
            light->brightness = ROOM_HUE_LEVEL_FULL;
        }
    }
    furi_mutex_release(instance->mutex);
}
