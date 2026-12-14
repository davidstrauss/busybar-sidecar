#include "room_draw.h"

#include <string.h>

#define ROOM_DRAW_ICON_W    (9)
#define ROOM_DRAW_ICON_H    (7)
#define ROOM_DRAW_FULL      (255U)
#define ROOM_DRAW_LEVEL_MAX (100U)

// Front layout: a row of 9x7 symbols in 10-pixel slots, a 2-pixel mark under
// the selected one, and a 4-pixel bar across the bottom.
#define FRONT_SLOT      (10)
#define FRONT_GROUP_GAP (4) // extra space between the shades and the lights
#define FRONT_ICON_Y    (1)
#define FRONT_MARK_Y    (9)
#define FRONT_MARK_H    (2)
#define FRONT_BAR_X     (1)
#define FRONT_BAR_W     (70)
#define FRONT_BAR_Y     (12)
#define FRONT_BAR_H     (4)
#define FRONT_END_SIZE  (4) // closed and open symbols at the ends of a shade's bar

// Back layout: the same symbols doubled in 22-pixel slots, a framed bar, and
// a row of small symbols under it; labels take the bottom.
#define BACK_SCALE     (2)
#define BACK_SLOT      (22)
#define BACK_GROUP_GAP (8) // extra space between the shades and the lights
#define BACK_ICON_Y    (4)
#define BACK_MARK_Y    (24) // a colour light's two-part mark, under the frame
#define BACK_BAR_X     (6)
#define BACK_BAR_W     (148)
#define BACK_BAR_Y     (32)
#define BACK_BAR_H     (12)
#define BACK_ROW_Y     (50)
#define BACK_LABELS_Y  (60)

// Brightness of what is not selected, out of 255: readable while choosing,
// nearly gone while adjusting, so the one being set stands alone.
#define DIM_SELECT (110U)
#define DIM_ADJUST (22U)

// Peak brightness of the bar, out of 255: a preview while choosing, full
// while adjusting.
#define BAR_SELECT (90U)
#define BAR_ADJUST (255U)

#define DEFAULT_KELVIN (2700U)

// The brightness of a light's symbol at its lowest level, out of 255: a dim
// light looks dim but stays readable.
#define ICON_LEVEL_FLOOR (120U)

// The two halves of a colour light's mark: brightness, a gap, colour.
#define MARK_LEVEL_W (5)
#define MARK_COLOR_X (6)

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} Rgb;

// What each pixel of a symbol is.
typedef enum {
    MaskNone,
    MaskLine, // outline or the symbol itself
    MaskFill, // a shade's blind
} Mask;

typedef Mask IconMask[ROOM_DRAW_ICON_H][ROOM_DRAW_ICON_W];

// clang-format off
static const char* const room_draw_icon_art[RoomIconCount][ROOM_DRAW_ICON_H] = {
    [RoomIconBed] = {
        "#........",
        "#........",
        "#.##.....",
        "#.#######",
        "#########",
        "#.......#",
        "#.......#",
    },
    [RoomIconCloset] = {
        "...##....",
        "..#..#...",
        ".....#...",
        "....#....",
        "...#.#...",
        ".##...##.",
        "#########",
    },
    [RoomIconDoor] = {
        ".#######.",
        ".#.....#.",
        ".#.....#.",
        ".#...#.#.",
        ".#.....#.",
        ".#.....#.",
        "#########",
    },
    [RoomIconBath] = {
        ".##......",
        "#........",
        "#........",
        "#########",
        "#.......#",
        ".#######.",
        "..#...#..",
    },
    [RoomIconLamp] = {
        "...###...",
        "..#...#..",
        "..#...#..",
        "..#...#..",
        "...###...",
        "...###...",
        "....#....",
    },
};

static const char* const room_draw_arrow_up[] = {
    "..#..",
    ".###.",
    "#####",
};

// Drawn doubled under a shade's bar.
static const char* const room_draw_arrow_up_large[] = {
    "...#...",
    "..###..",
    ".#####.",
    "#######",
};

static const char* const room_draw_square_large[] = {
    "####",
    "####",
    "####",
    "####",
};

// clang-format on

// Colour of a white light, by colour temperature. Blackbody sRGB up to 3500K;
// above that the scale is stretched towards blue, so that cool whites read as
// cool on the LEDs instead of all looking white. 4000K is neutral.
static const struct {
    uint16_t kelvin;
    Rgb rgb;
} room_draw_kelvin_table[] = {
    {1400, {255, 96, 0}},
    {2000, {255, 137, 18}},
    {2200, {255, 147, 44}},
    {2500, {255, 161, 72}},
    {2700, {255, 169, 87}},
    {3000, {255, 180, 107}},
    {3500, {255, 200, 145}},
    {4000, {240, 225, 210}},
    {5000, {190, 210, 255}},
    {6500, {130, 175, 255}},
    {8000, {110, 160, 255}},
    {10000, {96, 150, 255}},
};

static const Rgb room_draw_shade_frame = {150, 168, 196};
static const Rgb room_draw_shade_blind = {88, 136, 255};
static const Rgb room_draw_off = {150, 150, 165};
static const Rgb room_draw_track = {14, 14, 16};
static const Rgb room_draw_fault = {150, 16, 8};

// Helpers

static uint8_t room_draw_scale(uint8_t value, uint32_t factor) {
    return (uint8_t)(((uint32_t)value * factor) / ROOM_DRAW_FULL);
}

