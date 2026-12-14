#include "room_worker.h"
#include "room_hue.h"

#include <lutron/lutron_leap.h>
#include <lutron/lutron_pairing.h>
#include <lutron/lutron_zone.h>

#define TAG "RoomWorker"

#define ROOM_WORKER_STACK_SIZE         (16U * 1024U)
#define ROOM_WORKER_ZONES_MAX          (64U)
#define ROOM_WORKER_POLL_MS            (40U)
#define ROOM_WORKER_RETRY_MS           (5000U)
#define ROOM_WORKER_GRACE_MS           (30000U) // failures this soon still show "connecting"
#define ROOM_WORKER_GRACE_RETRY_MS     (2000U)
#define ROOM_WORKER_CONNECT_TIMEOUT_MS (20000U)
#define ROOM_WORKER_READ_TIMEOUT_MS    (8000U)
#define ROOM_WORKER_REFRESH_MS         (5000U)
#define ROOM_WORKER_SHADE_RESET_MS     (90000U)
#define ROOM_WORKER_GOAL_MS            (120000U) // a shade's goal is dropped after this long
#define ROOM_WORKER_GOAL_SLACK         (2U) // a shade this close to its goal has reached it
#define ROOM_WORKER_SEND_MS            (300U) // at most one level, one colour per target this often
#define ROOM_WORKER_URL_SIZE           (48)
#define ROOM_WORKER_FLAG_STOP          (1U << 0)
#define ROOM_WORKER_LEVEL_NONE         (-1)
#define ROOM_WORKER_LEVEL_FULL         (100U)
#define ROOM_WORKER_DECIMAL_BASE       (10)

typedef struct {
    uint32_t id;
    LutronZoneKind kind;
    bool is_shade;
    bool is_defined;
    bool is_known;
    uint8_t level;
    uint16_t kelvin;
    bool is_hue; // showing a hue from the spectrum, not a white
    uint16_t hue;
} RoomZone;

// The big button's cycle on a shade target.
typedef enum {
    RoomShadeStepDown,
    RoomShadeStepStopAfterDown,
    RoomShadeStepUp,
    RoomShadeStepStopAfterUp,
    RoomShadeStepCount,
} RoomShadeStep;

typedef struct {
    size_t zones[ROOM_CONFIG_ZONES_MAX]; // indices into RoomWorker.zones
    size_t zone_count;

    int16_t pending_level;
    uint8_t pending_presses;

    bool has_pending_color;
    RoomColor pending_color;

    // When a level or colour was last sent: turning the knob fast sends the
    // first value at once, then the latest one at most every ROOM_WORKER_SEND_MS.
    uint32_t level_sent_tick;
    uint32_t color_sent_tick;
    bool has_sent_level;
    bool has_sent_color;

    // A shade's level sent but not yet reported reached.
    bool has_goal;
    uint8_t goal_level;
    uint32_t goal_tick;

    RoomShadeStep shade_step;
    uint32_t last_press_tick;
    RoomMotion motion;
} RoomWorkerTarget;

struct RoomWorker {
    const RoomConfig* config;
    FuriThread* thread;
    FuriMutex* mutex;
    RoomWorkerCallback callback;
    void* context;

    // Guarded by the mutex
    RoomLink link;
    RoomZone zones[ROOM_WORKER_ZONES_MAX];
    size_t zone_count;
    RoomWorkerTarget targets[ROOM_CONFIG_TARGETS_MAX];

    // Has its own lock, taken while holding ours; it never takes ours.
    RoomHue* hue;

    // Worker thread only
    LutronLeap* leap;
    LutronPairing* pairing;
    LutronLeapTls tls;
    FuriString* error;
    bool is_subscribed;
    uint32_t last_refresh_tick;
    uint32_t trying_since_tick; // start, or when the link was last lost
};

static void room_worker_notify(RoomWorker* instance) {
    instance->callback(instance->context);
}

static void room_worker_set_link(RoomWorker* instance, RoomLink link) {
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    const bool is_changed = (instance->link != link);
    instance->link = link;
    furi_mutex_release(instance->mutex);

    if(is_changed) {
        room_worker_notify(instance);
    }
}

static bool room_worker_is_stopping(void) {
    return (furi_thread_flags_get() & ROOM_WORKER_FLAG_STOP) != 0;
}

