#pragma once

#include <hue/hue_bridge.h>
#include <hue/hue_clip.h>

#include <furi.h>
#include <cli/cli_command.h>
#include <cjson/cJSON.h>

#define TAG "HueCli"

typedef struct {
    PipeSide* pipe;
    LanHttp* client;
    HueBridge bridge;
    FuriString* body;
    FuriString* error;
    FuriString* headers;
} HueCli;

typedef void (*HueCliCommandHandler)(HueCli* instance, FuriString* args);

// Shared helpers (hue_cli.c)

bool hue_cli_load_bridge(HueCli* instance);

void hue_cli_print_heap(const HueCli* instance);

cJSON*
    hue_cli_clip_request(HueCli* instance, const char* method, const char* path, const char* body);

bool hue_cli_should_stop(HueCli* instance);

LanHttpStatus hue_cli_send(
    HueCli* instance,
    bool is_authenticated,
    const char* method,
    const char* path,
    const char* body,
    int* out_http_status);

// Commands (hue_cli_pair.c)

void hue_cli_command_pair(HueCli* instance, FuriString* args);

void hue_cli_command_status(HueCli* instance, FuriString* args);

void hue_cli_command_unpair(HueCli* instance, FuriString* args);

// Commands (hue_cli_resources.c)

void hue_cli_command_lights(HueCli* instance, FuriString* args);

void hue_cli_command_scenes(HueCli* instance, FuriString* args);

void hue_cli_command_recall(HueCli* instance, FuriString* args);

void hue_cli_command_light(HueCli* instance, FuriString* args);

// Commands (hue_cli_events.c)

void hue_cli_command_events(HueCli* instance, FuriString* args);