static Rgb room_draw_dim(Rgb color, uint32_t factor) {
    return (Rgb){
        room_draw_scale(color.r, factor),
        room_draw_scale(color.g, factor),
        room_draw_scale(color.b, factor),
    };
}

static uint32_t room_draw_lerp(uint32_t from, uint32_t to, uint32_t at, uint32_t span) {
    return (span == 0) ? to : (from + ((to - from) * at) / span);
}

void room_draw_kelvin_rgb(uint32_t kelvin, uint8_t* red, uint8_t* green, uint8_t* blue) {
    const size_t count = sizeof(room_draw_kelvin_table) / sizeof(room_draw_kelvin_table[0]);
    if(kelvin == 0) {
        kelvin = DEFAULT_KELVIN;
    }

    size_t upper = 1;
    while((upper < count - 1) && (room_draw_kelvin_table[upper].kelvin < kelvin)) {
        ++upper;
    }

    const uint32_t k0 = room_draw_kelvin_table[upper - 1].kelvin;
    const uint32_t k1 = room_draw_kelvin_table[upper].kelvin;
    const uint32_t at = (kelvin <= k0) ? 0 : (kelvin >= k1) ? (k1 - k0) : (kelvin - k0);
    const Rgb a = room_draw_kelvin_table[upper - 1].rgb;
    const Rgb b = room_draw_kelvin_table[upper].rgb;

    // Interpolate each channel; the table is not monotonic in every channel.
    *red = (uint8_t)((a.r * (k1 - k0 - at) + b.r * at) / (k1 - k0));
    *green = (uint8_t)((a.g * (k1 - k0 - at) + b.g * at) / (k1 - k0));
    *blue = (uint8_t)((a.b * (k1 - k0 - at) + b.b * at) / (k1 - k0));
}

static Rgb room_draw_kelvin(uint32_t kelvin) {
    Rgb rgb;
    room_draw_kelvin_rgb(kelvin, &rgb.r, &rgb.g, &rgb.b);
    return rgb;
}

// A fully saturated hue.
static Rgb room_draw_hue(uint32_t hue) {
    hue %= ROOM_HUE_COUNT;
    const uint32_t sector = hue / 60U;
    const uint8_t rise = (uint8_t)((hue % 60U) * 255U / 60U);
    const uint8_t fall = (uint8_t)(255U - rise);
    switch(sector) {
    case 0:
        return (Rgb){255, rise, 0};
    case 1:
        return (Rgb){fall, 255, 0};
    case 2:
        return (Rgb){0, 255, rise};
    case 3:
        return (Rgb){0, fall, 255};
    case 4:
        return (Rgb){rise, 0, 255};
    default:
        return (Rgb){255, 0, fall};
    }
}

static Rgb room_draw_color(const RoomColor* color) {
    return color->is_hue ? room_draw_hue(color->hue) : room_draw_kelvin(color->kelvin);
}

static uint8_t room_draw_luma(Rgb color) {
    return (uint8_t)((color.r * 77U + color.g * 150U + color.b * 29U) >> 8);
}

static bool room_draw_icon_is_shade(RoomIcon icon) {
    return (icon == RoomIconShadeLeft) || (icon == RoomIconShadeRight) || (icon == RoomIconShades);
}

// A window with its blind drawn down to the shade's level. The top row is the
// roller, part of the blind, so a fully open shade still shows it; the sides
// and the sill are the frame. Every shade looks the same; the selection mark
// says which ones are in use.
static void room_draw_mask_shade(uint8_t level, IconMask mask) {
    const int bottom = ROOM_DRAW_ICON_H - 1;
    const int right = ROOM_DRAW_ICON_W - 1;
    const int pane_rows = bottom - 1; // between the roller and the sill
    const int blind_rows =
        (int)(((ROOM_DRAW_LEVEL_MAX - level) * (uint32_t)pane_rows + ROOM_DRAW_LEVEL_MAX / 2) /
              ROOM_DRAW_LEVEL_MAX);

    for(int y = 0; y <= bottom; ++y) {
        for(int x = 0; x <= right; ++x) {
            const bool is_roller = (y == 0);
            const bool is_frame = !is_roller && ((y == bottom) || (x == 0) || (x == right));
            const bool is_blind = is_roller || ((y >= 1) && (y < 1 + blind_rows));
            mask[y][x] = is_frame ? MaskLine : is_blind ? MaskFill : MaskNone;
        }
    }
}

static void room_draw_mask_icon(RoomIcon icon, uint8_t level, IconMask mask) {
    if(room_draw_icon_is_shade(icon)) {
        room_draw_mask_shade(level, mask);
    } else {
        for(int y = 0; y < ROOM_DRAW_ICON_H; ++y) {
            for(int x = 0; x < ROOM_DRAW_ICON_W; ++x) {
                const char* const* art = room_draw_icon_art[icon];
                mask[y][x] = ((art[0] != NULL) && (art[y][x] == '#')) ? MaskLine : MaskNone;
            }
        }
    }
}

bool room_draw_target_has_color(const RoomTargetState* target) {
    return !target->is_shade && (target->has_kelvin || target->has_hue);
}

// The colour a target's lights show: the knob's while it is selected.
static RoomColor room_draw_target_color(const RoomDrawScene* scene, size_t index) {
    const RoomTargetState* target = &scene->state->targets[index];
    if(index == scene->selected) {
        return scene->color;
    }
    return (RoomColor){
        .is_hue = target->is_hue,
        .kelvin = target->has_kelvin ? target->kelvin : 0,
        .hue = target->hue,
    };
}

