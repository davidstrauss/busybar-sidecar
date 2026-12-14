/*
 * Host stand-ins for Furi, the network record, the DNS glue and the PSA RNG,
 * plus a counting allocator (linked with --wrap) so the test can report how
 * much heap one TLS session takes with the firmware's mbedTLS configuration.
 * Not firmware code.
 */
#include <furi.h>
#include <network/network.h>
#include <mongoose_dns.h>

#include <psa/crypto.h>

#include <stdarg.h>
#include <sys/random.h>
#include <time.h>

#define HOST_HEAP_TOTAL (8UL * 1024UL * 1024UL)
#define HOST_HEAP_MAGIC (0x48554521UL)

typedef struct {
    size_t size;
    size_t magic;
} HostAllocHeader;

static size_t host_heap_in_use;

void* __real_malloc(size_t size);
void* __real_calloc(size_t count, size_t size);
void* __real_realloc(void* ptr, size_t size);
void __real_free(void* ptr);

static HostAllocHeader* host_header(void* ptr) {
    return (HostAllocHeader*)ptr - 1;
}

void* __wrap_malloc(size_t size) {
    HostAllocHeader* header = __real_malloc(sizeof(HostAllocHeader) + size);
    header->size = size;
    header->magic = HOST_HEAP_MAGIC;
    host_heap_in_use += size;
    return header + 1;
}

void* __wrap_calloc(size_t count, size_t size) {
    void* ptr = __wrap_malloc(count * size);
    memset(ptr, 0, count * size);
    return ptr;
}

void __wrap_free(void* ptr) {
    if(ptr == NULL) {
        return;
    }
    HostAllocHeader* header = host_header(ptr);
    if(header->magic != HOST_HEAP_MAGIC) {
        __real_free(ptr);
        return;
    }
    header->magic = 0;
    host_heap_in_use -= header->size;
    __real_free(header);
}

void* __wrap_realloc(void* ptr, size_t size) {
    void* result = __wrap_malloc(size);
    if(ptr != NULL) {
        const size_t old_size = host_header(ptr)->size;
        memcpy(result, ptr, old_size < size ? old_size : size);
        __wrap_free(ptr);
    }
    return result;
}

size_t memmgr_get_free_heap(void) {
    return HOST_HEAP_TOTAL - host_heap_in_use;
}

size_t memmgr_heap_get_thread_memory(FuriThreadId thread_id) {
    UNUSED(thread_id);
    return host_heap_in_use;
}

void memmgr_heap_enable_thread_trace(FuriThreadId thread_id) {
    UNUSED(thread_id);
}

void memmgr_heap_disable_thread_trace(FuriThreadId thread_id) {
    UNUSED(thread_id);
}

FuriThreadId furi_thread_get_current_id(void) {
    return (FuriThreadId)1;
}