static bool room_worker_should_stop_callback(void* context) {
    UNUSED(context);
    return room_worker_is_stopping();
}

static uint32_t room_worker_ms_since(uint32_t tick) {
    return (furi_get_tick() - tick) * 1000U / furi_kernel_get_tick_frequency();
}

static RoomZone* room_worker_find_zone(RoomWorker* instance, uint32_t id) {
    RoomZone* zone = NULL;
    for(size_t i = 0; (i < instance->zone_count) && (zone == NULL); ++i) {
        if(instance->zones[i].id == id) {
            zone = &instance->zones[i];
        }
    }
    return zone;
}

// Zone status

// "/zone/2131/status" -> 2131
static uint32_t room_worker_zone_id_of_status(const cJSON* status) {
    const cJSON* zone = cJSON_GetObjectItemCaseSensitive(status, "Zone");
    uint32_t id = lutron_leap_get_href_id(zone);

    const cJSON* href = cJSON_GetObjectItemCaseSensitive(status, "href");
    const char* prefix = "/zone/";
    if((id == 0) && cJSON_IsString(href) &&
       (strncmp(href->valuestring, prefix, strlen(prefix)) == 0)) {
        id = (uint32_t)strtoul(href->valuestring + strlen(prefix), NULL, ROOM_WORKER_DECIMAL_BASE);
    }

    return id;
}

// Returns true if the zone changed. Takes the mutex.
static bool room_worker_apply_status(RoomWorker* instance, const cJSON* status) {
    const cJSON* level = cJSON_GetObjectItemCaseSensitive(status, "Level");
    const cJSON* switched = cJSON_GetObjectItemCaseSensitive(status, "SwitchedLevel");
    const cJSON* color = cJSON_GetObjectItemCaseSensitive(status, "ColorTuningStatus");
    const cJSON* white = cJSON_GetObjectItemCaseSensitive(color, "WhiteTuningLevel");
    const cJSON* kelvin = cJSON_GetObjectItemCaseSensitive(white, "Kelvin");
    const cJSON* hsv = cJSON_GetObjectItemCaseSensitive(color, "HSVTuningLevel");
    const cJSON* hue = cJSON_GetObjectItemCaseSensitive(hsv, "Hue");
    const uint32_t id = room_worker_zone_id_of_status(status);
    bool is_changed = false;

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    RoomZone* zone = room_worker_find_zone(instance, id);

    if(zone != NULL) {
        const RoomZone before = *zone;

        if(cJSON_IsNumber(level)) {
            zone->level = (uint8_t)CLAMP(level->valueint, (int)ROOM_WORKER_LEVEL_FULL, 0);
            zone->is_known = true;
        } else if(cJSON_IsString(switched)) {
            zone->level = (strcmp(switched->valuestring, "On") == 0) ? ROOM_WORKER_LEVEL_FULL : 0;
            zone->is_known = true;
        }
        if(cJSON_IsNumber(kelvin)) {
            zone->kelvin = (uint16_t)kelvin->valueint;
            zone->is_hue = false;
        } else if(cJSON_IsNumber(hue)) {
            zone->hue = (uint16_t)((uint32_t)MAX(hue->valueint, 0) % ROOM_HUE_COUNT);
            zone->is_hue = true;
        }

        is_changed = (memcmp(&before, zone, sizeof(RoomZone)) != 0);
    }

    furi_mutex_release(instance->mutex);
    return is_changed;
}

// Subscribed status arrives as one zone or as a list.
static void room_worker_event_callback(const cJSON* message, void* context) {
    RoomWorker* instance = context;
    bool is_changed = false;

    const cJSON* status = lutron_leap_get_body_item(message, "ZoneStatus");
    if(status != NULL) {
        is_changed = room_worker_apply_status(instance, status);
    }

    const cJSON* statuses = lutron_leap_get_body_item(message, "ZoneStatuses");
    cJSON_ArrayForEach(status, statuses) {
        is_changed = room_worker_apply_status(instance, status) || is_changed;
    }

    if(is_changed) {
        room_worker_notify(instance);
    }
}

// Session