// The colours a target is drawn in: its symbol, and its fill (blind or bar).
static void room_draw_target_colors(
    const RoomDrawScene* scene,
    size_t index,
    uint8_t level,
    Rgb* out_line,
    Rgb* out_fill) {
    const RoomTargetState* target = &scene->state->targets[index];
    if(room_draw_icon_is_shade(scene->config->targets[index].icon) || target->is_shade) {
        *out_line = room_draw_shade_frame;
        *out_fill = room_draw_shade_blind;
    } else {
        // A light's symbol shows its colour, brighter the brighter it is, but
        // never too dim to read.
        const RoomColor color = room_draw_target_color(scene, index);
        const Rgb light = room_draw_color(&color);
        const uint32_t brightness =
            room_draw_lerp(ICON_LEVEL_FLOOR, ROOM_DRAW_FULL, level, ROOM_DRAW_LEVEL_MAX);
        *out_line = (level > 0) ? room_draw_dim(light, brightness) : room_draw_off;
        *out_fill = light;
    }
}

// Symbol slots. A "both shades" target has no symbol of its own when both single
// shades are on screen: selecting it marks the two of them together.

static int room_draw_find_icon(const RoomConfig* config, RoomIcon icon) {
    for(size_t i = 0; i < config->target_count; ++i) {
        if(config->targets[i].icon == icon) {
            return (int)i;
        }
    }
    return -1;
}

static bool room_draw_is_merged(const RoomConfig* config, size_t index) {
    return (config->targets[index].icon == RoomIconShades) &&
           (room_draw_find_icon(config, RoomIconShadeLeft) >= 0) &&
           (room_draw_find_icon(config, RoomIconShadeRight) >= 0);
}

static size_t room_draw_slot_count(const RoomConfig* config) {
    size_t count = 0;
    for(size_t i = 0; i < config->target_count; ++i) {
        count += room_draw_is_merged(config, i) ? 0 : 1;
    }
    return count;
}

// Slot of a target, or -1 if it has no symbol of its own.
static int room_draw_slot(const RoomConfig* config, size_t index) {
    if(room_draw_is_merged(config, index)) {
        return -1;
    }
    int slot = 0;
    for(size_t i = 0; i < index; ++i) {
        slot += room_draw_is_merged(config, i) ? 0 : 1;
    }
    return slot;
}

// Whether a target's symbol shows the selection.
static bool room_draw_is_marked(const RoomDrawScene* scene, size_t index) {
    const RoomConfig* config = scene->config;
    if(index == scene->selected) {
        return true;
    }
    const RoomIcon icon = config->targets[index].icon;
    return room_draw_is_merged(config, scene->selected) &&
           ((icon == RoomIconShadeLeft) || (icon == RoomIconShadeRight));
}

// Left and right slots that the selection spans; false if it spans none.
static bool room_draw_marked_span(const RoomDrawScene* scene, int* first, int* last) {
    const RoomConfig* config = scene->config;
    *first = INT32_MAX;
    *last = -1;
    for(size_t i = 0; i < config->target_count; ++i) {
        const int slot = room_draw_slot(config, i);
        if((slot >= 0) && room_draw_is_marked(scene, i)) {
            *first = MIN(*first, slot);
            *last = MAX(*last, slot);
        }
    }
    return *last >= 0;
}

// The selection is a colour light: its mark is in two halves.
static bool room_draw_is_split(const RoomDrawScene* scene) {
    return !room_draw_is_merged(scene->config, scene->selected) &&
           room_draw_target_has_color(&scene->state->targets[scene->selected]);
}

// Where a colour sits on the knob's scale, 0..span.
static uint32_t room_draw_color_position(const RoomDrawScene* scene, uint32_t span) {
    const RoomColor* color = &scene->color;
    if(color->is_hue) {
        return (color->hue % ROOM_HUE_COUNT) * span / (ROOM_HUE_COUNT - 1U);
    }
    const uint32_t low = scene->kelvin_min;
    const uint32_t high = MAX(scene->kelvin_max, low + 1U);
    const uint32_t kelvin = CLAMP((uint32_t)color->kelvin, high, low);
    return (kelvin - low) * span / (high - low);
}

// The colour at a point of the knob's scale, in the selection's current kind.
static Rgb room_draw_scale_color(const RoomDrawScene* scene, uint32_t at, uint32_t span) {
    span = MAX(span, 1U);
    if(scene->color.is_hue) {
        return room_draw_hue(at * (ROOM_HUE_COUNT - 1U) / span);
    }
    return room_draw_kelvin(room_draw_lerp(scene->kelvin_min, scene->kelvin_max, at, span));
}

static uint8_t room_draw_target_level(const RoomDrawScene* scene, size_t index) {
    return (index == scene->selected) ? scene->level : scene->state->targets[index].level;
}

// Front display

static void front_put(uint8_t* pixels, int x, int y, Rgb color) {
    if((x >= 0) && (y >= 0) && (x < (int)ROOM_DRAW_FRONT_W) && (y < (int)ROOM_DRAW_FRONT_H)) {
        uint8_t* pixel =
            &pixels[((size_t)y * ROOM_DRAW_FRONT_W + (size_t)x) * ROOM_DRAW_FRONT_BPP];
        pixel[0] = color.b;
        pixel[1] = color.g;
        pixel[2] = color.r;
    }
}

