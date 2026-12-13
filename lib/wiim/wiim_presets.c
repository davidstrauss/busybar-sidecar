#include "wiim_presets.h"

#include <furi.h>

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define WIIM_PRESETS_TAG_QUEUE_OPEN  "<QueueContext"
#define WIIM_PRESETS_TAG_QUEUE_CLOSE "</QueueContext>"
#define WIIM_PRESETS_TAG_KEY_OPEN    "<Key"
#define WIIM_PRESETS_TAG_KEY_CLOSE   "</Key"
#define WIIM_PRESETS_TAG_NAME_OPEN   "<Name>"
#define WIIM_PRESETS_TAG_NAME_CLOSE  "</Name>"
#define WIIM_PRESETS_TAG_MAX_OPEN    "<MaxNumber>"
#define WIIM_PRESETS_TAG_KEY_LIST    "<KeyList"
#define WIIM_PRESETS_KEY_NUMBER_MAX  (99)
#define WIIM_PRESETS_KEY_DIGITS_MAX  (2)
#define WIIM_PRESETS_NUMERIC_PREFIX  "&#"
#define WIIM_PRESETS_HEX_PREFIX      "&#x"
#define WIIM_PRESETS_DECIMAL_BASE    (10)
#define WIIM_PRESETS_HEX_BASE        (16)
#define WIIM_PRESETS_ASCII_MAX       (0x7F)
#define WIIM_PRESETS_NON_ASCII       '?'

typedef struct {
    const char* name;
    char value;
} WiimPresetsEntity;

static const WiimPresetsEntity wiim_presets_entities[] = {
    {"&lt;", '<'},
    {"&gt;", '>'},
    {"&amp;", '&'},
    {"&quot;", '"'},
    {"&apos;", '\''},
};

static size_t wiim_presets_decode_numeric(const char* src, size_t src_len, char* out) {
    size_t consumed = 0;
    const char* end = memchr(src, ';', src_len);

    const size_t prefix_len = strlen(WIIM_PRESETS_NUMERIC_PREFIX);
    if((end != NULL) && (src_len > prefix_len) &&
       (memcmp(src, WIIM_PRESETS_NUMERIC_PREFIX, prefix_len) == 0)) {
        const bool is_hex = (tolower((unsigned char)src[prefix_len]) == 'x');
        char* parsed_end = NULL;
        const unsigned long code = strtoul(
            src + (is_hex ? strlen(WIIM_PRESETS_HEX_PREFIX) : prefix_len),
            &parsed_end,
            is_hex ? WIIM_PRESETS_HEX_BASE : WIIM_PRESETS_DECIMAL_BASE);
        if(parsed_end == end) {
            *out = (code <= WIIM_PRESETS_ASCII_MAX) ? (char)code : WIIM_PRESETS_NON_ASCII;
            consumed = (size_t)(end - src) + 1;
        }
    }

    return consumed;
}

static size_t wiim_presets_decode_entity(const char* src, size_t src_len, char* out) {
    size_t consumed = 0;

    for(size_t i = 0; (i < COUNT_OF(wiim_presets_entities)) && (consumed == 0); ++i) {
        const size_t name_len = strlen(wiim_presets_entities[i].name);
        if((src_len >= name_len) && (memcmp(src, wiim_presets_entities[i].name, name_len) == 0)) {
            *out = wiim_presets_entities[i].value;
            consumed = name_len;
        }
    }

    if(consumed == 0) {
        consumed = wiim_presets_decode_numeric(src, src_len, out);
    }

    return consumed;
}

// dst must hold src_len + 1 bytes; entities never expand.
static size_t wiim_presets_unescape(const char* src, size_t src_len, char* dst) {
    size_t out_len = 0;
    size_t i = 0;

    while(i < src_len) {
        size_t consumed = 0;
        if(src[i] == '&') {
            consumed = wiim_presets_decode_entity(src + i, src_len - i, &dst[out_len]);
        }
        if(consumed == 0) {
            dst[out_len] = src[i];
            consumed = 1;
        }
        ++out_len;
        i += consumed;
    }

    dst[out_len] = '\0';
    return out_len;
}