static bool room_worker_read_status(RoomWorker* instance, uint32_t id) {
    char url[ROOM_WORKER_URL_SIZE];
    snprintf(url, sizeof(url), "/zone/%lu/status", id);

    cJSON* response =
        lutron_leap_request(instance->leap, "ReadRequest", url, NULL, ROOM_WORKER_READ_TIMEOUT_MS);
    const bool is_read = (lutron_leap_get_status(response) == LUTRON_LEAP_STATUS_OK);
    if(is_read) {
        room_worker_apply_status(instance, lutron_leap_get_body_item(response, "ZoneStatus"));
    }

    cJSON_Delete(response);
    return is_read;
}

// A zone that cannot be read is skipped; only a broken session is a failure.
static bool room_worker_read_statuses(RoomWorker* instance) {
    for(size_t i = 0; (i < instance->zone_count) && lutron_leap_is_connected(instance->leap);
        ++i) {
        if(instance->zones[i].is_defined) {
            room_worker_read_status(instance, instance->zones[i].id);
        }
    }
    instance->last_refresh_tick = furi_get_tick();
    return lutron_leap_is_connected(instance->leap);
}

// Reads what each zone is once per session, then every zone's status.
static bool room_worker_read_zones(RoomWorker* instance) {
    for(size_t i = 0; (i < instance->zone_count) && lutron_leap_is_connected(instance->leap);
        ++i) {
        RoomZone* zone = &instance->zones[i];
        LutronZoneKind kind = LutronZoneKindLevel;
        bool is_shade = false;

        if(zone->is_defined) {
            continue;
        }
        if(lutron_zone_read_kind(
               instance->leap, zone->id, &kind, &is_shade, NULL, instance->error)) {
            furi_mutex_acquire(instance->mutex, FuriWaitForever);
            zone->kind = kind;
            zone->is_shade = is_shade;
            zone->is_defined = true;
            furi_mutex_release(instance->mutex);
        } else {
            FURI_LOG_W(TAG, "%s", furi_string_get_cstr(instance->error));
        }
    }

    return room_worker_read_statuses(instance);
}

static void room_worker_subscribe(RoomWorker* instance) {
    cJSON* response = lutron_leap_request(
        instance->leap, "SubscribeRequest", "/zone/status", NULL, ROOM_WORKER_READ_TIMEOUT_MS);
    const int status = lutron_leap_get_status(response);

    instance->is_subscribed = (status == LUTRON_LEAP_STATUS_OK) ||
                              (status == LUTRON_LEAP_STATUS_CREATED);
    if(instance->is_subscribed) {
        room_worker_event_callback(response, instance);
    } else {
        FURI_LOG_W(TAG, "No zone status subscription (status %d); polling instead", status);
    }

    cJSON_Delete(response);
}

// Commands

static void room_worker_post_level(RoomWorker* instance, size_t target_index, uint8_t level) {
    RoomWorkerTarget* target = &instance->targets[target_index];

    bool is_shade = false;
    for(size_t i = 0; i < target->zone_count; ++i) {
        RoomZone* zone = &instance->zones[target->zones[i]];
        lutron_zone_post(instance->leap, zone->id, lutron_zone_make_level_body(zone->kind, level));

        // A light is where it was sent at once; a shade takes a while, and
        // its level stays what the processor reports, with the goal beside it.
        furi_mutex_acquire(instance->mutex, FuriWaitForever);
        is_shade = is_shade || zone->is_shade;
        if(!zone->is_shade) {
            zone->level = level;
        }
        furi_mutex_release(instance->mutex);
    }

    room_hue_set_level(instance->hue, target_index, level);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    target->shade_step = RoomShadeStepDown;
    target->motion = RoomMotionStill;
    target->has_goal = is_shade;
    target->goal_level = level;
    target->goal_tick = furi_get_tick();
    furi_mutex_release(instance->mutex);
}

static uint32_t room_worker_target_level(RoomWorker* instance, const RoomWorkerTarget* target) {
    RoomHueTargetState hue;
    room_hue_get_target(instance->hue, (size_t)(target - instance->targets), &hue);

    uint32_t sum = 0;
    uint32_t max = 0;
    bool is_shade = false;

    for(size_t i = 0; i < target->zone_count; ++i) {
        const RoomZone* zone = &instance->zones[target->zones[i]];
        sum += zone->level;
        max = MAX(max, (uint32_t)zone->level);
        is_shade = is_shade || zone->is_shade;
    }

    return is_shade ? (sum / MAX(target->zone_count, 1U)) : MAX(max, (uint32_t)hue.level);
}