static void front_art(
    uint8_t* pixels,
    int x,
    int y,
    const char* const* art,
    size_t rows,
    Rgb color,
    bool is_flipped) {
    for(size_t row = 0; row < rows; ++row) {
        const char* line = art[is_flipped ? (rows - 1 - row) : row];
        for(size_t column = 0; line[column] != '\0'; ++column) {
            if(line[column] == '#') {
                front_put(pixels, x + (int)column, y + (int)row, color);
            }
        }
    }
}

// X offset of a slot from the left of the strip; slot == slot count gives the strip's width.
// The shades and the lights are set apart by an extra gap.
static int room_draw_slot_x(const RoomConfig* config, int slot, int slot_width, int gap) {
    int x = 0;
    int index = 0;
    bool was_shade = false;
    for(size_t i = 0; i < config->target_count; ++i) {
        if(room_draw_is_merged(config, i)) {
            continue;
        }
        const bool is_shade = room_draw_icon_is_shade(config->targets[i].icon);
        if((index > 0) && (is_shade != was_shade)) {
            x += gap;
        }
        if(index == slot) {
            return x;
        }
        x += slot_width;
        was_shade = is_shade;
        ++index;
    }
    return x;
}

static int room_draw_strip_left(const RoomConfig* config, int slot_width, int gap, int width) {
    const int count = (int)room_draw_slot_count(config);
    return (width - room_draw_slot_x(config, count, slot_width, gap)) / 2;
}

// A colour light's mark: a brightness half that ramps up in the light's colour,
// and a colour half in red, green and blue. The selected half is lit.
static void front_draw_split_mark(const RoomDrawScene* scene, uint8_t* pixels, int x0) {
    const bool is_adjusting = (scene->mode == RoomDrawModeAdjust);
    const uint32_t on = is_adjusting ? ROOM_DRAW_FULL : (ROOM_DRAW_FULL / 2U);
    const uint32_t off = is_adjusting ? (ROOM_DRAW_FULL / 8U) : (ROOM_DRAW_FULL / 5U);
    const uint32_t level_brightness = scene->is_color_part ? off : on;
    const uint32_t color_brightness = scene->is_color_part ? on : off;

    const Rgb light = room_draw_color(&scene->color);
    static const Rgb rgb[] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}};
    for(int y = FRONT_MARK_Y; y < FRONT_MARK_Y + FRONT_MARK_H; ++y) {
        for(int x = 0; x < MARK_LEVEL_W; ++x) {
            const uint32_t ramp = room_draw_lerp(
                ROOM_DRAW_FULL / 6U, ROOM_DRAW_FULL, (uint32_t)x, (uint32_t)(MARK_LEVEL_W - 1));
            front_put(
                pixels, x0 + x, y, room_draw_dim(room_draw_dim(light, ramp), level_brightness));
        }
        for(size_t i = 0; i < COUNT_OF(rgb); ++i) {
            front_put(
                pixels, x0 + MARK_COLOR_X + (int)i, y, room_draw_dim(rgb[i], color_brightness));
        }
    }
}

static void front_draw_icons(const RoomDrawScene* scene, uint8_t* pixels) {
    const RoomConfig* config = scene->config;
    const int left = room_draw_strip_left(config, FRONT_SLOT, FRONT_GROUP_GAP, ROOM_DRAW_FRONT_W);

    for(size_t i = 0; i < config->target_count; ++i) {
        const int slot = room_draw_slot(config, i);
        if(slot < 0) {
            continue;
        }
        const uint8_t level = room_draw_target_level(scene, i);
        const bool is_selected = room_draw_is_marked(scene, i);
        const uint32_t brightness = is_selected                         ? ROOM_DRAW_FULL :
                                    (scene->mode == RoomDrawModeAdjust) ? DIM_ADJUST :
                                                                          DIM_SELECT;
        Rgb line;
        Rgb fill;
        room_draw_target_colors(scene, i, level, &line, &fill);
        line = room_draw_dim(line, brightness);
        fill = room_draw_dim(fill, brightness);

        IconMask mask;
        room_draw_mask_icon(config->targets[i].icon, level, mask);
        const int x0 = left + room_draw_slot_x(config, slot, FRONT_SLOT, FRONT_GROUP_GAP) +
                       (FRONT_SLOT - ROOM_DRAW_ICON_W + 1) / 2;
        for(int y = 0; y < ROOM_DRAW_ICON_H; ++y) {
            for(int x = 0; x < ROOM_DRAW_ICON_W; ++x) {
                if(mask[y][x] != MaskNone) {
                    front_put(
                        pixels, x0 + x, FRONT_ICON_Y + y, (mask[y][x] == MaskFill) ? fill : line);
                }
            }
        }
    }

    // One mark under the selection, across both shades when it is both.
    int first = 0;
    int last = 0;
    if(room_draw_is_split(scene) && room_draw_marked_span(scene, &first, &last)) {
        front_draw_split_mark(
            scene,
            pixels,
            left + room_draw_slot_x(config, first, FRONT_SLOT, FRONT_GROUP_GAP) +
                (FRONT_SLOT - ROOM_DRAW_ICON_W + 1) / 2);
    } else if(room_draw_marked_span(scene, &first, &last)) {
        // Choosing: a quiet mark. Adjusting: the full colour of what is set.
        const size_t selected = scene->selected;
        Rgb line;
        Rgb fill;
        room_draw_target_colors(
            scene, selected, room_draw_target_level(scene, selected), &line, &fill);
        const Rgb mark =
            (scene->mode == RoomDrawModeAdjust) ? fill : room_draw_dim(line, ROOM_DRAW_FULL / 2);
        const int offset = (FRONT_SLOT - ROOM_DRAW_ICON_W + 1) / 2;
        const int x_start =
            left + room_draw_slot_x(config, first, FRONT_SLOT, FRONT_GROUP_GAP) + offset + 1;
        const int x_end = left + room_draw_slot_x(config, last, FRONT_SLOT, FRONT_GROUP_GAP) +
                          offset + ROOM_DRAW_ICON_W - 1;
        for(int y = FRONT_MARK_Y; y < FRONT_MARK_Y + FRONT_MARK_H; ++y) {
            for(int x = x_start; x < x_end; ++x) {
                front_put(pixels, x, y, mark);
            }
        }
    }
}

