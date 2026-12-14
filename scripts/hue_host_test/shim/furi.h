/* Host stand-in for the parts of Furi that hue_client.c uses. Not firmware code. */
#pragma once

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef COUNT_OF
#define COUNT_OF(x) (sizeof(x) / sizeof(x[0]))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef UNUSED
#define UNUSED(x) (void)(x)
#endif

#define furi_crash(msg)                                               \
    do {                                                              \
        fprintf(stderr, "furi_crash: %s at %s:%d\n", (msg), __FILE__, \
                __LINE__);                                            \
        abort();                                                      \
    } while(0)
#define furi_check(x)                    \
    do {                                 \
        if(!(x)) furi_crash("check: " #x); \
    } while(0)
#define furi_assert(x) furi_check(x)

#define FURI_LOG_E(tag, fmt, ...) fprintf(stderr, "[E][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define FURI_LOG_W(tag, fmt, ...) fprintf(stderr, "[W][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define FURI_LOG_I(tag, fmt, ...) fprintf(stderr, "[I][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define FURI_LOG_D(tag, fmt, ...) fprintf(stderr, "[D][%s] " fmt "\n", tag, ##__VA_ARGS__)

typedef struct FuriString FuriString;

FuriString* furi_string_alloc(void);
FuriString* furi_string_alloc_set_str(const char* str);
FuriString* furi_string_alloc_printf(const char* format, ...);
FuriString* furi_string_alloc_vprintf(const char* format, va_list args);
void furi_string_free(FuriString* string);
void furi_string_reset(FuriString* string);
void furi_string_set(FuriString* string, FuriString* source);
void furi_string_set_str(FuriString* string, const char* str);
void furi_string_set_strn(FuriString* string, const char* str, size_t n);
void furi_string_cat_str(FuriString* string, const char* str);
int furi_string_cat_printf(FuriString* string, const char* format, ...);
const char* furi_string_get_cstr(const FuriString* string);
size_t furi_string_size(const FuriString* string);

typedef void* FuriThreadId;
FuriThreadId furi_thread_get_current_id(void);

uint32_t furi_get_tick(void);
uint32_t furi_ms_to_ticks(uint32_t ms);
uint32_t furi_kernel_get_tick_frequency(void);

#define MEMMGR_HEAP_UNKNOWN 0xFFFFFFFF
size_t memmgr_get_free_heap(void);
size_t memmgr_heap_get_thread_memory(FuriThreadId thread_id);
void memmgr_heap_enable_thread_trace(FuriThreadId thread_id);
void memmgr_heap_disable_thread_trace(FuriThreadId thread_id);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

#define FURI_STRING_FAILURE ((size_t)-1)
FuriString* furi_string_alloc_set(const FuriString* source);
void furi_string_printf(FuriString* string, const char* format, ...);
int furi_string_cmp_str(const FuriString* string, const char* str);
size_t furi_string_search(const FuriString* string, const FuriString* needle, size_t start);
void furi_string_set_n(FuriString* string, const FuriString* source, size_t offset, size_t length);
void furi_string_trim(FuriString* string, const char* chars);
bool furi_string_start_with_str(const FuriString* string, const char* start);
void furi_string_push_back(FuriString* string, char c);