static void room_worker_press_shade(RoomWorker* instance, RoomWorkerTarget* target) {
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    if(room_worker_ms_since(target->last_press_tick) > ROOM_WORKER_SHADE_RESET_MS) {
        target->shade_step = RoomShadeStepDown;
    }
    if((target->shade_step == RoomShadeStepDown) &&
       (room_worker_target_level(instance, target) == 0)) {
        target->shade_step = RoomShadeStepUp;
    }

    const RoomShadeStep step = target->shade_step;
    const LutronZoneMove move = (step == RoomShadeStepDown) ? LutronZoneMoveLower :
                                (step == RoomShadeStepUp)   ? LutronZoneMoveRaise :
                                                              LutronZoneMoveStop;
    target->motion = (step == RoomShadeStepDown) ? RoomMotionDown :
                     (step == RoomShadeStepUp)   ? RoomMotionUp :
                                                   RoomMotionStill;
    target->shade_step = (RoomShadeStep)((step + 1) % RoomShadeStepCount);
    target->last_press_tick = furi_get_tick();
    target->has_goal = false; // moving or stopped by hand: no level to reach
    furi_mutex_release(instance->mutex);

    for(size_t i = 0; i < target->zone_count; ++i) {
        lutron_zone_post(
            instance->leap,
            instance->zones[target->zones[i]].id,
            lutron_zone_make_move_body(move));
    }
}

static bool room_worker_zone_takes(const RoomZone* zone, const RoomColor* color) {
    return color->is_hue ? lutron_zone_kind_has_hue(zone->kind) :
                           lutron_zone_kind_has_kelvin(zone->kind);
}

static void room_worker_post_color(RoomWorker* instance, size_t target_index, RoomColor color) {
    RoomWorkerTarget* target = &instance->targets[target_index];
    color.kelvin =
        (uint16_t)CLAMP((uint32_t)color.kelvin, LUTRON_ZONE_KELVIN_MAX, LUTRON_ZONE_KELVIN_MIN);
    color.hue = (uint16_t)(color.hue % ROOM_HUE_COUNT);

    room_hue_set_color(instance->hue, target_index, &color);

    for(size_t i = 0; i < target->zone_count; ++i) {
        RoomZone* zone = &instance->zones[target->zones[i]];
        if(!room_worker_zone_takes(zone, &color)) {
            continue;
        }
        // A colour change on a light that is off would not show.
        if(zone->level == 0) {
            lutron_zone_post(
                instance->leap,
                zone->id,
                lutron_zone_make_level_body(zone->kind, ROOM_WORKER_LEVEL_FULL));
        }
        lutron_zone_post(
            instance->leap,
            zone->id,
            color.is_hue ?
                lutron_zone_make_hue_body(zone->kind, color.hue, LUTRON_ZONE_SATURATION_MAX) :
                lutron_zone_make_kelvin_body(zone->kind, color.kelvin));

        furi_mutex_acquire(instance->mutex, FuriWaitForever);
        zone->is_hue = color.is_hue;
        if(color.is_hue) {
            zone->hue = color.hue;
        } else {
            zone->kelvin = color.kelvin;
        }
        zone->level = (zone->level == 0) ? ROOM_WORKER_LEVEL_FULL : zone->level;
        furi_mutex_release(instance->mutex);
    }
}

static bool room_worker_target_has_kelvin(RoomWorker* instance, const RoomWorkerTarget* target) {
    RoomHueTargetState hue;
    room_hue_get_target(instance->hue, (size_t)(target - instance->targets), &hue);

    bool has_kelvin = hue.has_kelvin;
    for(size_t i = 0; i < target->zone_count; ++i) {
        has_kelvin = has_kelvin ||
                     lutron_zone_kind_has_kelvin(instance->zones[target->zones[i]].kind);
    }
    return has_kelvin;
}

static bool room_worker_target_has_hue(RoomWorker* instance, const RoomWorkerTarget* target) {
    RoomHueTargetState hue;
    room_hue_get_target(instance->hue, (size_t)(target - instance->targets), &hue);

    bool has_hue = hue.has_hue;
    for(size_t i = 0; i < target->zone_count; ++i) {
        has_hue = has_hue || lutron_zone_kind_has_hue(instance->zones[target->zones[i]].kind);
    }
    return has_hue;
}