// A dot that runs along the bar while connecting.
static void front_draw_connecting(const RoomDrawScene* scene, uint8_t* pixels) {
    const int tail = 8;
    const int head = (int)((scene->frame * 3U) % (FRONT_BAR_W + tail));
    for(int i = 0; i < tail; ++i) {
        const Rgb color =
            room_draw_dim((Rgb){200, 200, 210}, (uint32_t)(ROOM_DRAW_FULL * (tail - i) / tail));
        for(int y = 1; y < FRONT_BAR_H - 1; ++y) {
            front_put(pixels, FRONT_BAR_X + head - i, FRONT_BAR_Y + y, color);
        }
    }
}

static void front_draw_fault(const RoomDrawScene* scene, uint8_t* pixels) {
    const bool is_lit = (scene->state->link != RoomLinkUnpaired) ||
                        ((scene->frame / 5U) % 2U == 0);
    for(int x = 0; is_lit && (x < FRONT_BAR_W); x += 4) {
        for(int y = 1; y < FRONT_BAR_H - 1; ++y) {
            front_put(pixels, FRONT_BAR_X + x, FRONT_BAR_Y + y, room_draw_fault);
            front_put(pixels, FRONT_BAR_X + x + 1, FRONT_BAR_Y + y, room_draw_fault);
        }
    }
}

// The colour knob's scale: whites from warm to cool, or the spectrum, faint,
// with the current colour lit where it sits.
static void front_draw_color_scale(const RoomDrawScene* scene, uint8_t* pixels) {
    const bool is_adjusting = (scene->mode == RoomDrawModeAdjust);
    const uint32_t span = FRONT_BAR_W - 1;
    const int at = (int)room_draw_color_position(scene, span);
    const uint32_t faint = is_adjusting ? (ROOM_DRAW_FULL * 2U / 5U) : (ROOM_DRAW_FULL / 8U);
    const uint32_t here = is_adjusting ? ROOM_DRAW_FULL : BAR_SELECT;

    for(int x = 0; x < FRONT_BAR_W; ++x) {
        const Rgb color = room_draw_scale_color(scene, (uint32_t)x, span);
        const bool is_here = (x >= at - 1) && (x <= at + 1);
        for(int y = 0; y < FRONT_BAR_H; ++y) {
            front_put(
                pixels,
                FRONT_BAR_X + x,
                FRONT_BAR_Y + y,
                room_draw_dim(color, is_here ? here : faint));
        }
    }
}

static bool room_draw_is_shade_selected(const RoomDrawScene* scene) {
    return scene->state->targets[scene->selected].is_shade ||
           room_draw_icon_is_shade(scene->config->targets[scene->selected].icon);
}

// The end of a shade's bar: closed is a filled window, open a hollow one; both
// have the roller, part of the blind, along the top.
static void front_draw_shade_end(uint8_t* pixels, int x0, bool is_open, uint32_t brightness) {
    const Rgb frame = room_draw_dim(room_draw_shade_frame, brightness);
    const Rgb blind = room_draw_dim(room_draw_shade_blind, brightness);
    for(int y = 0; y < FRONT_END_SIZE; ++y) {
        for(int x = 0; x < FRONT_END_SIZE; ++x) {
            const bool is_roller = (y == 0);
            const bool is_edge =
                !is_roller && ((x == 0) || (x == FRONT_END_SIZE - 1) || (y == FRONT_END_SIZE - 1));
            const bool is_blind = is_roller || (!is_edge && !is_open);
            if(is_edge || is_blind) {
                front_put(pixels, x0 + x, FRONT_BAR_Y + y, is_blind ? blind : frame);
            }
        }
    }
}