uint32_t furi_get_tick(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

uint32_t furi_ms_to_ticks(uint32_t ms) {
    return ms;
}

uint32_t furi_kernel_get_tick_frequency(void) {
    return 1000;
}

void* furi_record_open(const char* name) {
    UNUSED(name);
    return (void*)1;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

void network_init_current_thread(Network* instance) {
    UNUSED(instance);
}

void network_deinit_current_thread(Network* instance) {
    UNUSED(instance);
}

void mongoose_dns_init(struct mg_mgr* mgr) {
    UNUSED(mgr);
}

void mongoose_dns_deinit(struct mg_mgr* mgr) {
    UNUSED(mgr);
}

psa_status_t mbedtls_psa_external_get_random(
    mbedtls_psa_external_random_context_t* context,
    uint8_t* output,
    size_t output_size,
    size_t* output_length) {
    UNUSED(context);
    size_t done = 0;
    while(done < output_size) {
        const ssize_t n = getrandom(output + done, output_size - done, 0);
        if(n <= 0) {
            return PSA_ERROR_INSUFFICIENT_ENTROPY;
        }
        done += (size_t)n;
    }
    *output_length = output_size;
    return PSA_SUCCESS;
}

bool mg_random(void* buf, size_t len) {
    return getrandom(buf, len, 0) == (ssize_t)len;
}

// FuriString

struct FuriString {
    char* data;
    size_t size;
};

static void host_string_assign(FuriString* string, const char* str, size_t n) {
    char* data = malloc(n + 1);
    memcpy(data, str, n);
    data[n] = '\0';
    free(string->data);
    string->data = data;
    string->size = n;
}

FuriString* furi_string_alloc(void) {
    FuriString* string = calloc(1, sizeof(FuriString));
    host_string_assign(string, "", 0);
    return string;
}

FuriString* furi_string_alloc_set_str(const char* str) {
    FuriString* string = furi_string_alloc();
    furi_string_set_str(string, str);
    return string;
}

static void host_string_vcat(FuriString* string, const char* format, va_list args) {
    va_list copy;
    va_copy(copy, args);
    const int n = vsnprintf(NULL, 0, format, copy);
    va_end(copy);

    char* data = malloc(string->size + (size_t)n + 1);
    memcpy(data, string->data, string->size);
    vsnprintf(data + string->size, (size_t)n + 1, format, args);
    free(string->data);
    string->data = data;
    string->size += (size_t)n;
}

FuriString* furi_string_alloc_vprintf(const char* format, va_list args) {
    FuriString* string = furi_string_alloc();
    host_string_vcat(string, format, args);
    return string;
}

FuriString* furi_string_alloc_printf(const char* format, ...) {
    FuriString* string = furi_string_alloc();
    va_list args;
    va_start(args, format);
    host_string_vcat(string, format, args);
    va_end(args);
    return string;
}

int furi_string_cat_printf(FuriString* string, const char* format, ...) {
    va_list args;
    va_start(args, format);
    host_string_vcat(string, format, args);
    va_end(args);
    return 0;
}

void furi_string_free(FuriString* string) {
    free(string->data);
    free(string);
}

void furi_string_reset(FuriString* string) {
    host_string_assign(string, "", 0);
}

void furi_string_set(FuriString* string, FuriString* source) {
    host_string_assign(string, source->data, source->size);
}

void furi_string_set_str(FuriString* string, const char* str) {
    host_string_assign(string, str, strlen(str));
}

void furi_string_set_strn(FuriString* string, const char* str, size_t n) {
    host_string_assign(string, str, n);
}

void furi_string_cat_str(FuriString* string, const char* str) {
    furi_string_cat_printf(string, "%s", str);
}

const char* furi_string_get_cstr(const FuriString* string) {
    return string->data;
}

size_t furi_string_size(const FuriString* string) {
    return string->size;
}

FuriString* furi_string_alloc_set(const FuriString* source) {
    FuriString* string = furi_string_alloc();
    host_string_assign(string, source->data, source->size);
    return string;
}

void furi_string_printf(FuriString* string, const char* format, ...) {
    furi_string_reset(string);
    va_list args;
    va_start(args, format);
    host_string_vcat(string, format, args);
    va_end(args);
}

int furi_string_cmp_str(const FuriString* string, const char* str) {
    return strcmp(string->data, str);
}

size_t furi_string_search(const FuriString* string, const FuriString* needle, size_t start) {
    const char* found = (start <= string->size) ? strstr(string->data + start, needle->data) : NULL;
    return (found != NULL) ? (size_t)(found - string->data) : FURI_STRING_FAILURE;
}

void furi_string_set_n(FuriString* string, const FuriString* source, size_t offset, size_t length) {
    host_string_assign(string, source->data + offset, length);
}

void furi_string_trim(FuriString* string, const char* chars) {
    size_t start = 0;
    size_t end = string->size;
    while((start < end) && (strchr(chars, string->data[start]) != NULL)) {
        ++start;
    }
    while((end > start) && (strchr(chars, string->data[end - 1]) != NULL)) {
        --end;
    }
    host_string_assign(string, string->data + start, end - start);
}

bool furi_string_start_with_str(const FuriString* string, const char* start) {
    return strncmp(string->data, start, strlen(start)) == 0;
}

void furi_string_push_back(FuriString* string, char c) {
    const char text[2] = {c, '\0'};
    furi_string_cat_str(string, text);
}