static bool
    room_worker_target_is_shade(const RoomWorker* instance, const RoomWorkerTarget* target) {
    bool is_shade = false;
    for(size_t i = 0; i < target->zone_count; ++i) {
        is_shade = is_shade || instance->zones[target->zones[i]].is_shade;
    }
    return is_shade;
}

static void room_worker_press_target(RoomWorker* instance, size_t target_index) {
    RoomWorkerTarget* target = &instance->targets[target_index];

    if(room_worker_target_is_shade(instance, target)) {
        room_worker_press_shade(instance, target);
    } else {
        furi_mutex_acquire(instance->mutex, FuriWaitForever);
        const bool is_on = room_worker_target_level(instance, target) > 0;
        furi_mutex_release(instance->mutex);
        room_worker_post_level(instance, target_index, is_on ? 0 : ROOM_WORKER_LEVEL_FULL);
    }
}

// Whether a level or colour may be sent now, given when the last one was.
static bool room_worker_may_send(bool has_sent, uint32_t sent_tick) {
    return !has_sent || (room_worker_ms_since(sent_tick) >= ROOM_WORKER_SEND_MS);
}

// Sends what the screen asked for since the last round. A level or colour
// sent too recently stays pending, replaced by any newer one, until its turn.
static bool room_worker_send_pending(RoomWorker* instance) {
    int16_t levels[ROOM_CONFIG_TARGETS_MAX];
    uint8_t presses[ROOM_CONFIG_TARGETS_MAX];
    bool has_colors[ROOM_CONFIG_TARGETS_MAX];
    RoomColor colors[ROOM_CONFIG_TARGETS_MAX];
    const size_t target_count = instance->config->target_count;
    bool has_work = false;

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    for(size_t i = 0; i < target_count; ++i) {
        RoomWorkerTarget* target = &instance->targets[i];
        levels[i] = ROOM_WORKER_LEVEL_NONE;
        has_colors[i] = false;

        if((target->pending_level != ROOM_WORKER_LEVEL_NONE) &&
           room_worker_may_send(target->has_sent_level, target->level_sent_tick)) {
            levels[i] = target->pending_level;
            target->pending_level = ROOM_WORKER_LEVEL_NONE;
            target->level_sent_tick = furi_get_tick();
            target->has_sent_level = true;
        }
        if(target->has_pending_color &&
           room_worker_may_send(target->has_sent_color, target->color_sent_tick)) {
            has_colors[i] = true;
            colors[i] = target->pending_color;
            target->has_pending_color = false;
            target->color_sent_tick = furi_get_tick();
            target->has_sent_color = true;
        }
        presses[i] = target->pending_presses;
        target->pending_presses = 0;

        has_work = has_work || (levels[i] != ROOM_WORKER_LEVEL_NONE) || (presses[i] > 0) ||
                   has_colors[i];
    }
    furi_mutex_release(instance->mutex);

    for(size_t i = 0; i < target_count; ++i) {
        if(levels[i] != ROOM_WORKER_LEVEL_NONE) {
            room_worker_post_level(instance, i, (uint8_t)levels[i]);
        }
        if(has_colors[i]) {
            room_worker_post_color(instance, i, colors[i]);
        }
        for(uint8_t press = 0; press < presses[i]; ++press) {
            room_worker_press_target(instance, i);
        }
    }

    if(has_work) {
        room_worker_notify(instance);
    }
    return has_work;
}

// Keeps sending the screen's requests (to the Hue lights) while Lutron is away.
static void room_worker_wait(RoomWorker* instance, uint32_t duration_ms) {
    const uint32_t started_tick = furi_get_tick();
    while(!room_worker_is_stopping() && (room_worker_ms_since(started_tick) < duration_ms)) {
        room_worker_send_pending(instance);
        furi_thread_flags_wait(
            ROOM_WORKER_FLAG_STOP, FuriFlagWaitAny | FuriFlagNoClear, ROOM_WORKER_POLL_MS);
    }
}

// Soon after starting, or after losing the link, Wi-Fi may still be coming up:
// a failure then is shown as still connecting, and retried sooner.
static bool room_worker_is_patient(RoomWorker* instance) {
    return room_worker_ms_since(instance->trying_since_tick) < ROOM_WORKER_GRACE_MS;
}

static void room_worker_fail(RoomWorker* instance) {
    room_worker_set_link(
        instance, room_worker_is_patient(instance) ? RoomLinkConnecting : RoomLinkOffline);
}