static void front_draw_bar(const RoomDrawScene* scene, uint8_t* pixels) {
    const RoomTargetState* target = &scene->state->targets[scene->selected];
    const uint8_t level = scene->level;
    const bool is_adjusting = (scene->mode == RoomDrawModeAdjust);

    for(int x = 0; x < FRONT_BAR_W; ++x) {
        for(int y = 0; y < FRONT_BAR_H; ++y) {
            front_put(pixels, FRONT_BAR_X + x, FRONT_BAR_Y + y, room_draw_track);
        }
    }

    if(scene->state->link == RoomLinkConnecting) {
        front_draw_connecting(scene, pixels);
        return;
    }
    if(scene->state->link != RoomLinkOnline) {
        front_draw_fault(scene, pixels);
        return;
    }
    if(!target->is_known) {
        return;
    }

    if(scene->is_color_part) {
        front_draw_color_scale(scene, pixels);
        return;
    }

    Rgb line;
    Rgb fill;
    room_draw_target_colors(scene, scene->selected, level, &line, &fill);

    // A shade's bar runs from closed, on the left, to open, on the right, with
    // a small symbol for each at its ends.
    int bar_x = FRONT_BAR_X;
    int bar_w = FRONT_BAR_W;
    if(room_draw_is_shade_selected(scene)) {
        const uint32_t end_brightness = is_adjusting ? ROOM_DRAW_FULL : (ROOM_DRAW_FULL / 2U);
        bar_x += FRONT_END_SIZE + 1;
        bar_w -= 2 * (FRONT_END_SIZE + 1);
        for(int x = 0; x < FRONT_END_SIZE + 1; ++x) {
            for(int y = 0; y < FRONT_BAR_H; ++y) {
                front_put(pixels, FRONT_BAR_X + x, FRONT_BAR_Y + y, (Rgb){0, 0, 0});
                front_put(
                    pixels, FRONT_BAR_X + FRONT_BAR_W - 1 - x, FRONT_BAR_Y + y, (Rgb){0, 0, 0});
            }
        }
        front_draw_shade_end(pixels, FRONT_BAR_X, false, end_brightness);
        front_draw_shade_end(
            pixels, FRONT_BAR_X + FRONT_BAR_W - FRONT_END_SIZE, true, end_brightness);
    }

    // Brighter towards the end of the fill, which is where the knob acts.
    const int width =
        (level == 0) ? 0 : MAX(1, (int)((level * (uint32_t)bar_w + 50U) / ROOM_DRAW_LEVEL_MAX));
    const uint32_t peak = is_adjusting ? BAR_ADJUST : BAR_SELECT;
    for(int x = 0; x < width; ++x) {
        const uint32_t brightness =
            room_draw_lerp(peak / 3U, peak, (uint32_t)x, (uint32_t)MAX(width - 1, 1));
        for(int y = 0; y < FRONT_BAR_H; ++y) {
            front_put(pixels, bar_x + x, FRONT_BAR_Y + y, room_draw_dim(fill, brightness));
        }
    }
    if(is_adjusting && (width > 0)) {
        for(int y = 0; y < FRONT_BAR_H; ++y) {
            front_put(pixels, bar_x + width - 1, FRONT_BAR_Y + y, (Rgb){255, 255, 255});
        }
    }

    // A moving shade blinks an arrow at the end of the bar.
    const bool is_blink_on = (scene->frame % ROOM_DRAW_FPS) < (ROOM_DRAW_FPS * 6U / 10U);
    if((target->motion != RoomMotionStill) && is_blink_on) {
        front_art(
            pixels,
            bar_x + bar_w - 5,
            FRONT_BAR_Y + 1,
            room_draw_arrow_up,
            3,
            (Rgb){255, 255, 255},
            target->motion == RoomMotionDown);
    }
}

void room_draw_front(const RoomDrawScene* scene, uint8_t* pixels) {
    memset(pixels, 0, ROOM_DRAW_FRONT_W * ROOM_DRAW_FRONT_H * ROOM_DRAW_FRONT_BPP);

    // The screensaver is the time alone, drawn by a label.
    if(scene->mode != RoomDrawModeIdle) {
        front_draw_icons(scene, pixels);
        front_draw_bar(scene, pixels);
    }
}

// Back display

static void back_put(uint8_t* pixels, int x, int y, uint8_t value) {
    if((x >= 0) && (y >= 0) && (x < (int)ROOM_DRAW_BACK_W) && (y < BACK_LABELS_Y)) {
        uint8_t* pixel = &pixels[(size_t)y * ROOM_DRAW_BACK_W + (size_t)x];
        *pixel = MAX(*pixel, value);
    }
}

static void back_fill(uint8_t* pixels, int x, int y, int width, int height, uint8_t value) {
    for(int row = 0; row < height; ++row) {
        for(int column = 0; column < width; ++column) {
            back_put(pixels, x + column, y + row, value);
        }
    }
}

// A one-pixel frame with its corners cut.
static void back_frame(uint8_t* pixels, int x, int y, int width, int height, uint8_t value) {
    for(int column = 1; column < width - 1; ++column) {
        back_put(pixels, x + column, y, value);
        back_put(pixels, x + column, y + height - 1, value);
    }
    for(int row = 1; row < height - 1; ++row) {
        back_put(pixels, x, y + row, value);
        back_put(pixels, x + width - 1, y + row, value);
    }
}

static void back_art_doubled(
    uint8_t* pixels,
    int x,
    int y,
    const char* const* art,
    size_t rows,
    uint8_t value,
    bool is_flipped) {
    for(size_t row = 0; row < rows; ++row) {
        const char* line = art[is_flipped ? (rows - 1 - row) : row];
        for(size_t column = 0; line[column] != '\0'; ++column) {
            if(line[column] == '#') {
                back_fill(
                    pixels,
                    x + (int)column * BACK_SCALE,
                    y + (int)row * BACK_SCALE,
                    BACK_SCALE,
                    BACK_SCALE,
                    value);
            }
        }
    }
}

