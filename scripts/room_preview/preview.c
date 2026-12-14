// Renders room screen frames on the host, for looking at the design without a
// bar: writes <out_dir>/<name>_front.ppm (72x16 RGB) and _back.pgm (160x80 L8).
#include "room_draw.h"

#include <stdio.h>
#include <string.h>

static RoomConfig config = {
    .targets =
        {
            {.icon = RoomIconShadeLeft, .zones = {1}, .zone_count = 1},
            {.icon = RoomIconShadeRight, .zones = {2}, .zone_count = 1},
            {.icon = RoomIconShades, .zones = {1, 2}, .zone_count = 2},
            {.icon = RoomIconBed, .zones = {3}, .zone_count = 1},
            {.icon = RoomIconCloset, .zones = {4}, .zone_count = 1},
            {.icon = RoomIconDoor, .zones = {5}, .zone_count = 1},
            {.icon = RoomIconBath, .zones = {6}, .zone_count = 1},
        },
    .target_count = 7,
    .kelvins = {2200, 2700, 3000, 3500, 4000, 5000, 6500},
    .kelvin_count = 7,
    .idle_seconds = 30,
};

static RoomState make_state(void) {
    RoomState state = {.link = RoomLinkOnline};
    const RoomTargetState shade_left = {true, true, false, 30, 0, RoomMotionStill};
    const RoomTargetState shade_right = {true, true, false, 75, 0, RoomMotionStill};
    state.targets[0] = shade_left;
    state.targets[1] = shade_right;
    state.targets[2] = (RoomTargetState){true, true, false, 52, 0, RoomMotionStill};
    // Bed: a Ketra light at warm white.
    state.targets[3] = (RoomTargetState){
        true, false, true, 60, 2700, RoomMotionStill, .has_hue = true};
    state.targets[4] = (RoomTargetState){true, false, false, 0, 0, RoomMotionStill};
    // Door: a plain dimmer, low.
    state.targets[5] = (RoomTargetState){true, false, false, 20, 0, RoomMotionStill};
    // Bath: a Hue colour light showing violet.
    state.targets[6] = (RoomTargetState){
        true, false, true, 80, 4000, RoomMotionStill, .has_hue = true, .is_hue = true, .hue = 275};
    return state;
}

static void write_frames(const char* dir, const char* name, const RoomDrawScene* scene) {
    static uint8_t front[ROOM_DRAW_FRONT_W * ROOM_DRAW_FRONT_H * ROOM_DRAW_FRONT_BPP];
    static uint8_t back[ROOM_DRAW_BACK_W * ROOM_DRAW_BACK_H];
    char path[512];

    room_draw_front(scene, front);
    snprintf(path, sizeof(path), "%s/%s_front.ppm", dir, name);
    FILE* file = fopen(path, "wb");
    fprintf(file, "P6 %u %u 255\n", ROOM_DRAW_FRONT_W, ROOM_DRAW_FRONT_H);
    for(size_t i = 0; i < ROOM_DRAW_FRONT_W * ROOM_DRAW_FRONT_H; ++i) {
        const uint8_t rgb[3] = {front[i * 3 + 2], front[i * 3 + 1], front[i * 3]};
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);

    room_draw_back(scene, back);
    snprintf(path, sizeof(path), "%s/%s_back.pgm", dir, name);
    file = fopen(path, "wb");
    fprintf(file, "P5 %u %u 255\n", ROOM_DRAW_BACK_W, ROOM_DRAW_BACK_H);
    fwrite(back, 1, sizeof(back), file);
    fclose(file);
}

static void select_target(RoomDrawScene* scene, const RoomState* state, size_t index) {
    const RoomTargetState* target = &state->targets[index];
    scene->selected = index;
    scene->level = target->level;
    scene->color = (RoomColor){.is_hue = target->is_hue, .kelvin = target->kelvin, .hue = target->hue};
}

int main(int argc, char** argv) {
    const char* dir = (argc > 1) ? argv[1] : ".";
    RoomState state = make_state();
    RoomDrawScene scene = {
        .config = &config, .state = &state, .frame = 3, .kelvin_min = 2200, .kelvin_max = 6500};

    // A colour light: the brightness half selected, then the colour half.
    select_target(&scene, &state, 3);
    scene.mode = RoomDrawModeSelect;
    write_frames(dir, "01_select_bed_brightness", &scene);

    scene.mode = RoomDrawModeAdjust;
    scene.level = 85;
    write_frames(dir, "02_adjust_bed_brightness", &scene);

    scene.level = 60;
    scene.mode = RoomDrawModeSelect;
    scene.is_color_part = true;
    write_frames(dir, "03_select_bed_color", &scene);

    scene.mode = RoomDrawModeAdjust;
    scene.color.kelvin = 4000;
    write_frames(dir, "04_adjust_bed_4000k", &scene);
    scene.color.kelvin = 6500;
    write_frames(dir, "05_adjust_bed_6500k", &scene);
    scene.color = (RoomColor){.is_hue = true, .kelvin = 6500, .hue = 120};
    write_frames(dir, "06_adjust_bed_green", &scene);
    scene.is_color_part = false;

    // A Hue colour light showing violet.
    select_target(&scene, &state, 6);
    scene.mode = RoomDrawModeSelect;
    write_frames(dir, "07_select_bath", &scene);

    // Shades and plain dimmers keep one mark.
    select_target(&scene, &state, 0);
    state.targets[0].motion = RoomMotionDown;
    write_frames(dir, "08_select_left_shade_moving", &scene);
    state.targets[0].motion = RoomMotionStill;

    select_target(&scene, &state, 1);
    scene.mode = RoomDrawModeAdjust;
    write_frames(dir, "08b_adjust_right_shade", &scene);
    scene.mode = RoomDrawModeSelect;

    select_target(&scene, &state, 2);
    write_frames(dir, "09_select_both_shades", &scene);
    scene.mode = RoomDrawModeAdjust;
    write_frames(dir, "10_adjust_both_shades", &scene);

    select_target(&scene, &state, 5);
    scene.mode = RoomDrawModeSelect;
    write_frames(dir, "11_select_door_low", &scene);

    select_target(&scene, &state, 4);
    write_frames(dir, "12_select_closet_off", &scene);

    state.link = RoomLinkConnecting;
    write_frames(dir, "13_connecting", &scene);

    state.link = RoomLinkOnline;
    scene.mode = RoomDrawModeIdle;
    write_frames(dir, "14_idle", &scene);
    return 0;
}