static void room_worker_session(RoomWorker* instance) {
    if(instance->zone_count == 0) {
        // Hue only: its own thread keeps the link.
        room_worker_wait(instance, ROOM_WORKER_RETRY_MS);
        return;
    }

    if(room_worker_is_patient(instance)) {
        room_worker_set_link(instance, RoomLinkConnecting);
    }

    if(!lutron_pairing_load(instance->pairing)) {
        room_worker_set_link(instance, RoomLinkUnpaired);
        return;
    }

    lutron_pairing_get_tls(instance->pairing, &instance->tls);
    if(!lutron_leap_open(
           instance->leap,
           instance->pairing->host,
           LUTRON_LEAP_PORT,
           &instance->tls,
           ROOM_WORKER_CONNECT_TIMEOUT_MS)) {
        FURI_LOG_W(TAG, "Connecting failed: %s", lutron_leap_get_error(instance->leap));
        room_worker_fail(instance);
        return;
    }

    if(!room_worker_read_zones(instance)) {
        room_worker_fail(instance);
        return;
    }
    room_worker_subscribe(instance);
    room_worker_set_link(instance, RoomLinkOnline);
    room_worker_notify(instance);

    while(!room_worker_is_stopping() && lutron_leap_is_connected(instance->leap)) {
        const bool has_sent = room_worker_send_pending(instance);
        const bool is_refresh_due =
            !instance->is_subscribed && !has_sent &&
            (room_worker_ms_since(instance->last_refresh_tick) > ROOM_WORKER_REFRESH_MS);
        if(is_refresh_due) {
            room_worker_read_statuses(instance);
            room_worker_notify(instance);
        }
        if(!lutron_leap_poll(instance->leap, ROOM_WORKER_POLL_MS)) {
            break;
        }
    }

    if(!room_worker_is_stopping()) {
        FURI_LOG_W(TAG, "Session ended: %s", lutron_leap_get_error(instance->leap));
        instance->trying_since_tick = furi_get_tick();
        room_worker_fail(instance);
    }
}

static int32_t room_worker_thread(void* context) {
    RoomWorker* instance = context;

    instance->leap = lutron_leap_alloc();
    instance->pairing = lutron_pairing_alloc();
    instance->error = furi_string_alloc();
    lutron_leap_set_should_stop_callback(instance->leap, room_worker_should_stop_callback, NULL);
    lutron_leap_set_event_callback(instance->leap, room_worker_event_callback, instance);

    while(!room_worker_is_stopping()) {
        room_worker_session(instance);
        lutron_leap_close(instance->leap);

        if(!room_worker_is_stopping() && (instance->zone_count > 0)) {
            room_worker_wait(
                instance,
                room_worker_is_patient(instance) ? ROOM_WORKER_GRACE_RETRY_MS :
                                                   ROOM_WORKER_RETRY_MS);
        }
    }

    furi_string_free(instance->error);
    lutron_pairing_free(instance->pairing);
    lutron_leap_free(instance->leap);
    return 0;
}

// Public API

static size_t room_worker_add_zone(RoomWorker* instance, uint32_t id) {
    size_t index = 0;
    while((index < instance->zone_count) && (instance->zones[index].id != id)) {
        ++index;
    }

    if(index == instance->zone_count) {
        furi_check(instance->zone_count < ROOM_WORKER_ZONES_MAX);
        instance->zones[instance->zone_count++] = (RoomZone){.id = id};
    }

    return index;
}

static void room_worker_hue_callback(void* context) {
    room_worker_notify(context);
}

RoomWorker*
    room_worker_alloc(const RoomConfig* config, RoomWorkerCallback callback, void* context) {
    furi_check(config);
    furi_check(callback);

    RoomWorker* instance = malloc(sizeof(RoomWorker));
    memset(instance, 0, sizeof(RoomWorker));
    instance->config = config;
    instance->callback = callback;
    instance->context = context;
    instance->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->link = RoomLinkConnecting;
    instance->trying_since_tick = furi_get_tick();

    for(size_t t = 0; t < config->target_count; ++t) {
        RoomWorkerTarget* target = &instance->targets[t];
        const size_t zone_count = config->targets[t].zone_count;
        const size_t room_left = ROOM_WORKER_ZONES_MAX - instance->zone_count;
        target->zone_count = MIN(zone_count, room_left);
        for(size_t z = 0; z < target->zone_count; ++z) {
            target->zones[z] = room_worker_add_zone(instance, config->targets[t].zones[z]);
        }
        target->pending_level = ROOM_WORKER_LEVEL_NONE;
    }

    instance->hue = room_hue_alloc(config, room_worker_hue_callback, instance);

    instance->thread =
        furi_thread_alloc_ex("RoomWorker", ROOM_WORKER_STACK_SIZE, room_worker_thread, instance);
    furi_thread_start(instance->thread);

    return instance;
}