// A colour light's mark under its frame: a brightness half that ramps up, and
// a dotted colour half. The selected half is lit.
static void back_draw_split_mark(const RoomDrawScene* scene, uint8_t* pixels, int x0) {
    const bool is_adjusting = (scene->mode == RoomDrawModeAdjust);
    const uint32_t on = is_adjusting ? ROOM_DRAW_FULL : (ROOM_DRAW_FULL * 4U / 5U);
    const uint32_t off = ROOM_DRAW_FULL / 4U;
    const uint32_t level_brightness = scene->is_color_part ? off : on;
    const uint32_t color_brightness = scene->is_color_part ? on : off;
    const int level_w = MARK_LEVEL_W * BACK_SCALE;

    for(int x = 0; x < level_w; ++x) {
        const uint32_t ramp =
            room_draw_lerp(60U, ROOM_DRAW_FULL, (uint32_t)x, (uint32_t)(level_w - 1));
        back_fill(
            pixels, x0 + x, BACK_MARK_Y, 1, 2, room_draw_scale((uint8_t)ramp, level_brightness));
    }
    for(int i = 0; i < 3; ++i) {
        back_fill(
            pixels,
            x0 + MARK_COLOR_X * BACK_SCALE + i * 2,
            BACK_MARK_Y,
            1,
            2,
            room_draw_scale(255, color_brightness));
    }
}

static void back_draw_icons(const RoomDrawScene* scene, uint8_t* pixels) {
    const RoomConfig* config = scene->config;
    const int left = room_draw_strip_left(config, BACK_SLOT, BACK_GROUP_GAP, ROOM_DRAW_BACK_W);
    const int icon_w = ROOM_DRAW_ICON_W * BACK_SCALE;
    const int icon_h = ROOM_DRAW_ICON_H * BACK_SCALE;
    const bool is_idle = (scene->mode == RoomDrawModeIdle);

    for(size_t i = 0; i < config->target_count; ++i) {
        const int slot = room_draw_slot(config, i);
        if(slot < 0) {
            continue;
        }
        const RoomTargetState* target = &scene->state->targets[i];
        const uint8_t level = room_draw_target_level(scene, i);
        const bool is_selected = !is_idle && room_draw_is_marked(scene, i);
        const bool is_on = target->is_shade || (level > 0);
        uint32_t brightness = is_selected                         ? ROOM_DRAW_FULL :
                              (scene->mode == RoomDrawModeAdjust) ? DIM_ADJUST + 24U :
                                                                    DIM_SELECT + 40U;
        if(is_idle) {
            brightness = is_on ? (ROOM_DRAW_FULL / 2U) : (ROOM_DRAW_FULL * 2U / 5U);
        }

        // Greyscale: a light that is off is drawn darker than one that is on.
        Rgb line_rgb;
        Rgb fill_rgb;
        room_draw_target_colors(scene, i, level, &line_rgb, &fill_rgb);
        // Greyscale: a light's symbol is brighter the brighter the light.
        const uint8_t on_value =
            target->is_shade ? 255 :
                               (uint8_t)room_draw_lerp(
                                   190, 255, MIN(level, ROOM_DRAW_LEVEL_MAX), ROOM_DRAW_LEVEL_MAX);
        const uint8_t line = room_draw_scale(is_on ? on_value : 150, brightness);
        const uint8_t fill =
            room_draw_scale(room_draw_luma(fill_rgb) > 160 ? 190 : 150, brightness);

        IconMask mask;
        room_draw_mask_icon(config->targets[i].icon, level, mask);
        const int x0 = left + room_draw_slot_x(config, slot, BACK_SLOT, BACK_GROUP_GAP) +
                       (BACK_SLOT - icon_w) / 2;
        for(int y = 0; y < ROOM_DRAW_ICON_H; ++y) {
            for(int x = 0; x < ROOM_DRAW_ICON_W; ++x) {
                if(mask[y][x] != MaskNone) {
                    back_fill(
                        pixels,
                        x0 + x * BACK_SCALE,
                        BACK_ICON_Y + y * BACK_SCALE,
                        BACK_SCALE,
                        BACK_SCALE,
                        (mask[y][x] == MaskFill) ? fill : line);
                }
            }
        }
    }

    // One frame around the selection, around both shades when it is both.
    int first = 0;
    int last = 0;
    if(!is_idle && room_draw_is_split(scene) && room_draw_marked_span(scene, &first, &last)) {
        back_draw_split_mark(
            scene,
            pixels,
            left + room_draw_slot_x(config, first, BACK_SLOT, BACK_GROUP_GAP) +
                (BACK_SLOT - icon_w) / 2);
    }
    if(!is_idle && room_draw_marked_span(scene, &first, &last)) {
        const bool is_adjusting = (scene->mode == RoomDrawModeAdjust);
        const uint8_t frame = is_adjusting ? 255 : 120;
        const int x0 = left + room_draw_slot_x(config, first, BACK_SLOT, BACK_GROUP_GAP) +
                       (BACK_SLOT - icon_w) / 2;
        const int width = room_draw_slot_x(config, last, BACK_SLOT, BACK_GROUP_GAP) -
                          room_draw_slot_x(config, first, BACK_SLOT, BACK_GROUP_GAP) + icon_w + 6;
        back_frame(pixels, x0 - 3, BACK_ICON_Y - 3, width, icon_h + 6, frame);
        if(is_adjusting) {
            // A second frame: this one is being set, not just chosen.
            back_frame(pixels, x0 - 2, BACK_ICON_Y - 2, width - 2, icon_h + 4, frame);
        }
    }
}

// The end of a shade's bar: the shade symbol, closed or open.
static void back_draw_shade_end(uint8_t* pixels, int x0, bool is_open, bool is_adjusting) {
    IconMask mask;
    room_draw_mask_shade(is_open ? ROOM_DRAW_LEVEL_MAX : 0, mask);
    const int y0 = BACK_BAR_Y + (BACK_BAR_H - ROOM_DRAW_ICON_H) / 2;
    for(int y = 0; y < ROOM_DRAW_ICON_H; ++y) {
        for(int x = 0; x < ROOM_DRAW_ICON_W; ++x) {
            if(mask[y][x] != MaskNone) {
                const uint8_t value = (mask[y][x] == MaskFill) ? (is_adjusting ? 150 : 110) :
                                                                 (is_adjusting ? 255 : 190);
                back_put(pixels, x0 + x, y0 + y, value);
            }
        }
    }
}

