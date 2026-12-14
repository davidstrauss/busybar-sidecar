/**
 * @brief Devices on the local network that Smart home settings can find and pair.
 *
 * A worker thread searches with mDNS and pairs with the chosen device, so the
 * scenes stay responsive. It reports through the app's custom events
 * AppEventLanProgress and AppEventLanDone.
 */
#pragma once

#include <furi.h>
#include <wiim/wiim_discovery.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Kinds of device. */
typedef enum {
    SmartHomeLanKindWiim, /**< WiiM / LinkPlay player. */
    SmartHomeLanKindLutron, /**< Lutron processor (HomeWorks QSX, RA3, Caseta). */
    SmartHomeLanKindHue, /**< Philips Hue bridge. */
    SmartHomeLanKindCount,
} SmartHomeLanKind;

/** What the worker does. */
typedef enum {
    SmartHomeLanJobScan, /**< Fill the device list. */
    SmartHomeLanJobConnect, /**< Pair with the chosen device and store it. */
} SmartHomeLanJob;

/** Where a job stands, for the screens. */
typedef enum {
    SmartHomeLanStepWorking, /**< Busy, nothing for the user to do. */
    SmartHomeLanStepSlow, /**< Busy with a step that can take a minute or two. */
    SmartHomeLanStepPressButton, /**< Waiting for the user to press the device's button. */
    SmartHomeLanStepDone, /**< Finished; see is_ok and the message. */
} SmartHomeLanStep;

/** Fixed text and settings of a kind. */
typedef struct {
    const char* menu_text; /**< Item in Smart home settings. */
    const char* location; /**< Navigation bar text. */
    const char* device_text; /**< Singular noun, e.g. "player". */
    const char* find_text; /**< Search menu item. */
    const char* service; /**< DNS-SD service. */
    const char* button_text; /**< Request to press the pairing button, NULL if none. */
    const char* button_time_text; /**< How long the device waits for it. */
    /** Name shown for each device found, or NULL to show the name it advertises. */
    const char* found_name;
} SmartHomeLanKindInfo;

typedef struct SmartHomeLan SmartHomeLan;

/** Called from the worker thread on progress (is_done false) and at the end (true). */
typedef void (*SmartHomeLanCallback)(bool is_done, void* context);

SmartHomeLan* smart_home_lan_alloc(SmartHomeLanCallback callback, void* context);

/** Stops and waits for the worker. */
void smart_home_lan_free(SmartHomeLan* instance);

const SmartHomeLanKindInfo* smart_home_lan_get_kind_info(SmartHomeLanKind kind);

void smart_home_lan_set_kind(SmartHomeLan* instance, SmartHomeLanKind kind);

SmartHomeLanKind smart_home_lan_get_kind(const SmartHomeLan* instance);

/**
 * @brief Read the stored device of the current kind.
 *
 * @param[out] host receives its address, emptied if none is stored
 * @returns true if one is stored
 */
bool smart_home_lan_get_stored(const SmartHomeLan* instance, FuriString* host);

/** Delete the stored device of the current kind. */
bool smart_home_lan_forget(SmartHomeLan* instance);

/**
 * @brief Start a job, after waiting for any earlier one to end.
 *
 * For SmartHomeLanJobConnect the device is the one chosen with
 * smart_home_lan_choose().
 */
void smart_home_lan_start(SmartHomeLan* instance, SmartHomeLanJob job);

/** Ask the running job to stop; returns at once. */
void smart_home_lan_cancel(SmartHomeLan* instance);

/** Devices found by the last scan; valid after its AppEventLanDone. */
const WiimDiscovery* smart_home_lan_get_found(const SmartHomeLan* instance);

/** Choose a device of the last scan to connect to. */
void smart_home_lan_choose(SmartHomeLan* instance, size_t index);

/** Name of the chosen device. */
const char* smart_home_lan_get_chosen_name(const SmartHomeLan* instance);

/**
 * @brief Where the job stands.
 *
 * @param[out] message receives a sentence for the user (progress or the error)
 * @param[out] is_ok on SmartHomeLanStepDone, whether it worked
 */
SmartHomeLanStep smart_home_lan_get_step(SmartHomeLan* instance, FuriString* message, bool* is_ok);

#ifdef __cplusplus
}
#endif
