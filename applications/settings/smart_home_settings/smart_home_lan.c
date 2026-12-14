#include "smart_home_lan.h"

#include <wiim/wiim_client.h>
#include <wiim/wiim_config.h>
#include <wiim/wiim_scan.h>
#include <lutron/lutron_leap.h>
#include <lutron/lutron_pairing.h>
#include <hue/hue_pairing.h>

#define TAG "SmartHomeLan"

// RSA key generation and TLS handshakes.
#define SMART_HOME_LAN_STACK_SIZE (16 * 1024)

struct SmartHomeLan {
    SmartHomeLanCallback callback;
    void* context;

    SmartHomeLanKind kind;
    SmartHomeLanJob job;
    FuriThread* thread;
    volatile bool should_stop;

    WiimDiscovery found;
    WiimDiscoveryPlayer chosen;

    FuriMutex* mutex;
    SmartHomeLanStep step;
    FuriString* message;
    bool is_ok;
};

static const SmartHomeLanKindInfo smart_home_lan_kinds[SmartHomeLanKindCount] = {
    [SmartHomeLanKindWiim] =
        {
            .menu_text = "WiiM",
            .location = "WIIM",
            .device_text = "player",
            .find_text = "Find a player",
            .service = WIIM_DISCOVERY_SERVICE,
        },
    [SmartHomeLanKindLutron] =
        {
            .menu_text = "Lutron",
            .location = "LUTRON",
            .device_text = "processor",
            .find_text = "Find a processor",
            .service = "_lutron",
            .button_text = "Press the processor's pairing button",
            .button_time_text = "Within 3 minutes",
            // Processors advertise a name that means nothing to people.
            .found_name = "Lutron processor",
        },
    [SmartHomeLanKindHue] =
        {
            .menu_text = "Philips Hue",
            .location = "HUE",
            .device_text = "bridge",
            .find_text = "Find a bridge",
            .service = "_hue",
            .button_text = "Press the bridge's link button",
            .button_time_text = "Within 30 seconds",
        },
};

static void smart_home_lan_report(
    SmartHomeLan* instance,
    SmartHomeLanStep step,
    const char* message,
    bool is_ok) {
    furi_check(furi_mutex_acquire(instance->mutex, FuriWaitForever) == FuriStatusOk);
    instance->step = step;
    furi_string_set_str(instance->message, message);
    instance->is_ok = is_ok;
    furi_check(furi_mutex_release(instance->mutex) == FuriStatusOk);

    instance->callback(step == SmartHomeLanStepDone, instance->context);
}

static bool smart_home_lan_should_stop_callback(void* context) {
    SmartHomeLan* instance = context;
    return instance->should_stop;
}

static void smart_home_lan_run_scan(SmartHomeLan* instance) {
    wiim_discovery_reset_for_service(
        &instance->found, smart_home_lan_kinds[instance->kind].service);

    const WiimScanStatus status =
        wiim_scan(&instance->found, smart_home_lan_should_stop_callback, instance);

    const char* found_name = smart_home_lan_kinds[instance->kind].found_name;
    for(size_t i = 0; (found_name != NULL) && (i < instance->found.count); ++i) {
        strlcpy(
            instance->found.players[i].name, found_name, sizeof(instance->found.players[i].name));
    }

    static const char* const texts[] = {
        [WiimScanStatusOk] = "",
        [WiimScanStatusNoWifi] = "Wi-Fi is not connected",
        [WiimScanStatusFailed] = "Search failed",
        [WiimScanStatusCancelled] = "Cancelled",
    };
    smart_home_lan_report(
        instance, SmartHomeLanStepDone, texts[status], status == WiimScanStatusOk);
}

static void smart_home_lan_wiim_progress_callback(const char* message, void* context) {
    smart_home_lan_report(context, SmartHomeLanStepWorking, message, false);
}

static void smart_home_lan_connect_wiim(SmartHomeLan* instance) {
    LanHttp* http = lan_http_alloc();
    lan_http_set_should_stop_callback(http, smart_home_lan_should_stop_callback, instance);
    WiimClient* client = wiim_client_alloc(http, 0);
    wiim_client_set_progress_callback(client, smart_home_lan_wiim_progress_callback, instance);

    WiimConfig* config = malloc(sizeof(WiimConfig));
    const char* error = NULL;

    if(!wiim_client_probe(client, instance->chosen.host, config)) {
        error = wiim_client_get_error(client);
    } else if(!wiim_config_save(config)) {
        error = "Storing on the SD card failed";
    }

    smart_home_lan_report(instance, SmartHomeLanStepDone, error ? error : "", error == NULL);

    free(config);
    wiim_client_free(client);
    lan_http_free(http);
}

