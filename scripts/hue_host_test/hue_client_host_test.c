/*
 * Runs the firmware's hue_client.c on the host against hue_test_server.py.
 * hue_root_ca_pem comes from a generated file holding the test root, so the
 * real Signify roots are not used here. Not firmware code.
 *
 * Usage: hue_client_host_test <good_port> <foreign_root_port> <tls12_port>
 */
#include "hue_client.h"

#define TEST_HOST            "127.0.0.1"
#define TEST_BRIDGE_ID       "001788fffe123456"
#define TEST_OTHER_BRIDGE_ID "001788fffe654321"
#define TEST_APP_KEY         "testkey-0123456789abcdefghijklmnopqrstuv"
#define TEST_STREAM_MS       (3500UL)
#define TEST_STREAM_EVENTS   (3)

typedef struct {
    size_t data_lines;
    char line[4096];
    size_t line_len;
} TestStream;

static int test_failures;

static void test_report(const char* name, bool is_passed, HueClient* client, const char* detail) {
    const HueClientHeapStats* stats = hue_client_get_heap_stats(client);
    printf(
        "%s %-44s heap peak %6zu B  %s\n",
        is_passed ? "PASS" : "FAIL",
        name,
        stats->thread_peak,
        detail);
    if(!is_passed) {
        ++test_failures;
    }
}

static HueClientStatus test_request(
    HueClient* client,
    const char* port_host,
    const char* bridge_id,
    const char* method,
    const char* path,
    const char* body,
    int* out_http_status,
    FuriString* out_body,
    FuriString* out_error) {
    const HueClientRequest request = {
        .host = port_host,
        .bridge_id = bridge_id,
        .app_key = TEST_APP_KEY,
        .method = method,
        .path = path,
        .body = body,
    };
    return hue_client_request(client, &request, out_http_status, out_body, out_error);
}

static void test_stream_callback(const char* data, size_t data_size, void* context) {
    TestStream* stream = context;
    for(size_t i = 0; i < data_size; ++i) {
        if(data[i] == '\n') {
            stream->line[stream->line_len] = '\0';
            if(strncmp(stream->line, "data:", 5) == 0) {
                ++stream->data_lines;
            }
            stream->line_len = 0;
        } else if(stream->line_len + 1 < sizeof(stream->line)) {
            stream->line[stream->line_len++] = data[i];
        }
    }
}

int main(int argc, char** argv) {
    if(argc != 4) {
        fprintf(stderr, "usage: %s <good_port> <foreign_root_port> <tls12_port>\n", argv[0]);
        return 2;
    }

    char good[32];
    char foreign[32];
    char tls12[32];
    snprintf(good, sizeof(good), TEST_HOST ":%s", argv[1]);
    snprintf(foreign, sizeof(foreign), TEST_HOST ":%s", argv[2]);
    snprintf(tls12, sizeof(tls12), TEST_HOST ":%s", argv[3]);

    HueClient* client = hue_client_alloc();
    FuriString* body = furi_string_alloc();
    FuriString* error = furi_string_alloc();
    int http_status = 0;
    HueClientStatus status;

    status = test_request(
        client, good, NULL, "GET", "/api/0/config", NULL, &http_status, body, error);
    test_report(
        "chain-only GET /api/0/config",
        status == HueClientStatusOk && http_status == 200 &&
            strstr(furi_string_get_cstr(body), "001788FFFE123456") != NULL,
        client,
        furi_string_get_cstr(error));

    status = test_request(
        client,
        good,
        TEST_BRIDGE_ID,
        "POST",
        "/api",
        "{\"devicetype\":\"busybar#sidecar\",\"generateclientkey\":true}",
        &http_status,
        body,
        error);
    test_report(
        "CN-pinned POST /api (pairing)",
        status == HueClientStatusOk && strstr(furi_string_get_cstr(body), "username") != NULL,
        client,
        furi_string_get_cstr(error));

    status = test_request(
        client,
        good,
        TEST_BRIDGE_ID,
        "PUT",
        "/clip/v2/resource/light/3f0c5f5e-1111-4222-8333-944445555666",
        "{\"on\":{\"on\":true}}",
        &http_status,
        body,
        error);
    test_report(
        "CN-pinned PUT light with app key",
        status == HueClientStatusOk && http_status == 200,
        client,
        furi_string_get_cstr(error));

    status = test_request(
        client,
        good,
        TEST_OTHER_BRIDGE_ID,
        "GET",
        "/clip/v2/resource/light",
        NULL,
        &http_status,
        body,
        error);
    test_report(
        "rejects a different bridge id (CN mismatch)",
        status == HueClientStatusErrorConnection &&
            strstr(furi_string_get_cstr(error), "CN is not the bridge id") != NULL,
        client,
        furi_string_get_cstr(error));

    status = test_request(
        client, foreign, NULL, "GET", "/api/0/config", NULL, &http_status, body, error);
    test_report(
        "rejects a cert from another root",
        status == HueClientStatusErrorConnection &&
            strstr(furi_string_get_cstr(error), "not signed by a Hue root CA") != NULL,
        client,
        furi_string_get_cstr(error));

    status = test_request(
        client,
        tls12,
        TEST_BRIDGE_ID,
        "GET",
        "/clip/v2/resource/scene",
        NULL,
        &http_status,
        body,
        error);
    test_report(
        "TLS 1.2-only server, CN pinned",
        status == HueClientStatusOk && http_status == 200,
        client,
        furi_string_get_cstr(error));

    status = test_request(
        client, good, TEST_BRIDGE_ID, "GET", "/big", NULL, &http_status, body, error);
    test_report(
        "rejects a response over the size limit",
        status == HueClientStatusErrorTooLarge && furi_string_size(body) == 0,
        client,
        furi_string_get_cstr(error));

    TestStream stream = {0};
    const HueClientRequest stream_request = {
        .host = good,
        .bridge_id = TEST_BRIDGE_ID,
        .app_key = TEST_APP_KEY,
        .method = "GET",
        .path = "/eventstream/clip/v2",
    };
    status = hue_client_stream(
        client,
        &stream_request,
        TEST_STREAM_MS,
        test_stream_callback,
        &stream,
        &http_status,
        error);
    char detail[64];
    snprintf(detail, sizeof(detail), "%zu data lines %s", stream.data_lines, furi_string_get_cstr(error));
    test_report(
        "event stream stays open (chunked SSE)",
        status == HueClientStatusOk && stream.data_lines >= TEST_STREAM_EVENTS,
        client,
        detail);

    furi_string_free(error);
    furi_string_free(body);
    hue_client_free(client);

    printf("%s\n", test_failures == 0 ? "ALL PASSED" : "FAILURES");
    return test_failures == 0 ? 0 : 1;
}