static char* wiim_presets_extract_key_list(const char* response) {
    char* key_list = NULL;

    const char* open = strstr(response, WIIM_PRESETS_TAG_QUEUE_OPEN);
    const char* content = (open != NULL) ? strchr(open, '>') : NULL;
    const char* close = (content != NULL) ? strstr(content, WIIM_PRESETS_TAG_QUEUE_CLOSE) : NULL;

    if(close != NULL) {
        ++content;
        const size_t content_len = (size_t)(close - content);
        key_list = malloc(content_len + 1);
        wiim_presets_unescape(content, content_len, key_list);
    }

    return key_list;
}

static uint32_t wiim_presets_parse_max_number(const char* key_list) {
    uint32_t max_number = 0;
    const char* tag = strstr(key_list, WIIM_PRESETS_TAG_MAX_OPEN);

    if(tag != NULL) {
        max_number = (uint32_t)strtoul(
            tag + strlen(WIIM_PRESETS_TAG_MAX_OPEN), NULL, WIIM_PRESETS_DECIMAL_BASE);
    }

    return max_number;
}

static void wiim_presets_report_name(
    const char* start,
    const char* end,
    uint32_t number,
    WiimPresetsCallback callback,
    void* context) {
    const char* name_open = strstr(start, WIIM_PRESETS_TAG_NAME_OPEN);
    if((name_open == NULL) || (name_open >= end)) {
        return;
    }

    const char* name = name_open + strlen(WIIM_PRESETS_TAG_NAME_OPEN);
    const char* name_close = strstr(name, WIIM_PRESETS_TAG_NAME_CLOSE);
    if((name_close == NULL) || (name_close > end) || (name_close == name)) {
        return;
    }

    char buffer[WIIM_PRESETS_NAME_SIZE];
    const size_t name_len = MIN((size_t)(name_close - name), sizeof(buffer) - 1);
    wiim_presets_unescape(name, name_len, buffer);
    callback(number, buffer, context);
}

// Returns where to continue scanning.
static const char*
    wiim_presets_parse_key(const char* tag, WiimPresetsCallback callback, void* context) {
    const char* cursor = tag + strlen(WIIM_PRESETS_TAG_KEY_OPEN);
    if(!isdigit((unsigned char)*cursor)) {
        return cursor;
    }

    char* number_end = NULL;
    const unsigned long number = strtoul(cursor, &number_end, WIIM_PRESETS_DECIMAL_BASE);
    if((*number_end != '>') || (number == 0) || (number > WIIM_PRESETS_KEY_NUMBER_MAX)) {
        return number_end;
    }

    char close_tag[sizeof(WIIM_PRESETS_TAG_KEY_CLOSE) + WIIM_PRESETS_KEY_DIGITS_MAX + 1];
    snprintf(close_tag, sizeof(close_tag), WIIM_PRESETS_TAG_KEY_CLOSE "%lu>", number);
    const char* body = number_end + 1;
    const char* end = strstr(body, close_tag);
    if(end == NULL) {
        return body;
    }

    wiim_presets_report_name(body, end, (uint32_t)number, callback, context);
    return end + strlen(close_tag);
}

bool wiim_presets_parse(
    const char* response,
    WiimPresetsCallback callback,
    void* context,
    uint32_t* out_max_number) {
    furi_check(response);
    furi_check(callback);
    furi_check(out_max_number);

    *out_max_number = 0;
    char* key_list = wiim_presets_extract_key_list(response);
    const bool is_found = (key_list != NULL) &&
                          (strstr(key_list, WIIM_PRESETS_TAG_KEY_LIST) != NULL);

    if(is_found) {
        *out_max_number = wiim_presets_parse_max_number(key_list);

        const char* cursor = key_list;
        const char* tag = NULL;
        while((tag = strstr(cursor, WIIM_PRESETS_TAG_KEY_OPEN)) != NULL) {
            cursor = wiim_presets_parse_key(tag, callback, context);
        }
    }

    free(key_list);
    return is_found;
}