static void smart_home_lan_lutron_progress_callback(
    LutronPairingStep step,
    const char* message,
    void* context) {
    SmartHomeLanStep lan_step = SmartHomeLanStepWorking;
    if(step == LutronPairingStepPressButton) {
        lan_step = SmartHomeLanStepPressButton;
    } else if(step == LutronPairingStepMakingKey) {
        lan_step = SmartHomeLanStepSlow;
    }

    smart_home_lan_report(context, lan_step, message, false);
}

static void smart_home_lan_connect_lutron(SmartHomeLan* instance) {
    if(!lutron_pairing_is_supported()) {
        smart_home_lan_report(
            instance,
            SmartHomeLanStepDone,
            "This firmware was built without Lutron's pairing certificate",
            false);
        return;
    }

    LutronPairing* pairing = lutron_pairing_alloc();
    LutronLeap* leap = lutron_leap_alloc();
    lutron_leap_set_should_stop_callback(leap, smart_home_lan_should_stop_callback, instance);
    FuriString* error = furi_string_alloc();

    bool is_ok = lutron_pairing_pair(
        pairing,
        leap,
        instance->chosen.host,
        smart_home_lan_lutron_progress_callback,
        instance,
        error);
    if(is_ok && !lutron_pairing_save(pairing)) {
        furi_string_set_str(error, "Storing on the SD card failed");
        is_ok = false;
    }

    smart_home_lan_report(
        instance, SmartHomeLanStepDone, is_ok ? "" : furi_string_get_cstr(error), is_ok);

    furi_string_free(error);
    lutron_leap_free(leap);
    lutron_pairing_free(pairing);
}

static void
    smart_home_lan_hue_progress_callback(HuePairingStep step, const char* message, void* context) {
    smart_home_lan_report(
        context,
        (step == HuePairingStepPressButton) ? SmartHomeLanStepPressButton :
                                              SmartHomeLanStepWorking,
        message,
        false);
}

static void smart_home_lan_connect_hue(SmartHomeLan* instance) {
    LanHttp* http = lan_http_alloc();
    lan_http_set_should_stop_callback(http, smart_home_lan_should_stop_callback, instance);
    HueBridge* bridge = malloc(sizeof(HueBridge));
    FuriString* error = furi_string_alloc();

    const HuePairingCallbacks callbacks = {
        .progress = smart_home_lan_hue_progress_callback,
        .should_stop = smart_home_lan_should_stop_callback,
        .context = instance,
    };
    bool is_ok = hue_pairing_pair(http, instance->chosen.host, &callbacks, bridge, error);
    if(is_ok && !hue_bridge_save(bridge)) {
        furi_string_set_str(error, "Storing on the SD card failed");
        is_ok = false;
    }

    smart_home_lan_report(
        instance, SmartHomeLanStepDone, is_ok ? "" : furi_string_get_cstr(error), is_ok);

    furi_string_free(error);
    // The application key is a secret.
    memset(bridge, 0, sizeof(HueBridge));
    free(bridge);
    lan_http_free(http);
}

static int32_t smart_home_lan_thread(void* context) {
    SmartHomeLan* instance = context;

    if(instance->job == SmartHomeLanJobScan) {
        smart_home_lan_run_scan(instance);
    } else if(instance->kind == SmartHomeLanKindWiim) {
        smart_home_lan_connect_wiim(instance);
    } else if(instance->kind == SmartHomeLanKindLutron) {
        smart_home_lan_connect_lutron(instance);
    } else {
        smart_home_lan_connect_hue(instance);
    }

    return 0;
}

static void smart_home_lan_join(SmartHomeLan* instance) {
    if(instance->thread != NULL) {
        instance->should_stop = true;
        furi_thread_join(instance->thread);
        furi_thread_free(instance->thread);
        instance->thread = NULL;
    }
}