void room_worker_free(RoomWorker* instance) {
    furi_check(instance);

    furi_thread_flags_set(furi_thread_get_id(instance->thread), ROOM_WORKER_FLAG_STOP);
    furi_thread_join(instance->thread);
    furi_thread_free(instance->thread);
    room_hue_free(instance->hue);

    furi_mutex_free(instance->mutex);
    free(instance);
}

void room_worker_get_state(RoomWorker* instance, RoomState* out) {
    furi_check(instance);
    furi_check(out);

    memset(out, 0, sizeof(RoomState));
    furi_mutex_acquire(instance->mutex, FuriWaitForever);

    // A room of Hue lights alone shows the bridge's link.
    out->link = ((instance->zone_count == 0) && room_hue_has_lights(instance->hue)) ?
                    room_hue_get_link(instance->hue) :
                    instance->link;
    for(size_t t = 0; t < instance->config->target_count; ++t) {
        const RoomWorkerTarget* target = &instance->targets[t];
        RoomTargetState* state = &out->targets[t];
        RoomHueTargetState hue;
        room_hue_get_target(instance->hue, t, &hue);
        bool is_known = hue.is_known;
        bool has_color = false;

        // The first light with a colour speaks for the target.
        for(size_t i = 0; i < target->zone_count; ++i) {
            const RoomZone* zone = &instance->zones[target->zones[i]];
            is_known = is_known || (zone->is_known && zone->is_defined);
            if(lutron_zone_kind_has_kelvin(zone->kind) && !has_color) {
                has_color = zone->is_hue || (zone->kelvin != 0);
                state->is_hue = zone->is_hue;
                state->hue = zone->hue;
                state->kelvin = zone->kelvin;
            }
        }

        if(!has_color) {
            state->is_hue = hue.is_hue;
            state->hue = hue.hue;
            state->kelvin = hue.kelvin;
        }
        state->is_known = is_known;
        state->is_shade = room_worker_target_is_shade(instance, target);
        state->has_kelvin = room_worker_target_has_kelvin(instance, target);
        state->has_hue = room_worker_target_has_hue(instance, target);
        state->level = (uint8_t)room_worker_target_level(instance, target);
        state->motion = target->motion;

        // A shade's goal lasts until it is reported reached, or for a while.
        RoomWorkerTarget* goal = &instance->targets[t];
        const uint32_t distance = (uint32_t)abs((int)state->level - (int)goal->goal_level);
        if(goal->has_goal && ((distance <= ROOM_WORKER_GOAL_SLACK) ||
                              (room_worker_ms_since(goal->goal_tick) > ROOM_WORKER_GOAL_MS))) {
            goal->has_goal = false;
        }
        state->has_goal = goal->has_goal;
        state->goal_level = goal->goal_level;
    }

    furi_mutex_release(instance->mutex);
}

void room_worker_set_level(RoomWorker* instance, size_t target, uint8_t level) {
    furi_check(instance);
    furi_check(target < instance->config->target_count);
    furi_check(level <= ROOM_WORKER_LEVEL_FULL);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->targets[target].pending_level = level;
    furi_mutex_release(instance->mutex);
}

void room_worker_set_color(RoomWorker* instance, size_t target, const RoomColor* color) {
    furi_check(instance);
    furi_check(target < instance->config->target_count);
    furi_check(color);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->targets[target].pending_color = *color;
    instance->targets[target].has_pending_color = true;
    furi_mutex_release(instance->mutex);
}

void room_worker_press(RoomWorker* instance, size_t target) {
    furi_check(instance);
    furi_check(target < instance->config->target_count);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    if(instance->targets[target].pending_presses < UINT8_MAX) {
        ++instance->targets[target].pending_presses;
    }
    furi_mutex_release(instance->mutex);
}
