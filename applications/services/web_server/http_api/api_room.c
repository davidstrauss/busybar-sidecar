#include "http_api.h"

#include <furi.h>
#include <room/room_catalog.h>
#include <room/room_config.h>

#define TAG "HttpRoom"

// The room screen's devices, for the editor at /room/.
//
// GET  /api/room          the room, and the symbols and choices it may use
// PUT  /api/room          replace the room (the room.json form); the room
//                         screen uses it the next time it opens
// GET  /api/room/catalog  what the Lutron processor and Hue bridge offer;
//                         read in the background the first time
// POST /api/room/catalog  read them again

typedef struct {
    RoomCatalog* catalog;
} ApiRoomCtx;

static bool api_room_icon_is_shade(RoomIcon icon) {
    return (icon == RoomIconShadeLeft) || (icon == RoomIconShadeRight) || (icon == RoomIconShades);
}

static void api_room_reply_config(struct mg_connection* conn, const RoomConfig* config) {
    FuriString* text = furi_string_alloc();
    FuriString* reply = furi_string_alloc();

    if(!room_config_to_text(config, text)) {
        MG_REPLY_ERROR(conn, 503, "Out of memory");
    } else {
        furi_string_printf(reply, "{\"config\":%s,\"icons\":[", furi_string_get_cstr(text));
        for(size_t i = 0; i < RoomIconCount; ++i) {
            const RoomIcon icon = (RoomIcon)i;
            furi_string_cat_printf(
                reply,
                "%s{\"id\":\"%s\",\"label\":\"%s\",\"is_shade\":%s,\"is_editable\":%s}",
                (i > 0) ? "," : "",
                room_config_get_icon_name(icon),
                room_config_get_icon_label(icon),
                api_room_icon_is_shade(icon) ? "true" : "false",
                room_config_is_editable_icon(icon) ? "true" : "false");
        }
        furi_string_cat_str(reply, "],\"front_off\":[");
        for(size_t i = 0; i < RoomFrontOffCount; ++i) {
            const RoomFrontOff front_off = (RoomFrontOff)i;
            furi_string_cat_printf(
                reply,
                "%s{\"id\":\"%s\",\"label\":\"%s\"}",
                (i > 0) ? "," : "",
                room_config_get_front_off_name(front_off),
                room_config_get_front_off_label(front_off));
        }
        furi_string_cat_str(reply, "]}\n");
        MG_REPLY_OK_BODY(conn, "%s", furi_string_get_cstr(reply));
    }

    furi_string_free(reply);
    furi_string_free(text);
}

static void api_room_get(struct mg_connection* conn) {
    RoomConfig* config = malloc(sizeof(RoomConfig));
    FuriString* error = furi_string_alloc();

    if(room_config_load(config, error)) {
        api_room_reply_config(conn, config);
    } else {
        MG_REPLY_ERROR(conn, 503, furi_string_get_cstr(error));
    }

    furi_string_free(error);
    free(config);
}

static void api_room_put(struct mg_connection* conn, struct mg_http_message* msg) {
    RoomConfig* config = malloc(sizeof(RoomConfig));
    FuriString* error = furi_string_alloc();

    if(!room_config_parse_text(msg->body.buf, msg->body.len, config, error)) {
        MG_REPLY_ERROR(conn, 400, furi_string_get_cstr(error));
    } else if(!room_config_save(config)) {
        MG_REPLY_ERROR(conn, 503, "Cannot write the room");
    } else {
        FURI_LOG_I(TAG, "Room saved: %u symbols", config->target_count);
        api_room_reply_config(conn, config);
    }

    furi_string_free(error);
    free(config);
}

static void api_room_catalog(ApiRoomCtx* context, struct mg_connection* conn, bool is_refresh) {
    if(is_refresh || !room_catalog_is_started(context->catalog)) {
        room_catalog_refresh(context->catalog);
    }
    FuriString* text = furi_string_alloc();
    room_catalog_get_json(context->catalog, text);
    MG_REPLY_OK_BODY(conn, "%s\n", furi_string_get_cstr(text));
    furi_string_free(text);
}

void* http_api_room_alloc(void) {
    ApiRoomCtx* context = malloc(sizeof(ApiRoomCtx));
    context->catalog = room_catalog_alloc();
    return context;
}

void http_api_room_free(void* ctx) {
    furi_assert(ctx);
    ApiRoomCtx* context = ctx;
    room_catalog_free(context->catalog);
    free(context);
}

bool http_api_room_callback(
    FuriString* path,
    HttpMethod method,
    struct mg_connection* conn,
    struct mg_http_message* msg,
    void* ctx) {
    ApiRoomCtx* context = ctx;

    if(IS_HTTP_ENDPOINT(path)) {
        if(method == HttpMethodGet) {
            api_room_get(conn);
        } else if(method == HttpMethodPut) {
            api_room_put(conn, msg);
        } else if(method == HttpMethodOptions) {
            http_reply_cors_preflight(conn, HttpMethodGet | HttpMethodPut);
        } else {
            http_reply_405_method_not_allowed(conn, HttpMethodGet | HttpMethodPut, false);
        }
        return true;
    }

    if(furi_string_equal(path, "catalog")) {
        if((method == HttpMethodGet) || (method == HttpMethodPost)) {
            api_room_catalog(context, conn, method == HttpMethodPost);
        } else if(method == HttpMethodOptions) {
            http_reply_cors_preflight(conn, HttpMethodGet | HttpMethodPost);
        } else {
            http_reply_405_method_not_allowed(conn, HttpMethodGet | HttpMethodPost, false);
        }
        return true;
    }

    return false;
}