SmartHomeLan* smart_home_lan_alloc(SmartHomeLanCallback callback, void* context) {
    furi_check(callback);

    SmartHomeLan* instance = malloc(sizeof(SmartHomeLan));
    instance->callback = callback;
    instance->context = context;
    instance->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->message = furi_string_alloc();
    wiim_discovery_reset(&instance->found);

    return instance;
}

void smart_home_lan_free(SmartHomeLan* instance) {
    furi_check(instance);

    smart_home_lan_join(instance);
    furi_string_free(instance->message);
    furi_mutex_free(instance->mutex);
    free(instance);
}

const SmartHomeLanKindInfo* smart_home_lan_get_kind_info(SmartHomeLanKind kind) {
    furi_check(kind < SmartHomeLanKindCount);
    return &smart_home_lan_kinds[kind];
}

void smart_home_lan_set_kind(SmartHomeLan* instance, SmartHomeLanKind kind) {
    furi_check(instance);
    furi_check(kind < SmartHomeLanKindCount);
    instance->kind = kind;
}

SmartHomeLanKind smart_home_lan_get_kind(const SmartHomeLan* instance) {
    furi_check(instance);
    return instance->kind;
}

bool smart_home_lan_get_stored(const SmartHomeLan* instance, FuriString* host) {
    furi_check(instance);
    furi_check(host);

    furi_string_reset(host);

    if(instance->kind == SmartHomeLanKindWiim) {
        WiimConfig* config = malloc(sizeof(WiimConfig));
        if(wiim_config_load(config)) {
            furi_string_set_str(host, config->host);
        }
        free(config);
    } else if(instance->kind == SmartHomeLanKindLutron) {
        LutronPairing* pairing = lutron_pairing_alloc();
        if(lutron_pairing_load(pairing)) {
            furi_string_set_str(host, pairing->host);
        }
        lutron_pairing_free(pairing);
    } else {
        HueBridge* bridge = malloc(sizeof(HueBridge));
        if(hue_bridge_load(bridge)) {
            furi_string_set_str(host, bridge->host);
        }
        memset(bridge, 0, sizeof(HueBridge));
        free(bridge);
    }

    return !furi_string_empty(host);
}

bool smart_home_lan_forget(SmartHomeLan* instance) {
    furi_check(instance);
    bool is_removed = false;
    if(instance->kind == SmartHomeLanKindWiim) {
        is_removed = wiim_config_remove();
    } else if(instance->kind == SmartHomeLanKindLutron) {
        is_removed = lutron_pairing_remove();
    } else {
        is_removed = hue_bridge_remove();
    }
    return is_removed;
}

void smart_home_lan_start(SmartHomeLan* instance, SmartHomeLanJob job) {
    furi_check(instance);

    smart_home_lan_join(instance);

    instance->job = job;
    instance->should_stop = false;
    instance->step = SmartHomeLanStepWorking;
    instance->is_ok = false;
    furi_string_reset(instance->message);

    instance->thread = furi_thread_alloc_ex(
        "SmartHomeLan", SMART_HOME_LAN_STACK_SIZE, smart_home_lan_thread, instance);
    furi_thread_start(instance->thread);
}

void smart_home_lan_cancel(SmartHomeLan* instance) {
    furi_check(instance);
    instance->should_stop = true;
}

const WiimDiscovery* smart_home_lan_get_found(const SmartHomeLan* instance) {
    furi_check(instance);
    return &instance->found;
}

void smart_home_lan_choose(SmartHomeLan* instance, size_t index) {
    furi_check(instance);
    furi_check(index < instance->found.count);
    instance->chosen = instance->found.players[index];
}

const char* smart_home_lan_get_chosen_name(const SmartHomeLan* instance) {
    furi_check(instance);
    return instance->chosen.name;
}

SmartHomeLanStep
    smart_home_lan_get_step(SmartHomeLan* instance, FuriString* message, bool* is_ok) {
    furi_check(instance);
    furi_check(message);
    furi_check(is_ok);

    furi_check(furi_mutex_acquire(instance->mutex, FuriWaitForever) == FuriStatusOk);
    const SmartHomeLanStep step = instance->step;
    furi_string_set(message, instance->message);
    *is_ok = instance->is_ok;
    furi_check(furi_mutex_release(instance->mutex) == FuriStatusOk);

    return step;
}
