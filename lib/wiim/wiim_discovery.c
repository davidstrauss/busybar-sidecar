#include "wiim_discovery.h"

#include <furi.h>

#include <strings.h>

#define WIIM_DISCOVERY_LABELS          (4) // <name> . _linkplay . _tcp . local
#define WIIM_DISCOVERY_LABEL_SIZE_MAX  (63)
#define WIIM_DISCOVERY_IPV4_SIZE       (4)
#define WIIM_DISCOVERY_LINK_LOCAL_0    (169)
#define WIIM_DISCOVERY_LINK_LOCAL_1    (254)
#define WIIM_DISCOVERY_UTF8_CONT_MASK  (0xC0)
#define WIIM_DISCOVERY_UTF8_CONT_VALUE (0x80)
#define WIIM_DISCOVERY_ASCII_DELETE    (0x7F)

typedef struct {
    const uint8_t* text;
    size_t size;
} WiimDiscoveryLabel;

static const char* const wiim_discovery_suffix_labels[WIIM_DISCOVERY_LABELS - 2] = {
    "_tcp",
    "local",
};

static bool wiim_discovery_label_equals(const WiimDiscoveryLabel* label, const char* text) {
    return (label->size == strlen(text)) &&
           (strncasecmp((const char*)label->text, text, label->size) == 0);
}

// Splits a name in DNS label encoding; false unless it has exactly
// WIIM_DISCOVERY_LABELS labels.
static bool wiim_discovery_split(
    const uint8_t* data,
    size_t size,
    WiimDiscoveryLabel labels[WIIM_DISCOVERY_LABELS]) {
    size_t count = 0;
    size_t offset = 0;
    bool is_valid = false;

    while(offset < size) {
        const size_t label_size = data[offset++];
        if(label_size == 0) {
            is_valid = (count == WIIM_DISCOVERY_LABELS);
            break;
        }
        if((label_size > WIIM_DISCOVERY_LABEL_SIZE_MAX) || (label_size > size - offset) ||
           (count == WIIM_DISCOVERY_LABELS)) {
            break;
        }
        labels[count].text = &data[offset];
        labels[count].size = label_size;
        ++count;
        offset += label_size;
    }

    return is_valid;
}

static void wiim_discovery_copy_name(char* out, const WiimDiscoveryLabel* label) {
    size_t size = MIN(label->size, (size_t)WIIM_DISCOVERY_NAME_SIZE - 1);

    // Do not cut a UTF-8 sequence in half.
    if(size < label->size) {
        while((size > 0) && ((label->text[size] & WIIM_DISCOVERY_UTF8_CONT_MASK) ==
                             WIIM_DISCOVERY_UTF8_CONT_VALUE)) {
            --size;
        }
    }

    for(size_t i = 0; i < size; ++i) {
        const uint8_t c = label->text[i];
        out[i] = ((c < ' ') || (c == WIIM_DISCOVERY_ASCII_DELETE)) ? '?' : (char)c;
    }
    out[size] = '\0';
}

static void wiim_discovery_on_ptr(WiimDiscovery* instance, const uint8_t* data, size_t size) {
    WiimDiscoveryLabel labels[WIIM_DISCOVERY_LABELS];
    bool is_player = !instance->is_pending_player && wiim_discovery_split(data, size, labels);

    is_player = is_player && wiim_discovery_label_equals(&labels[1], instance->service);
    for(size_t i = 2; is_player && (i < WIIM_DISCOVERY_LABELS); ++i) {
        is_player = wiim_discovery_label_equals(&labels[i], wiim_discovery_suffix_labels[i - 2]);
    }

    if(is_player) {
        wiim_discovery_copy_name(instance->pending.name, &labels[0]);
        instance->is_pending_player = true;
    }
}

static void wiim_discovery_on_a(WiimDiscovery* instance, const uint8_t* data, size_t size) {
    const bool is_usable =
        (size == WIIM_DISCOVERY_IPV4_SIZE) && (instance->pending.host[0] == '\0') &&
        (data[0] != 0) &&
        !((data[0] == WIIM_DISCOVERY_LINK_LOCAL_0) && (data[1] == WIIM_DISCOVERY_LINK_LOCAL_1));

    if(is_usable) {
        snprintf(
            instance->pending.host,
            sizeof(instance->pending.host),
            "%u.%u.%u.%u",
            data[0],
            data[1],
            data[2],
            data[3]);
    }
}

static void wiim_discovery_commit(WiimDiscovery* instance) {
    const WiimDiscoveryPlayer* pending = &instance->pending;

    if(instance->is_pending_player && (pending->host[0] != '\0')) {
        bool is_known = false;
        for(size_t i = 0; (i < instance->count) && !is_known; ++i) {
            is_known = (strcmp(instance->players[i].host, pending->host) == 0);
        }

        if(!is_known && (instance->count < WIIM_DISCOVERY_PLAYERS_MAX)) {
            instance->players[instance->count++] = *pending;
        }
    }

    memset(&instance->pending, 0, sizeof(instance->pending));
    instance->is_pending_player = false;
}

void wiim_discovery_reset(WiimDiscovery* instance) {
    wiim_discovery_reset_for_service(instance, WIIM_DISCOVERY_SERVICE);
}

void wiim_discovery_reset_for_service(WiimDiscovery* instance, const char* service) {
    furi_check(instance);
    furi_check(service);
    memset(instance, 0, sizeof(WiimDiscovery));
    instance->service = service;
}

void wiim_discovery_add_record(
    WiimDiscovery* instance,
    uint16_t type,
    const uint8_t* data,
    size_t size,
    bool is_frame_first,
    bool is_frame_last) {
    furi_check(instance);
    furi_check(data || (size == 0));

    if(is_frame_first) {
        wiim_discovery_commit(instance);
    }

    if(type == WIIM_DISCOVERY_RECORD_PTR) {
        wiim_discovery_on_ptr(instance, data, size);
    } else if(type == WIIM_DISCOVERY_RECORD_A) {
        wiim_discovery_on_a(instance, data, size);
    }

    if(is_frame_last) {
        wiim_discovery_commit(instance);
    }
}

void wiim_discovery_finish(WiimDiscovery* instance) {
    furi_check(instance);
    wiim_discovery_commit(instance);
}