static void back_draw_bar(const RoomDrawScene* scene, uint8_t* pixels) {
    const RoomTargetState* target = &scene->state->targets[scene->selected];
    const bool is_adjusting = (scene->mode == RoomDrawModeAdjust);

    // A shade's bar runs from closed, on the left, to open, on the right, with
    // the shade symbol for each at its ends.
    const bool has_ends = room_draw_is_shade_selected(scene) &&
                          (scene->state->link == RoomLinkOnline) && target->is_known;
    const int end_w = has_ends ? (ROOM_DRAW_ICON_W + 4) : 0;
    const int bar_x = BACK_BAR_X - (has_ends ? 2 : 0) + end_w;
    const int bar_w = BACK_BAR_W + (has_ends ? 4 : 0) - 2 * end_w;
    const int inner_x = bar_x + 2;
    const int inner_y = BACK_BAR_Y + 2;
    const int inner_w = bar_w - 4;
    const int inner_h = BACK_BAR_H - 4;

    back_frame(pixels, bar_x, BACK_BAR_Y, bar_w, BACK_BAR_H, is_adjusting ? 200 : 90);
    if(has_ends) {
        back_draw_shade_end(pixels, BACK_BAR_X - 2, false, is_adjusting);
        back_draw_shade_end(
            pixels, BACK_BAR_X + BACK_BAR_W + 2 - ROOM_DRAW_ICON_W, true, is_adjusting);
    }

    if(scene->state->link == RoomLinkConnecting) {
        const int tail = 24;
        const int head = (int)((scene->frame * 8U) % (uint32_t)(inner_w + tail));
        for(int i = 0; i < tail; ++i) {
            back_fill(
                pixels,
                inner_x + head - i,
                inner_y + 2,
                1,
                inner_h - 4,
                (uint8_t)(220 * (tail - i) / tail));
        }
        return;
    }
    if(scene->state->link != RoomLinkOnline) {
        const bool is_lit = (scene->state->link != RoomLinkUnpaired) ||
                            ((scene->frame / 5U) % 2U == 0);
        for(int x = 0; is_lit && (x < inner_w); x += 8) {
            back_fill(pixels, inner_x + x, inner_y + 2, 4, inner_h - 4, 110);
        }
        return;
    }
    if(!target->is_known) {
        return;
    }

    if(scene->is_color_part) {
        // The colour knob's scale, faint, with the current colour where it sits.
        const uint32_t span = (uint32_t)inner_w - 1U;
        const int at = (int)room_draw_color_position(scene, span);
        for(int x = 0; x < inner_w; ++x) {
            const uint8_t faint = scene->color.is_hue ?
                                      (uint8_t)((x / 6) % 2 ? 50 : 80) :
                                      (uint8_t)room_draw_lerp(40, 110, (uint32_t)x, span);
            back_fill(pixels, inner_x + x, inner_y + 2, 1, inner_h - 4, faint);
        }
        back_fill(pixels, inner_x + at - 1, inner_y, 3, inner_h, 255);
        return;
    }

    const int width =
        (scene->level == 0) ?
            0 :
            MAX(1, (int)((scene->level * (uint32_t)inner_w + 50U) / ROOM_DRAW_LEVEL_MAX));
    for(int x = 0; x < width; ++x) {
        const uint8_t value = (uint8_t)room_draw_lerp(
            90, is_adjusting ? 255 : 210, (uint32_t)x, (uint32_t)MAX(width - 1, 1));
        back_fill(pixels, inner_x + x, inner_y, 1, inner_h, value);
    }
}

// Under the bar: a shade's movement.
static void back_draw_row(const RoomDrawScene* scene, uint8_t* pixels) {
    const RoomTargetState* target = &scene->state->targets[scene->selected];
    const int middle = (int)ROOM_DRAW_BACK_W / 2;

    if((scene->state->link != RoomLinkOnline) || !target->is_known) {
        return;
    }

    if(target->is_shade) {
        // Down, stop, up: the big button's steps, the current one lit.
        const uint8_t down = (target->motion == RoomMotionDown) ? 255 : 80;
        const uint8_t still = (target->motion == RoomMotionStill) ? 255 : 80;
        const uint8_t up = (target->motion == RoomMotionUp) ? 255 : 80;
        back_art_doubled(pixels, middle - 38, BACK_ROW_Y, room_draw_arrow_up_large, 4, down, true);
        back_art_doubled(pixels, middle - 4, BACK_ROW_Y, room_draw_square_large, 4, still, false);
        back_art_doubled(pixels, middle + 24, BACK_ROW_Y, room_draw_arrow_up_large, 4, up, false);
    }
}

void room_draw_back(const RoomDrawScene* scene, uint8_t* pixels) {
    memset(pixels, 0, ROOM_DRAW_BACK_W * ROOM_DRAW_BACK_H * ROOM_DRAW_BACK_BPP);

    back_draw_icons(scene, pixels);
    if(scene->mode != RoomDrawModeIdle) {
        back_draw_bar(scene, pixels);
        back_draw_row(scene, pixels);
    }
}
