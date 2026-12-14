#include "wiim_queue.h"

#include <string.h>

#define WIIM_QUEUE_YTM_SOURCE   "YouTubeMusic"
#define WIIM_QUEUE_YTM_BASE_URL "https://youtubemediaconnect.googleapis.com/v1/"
#define WIIM_QUEUE_YTM_PAGE     "?pageSize=50"
#define WIIM_QUEUE_QUALITY      "182"
#define WIIM_QUEUE_CONTROL_MAX  (0x20)

typedef struct {
    const char* prefix;
    const char* stream_type;
    const char* load_method;
} WiimQueueYtmKind;

static const WiimQueueYtmKind wiim_queue_ytm_kinds[] = {
    {"playlists/", "playlist", ":loadItems"},
    {"albums/", "album", ":loadItems"},
    {"artists/", "artist", ":loadTopTracks"},
};

static const WiimQueueYtmKind* wiim_queue_ytm_kind(const char* resource) {
    const WiimQueueYtmKind* kind = NULL;

    for(size_t i = 0; (i < COUNT_OF(wiim_queue_ytm_kinds)) && (kind == NULL); ++i) {
        const char* prefix = wiim_queue_ytm_kinds[i].prefix;
        if(strncmp(resource, prefix, strlen(prefix)) == 0) {
            kind = &wiim_queue_ytm_kinds[i];
        }
    }

    return kind;
}

static bool wiim_queue_is_id_char(char c) {
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z')) ||
           ((c >= '0') && (c <= '9')) || (c == '-') || (c == '_');
}

bool wiim_queue_is_youtube_music_resource(const char* resource) {
    furi_check(resource);

    const WiimQueueYtmKind* kind = wiim_queue_ytm_kind(resource);
    const size_t length = strnlen(resource, WIIM_QUEUE_RESOURCE_SIZE);
    bool is_valid = (kind != NULL) && (length < WIIM_QUEUE_RESOURCE_SIZE);

    if(is_valid) {
        const char* id = resource + strlen(kind->prefix);
        is_valid = (*id != '\0');
        for(; is_valid && (*id != '\0'); ++id) {
            is_valid = wiim_queue_is_id_char(*id);
        }
    }

    return is_valid;
}

bool wiim_queue_is_valid_name(const char* name) {
    furi_check(name);

    const size_t length = strnlen(name, WIIM_QUEUE_NAME_SIZE);
    bool is_valid = (length > 0) && (length < WIIM_QUEUE_NAME_SIZE);

    for(size_t i = 0; is_valid && (i < length); ++i) {
        is_valid = ((unsigned char)name[i] >= WIIM_QUEUE_CONTROL_MAX);
    }

    return is_valid;
}

void wiim_queue_cat_escaped(FuriString* out, const char* text) {
    furi_check(out);
    furi_check(text);

    for(const char* c = text; *c != '\0'; ++c) {
        switch(*c) {
        case '&':
            furi_string_cat_str(out, "&amp;");
            break;
        case '<':
            furi_string_cat_str(out, "&lt;");
            break;
        case '>':
            furi_string_cat_str(out, "&gt;");
            break;
        case '"':
            furi_string_cat_str(out, "&quot;");
            break;
        case '\'':
            furi_string_cat_str(out, "&apos;");
            break;
        default:
            furi_string_push_back(out, *c);
            break;
        }
    }
}

static void wiim_queue_cat_element(FuriString* out, const char* element, const char* text) {
    furi_string_cat_printf(out, "<%s>", element);
    wiim_queue_cat_escaped(out, text);
    furi_string_cat_printf(out, "</%s>", element);
}

bool wiim_queue_youtube_music(const char* resource, const char* name, FuriString* out) {
    furi_check(resource);
    furi_check(name);
    furi_check(out);

    furi_string_reset(out);
    if(!wiim_queue_is_youtube_music_resource(resource) || !wiim_queue_is_valid_name(name)) {
        return false;
    }

    const WiimQueueYtmKind* kind = wiim_queue_ytm_kind(resource);
    FuriString* search_url = furi_string_alloc_printf(
        WIIM_QUEUE_YTM_BASE_URL "%s%s" WIIM_QUEUE_YTM_PAGE, resource, kind->load_method);

    furi_string_cat_str(out, "<?xml version=\"1.0\" ?><PlayList>");
    wiim_queue_cat_element(out, "ListName", name);
    furi_string_cat_str(out, "<ListInfo>");
    wiim_queue_cat_element(out, "SourceName", WIIM_QUEUE_YTM_SOURCE);
    wiim_queue_cat_element(out, "SearchUrl", furi_string_get_cstr(search_url));
    wiim_queue_cat_element(out, "TrackNumber", "0");
    wiim_queue_cat_element(out, "PicUrl", "");
    wiim_queue_cat_element(out, "StreamType", kind->stream_type);
    wiim_queue_cat_element(out, "StreamId", resource);
    wiim_queue_cat_element(out, "ShowName", name);
    wiim_queue_cat_element(out, "Quality", WIIM_QUEUE_QUALITY);
    furi_string_cat_str(out, "</ListInfo></PlayList>");

    furi_string_free(search_url);
    return true;
}
