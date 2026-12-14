// Just enough of furi.h for room_draw.c on the host.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct FuriString FuriString;

#define MAX(a, b)              ((a) > (b) ? (a) : (b))
#define MIN(a, b)              ((a) < (b) ? (a) : (b))
#define CLAMP(x, upper, lower) (MIN(upper, MAX(x, lower)))
#define COUNT_OF(x)            (sizeof(x) / sizeof(x[0]))
