/*
 * Runs the firmware's lib/lan_http on the host against hue_test_server.py:
 * the Hue trust mode (pinned CA + CN), trust on first use, and plain HTTP,
 * plus the Hue event stream parser and the WiiM client on top of it.
 * The CA is the generated test root, not the real Signify roots. Not firmware
 * code.
 *
 * Usage: lan_http_host_test <work_dir> <base_port>
 */
#include <lan_http/lan_http.h>
#include <wiim/wiim_client.h>
#include <wiim/wiim_discovery.h>
#include <hue/hue_events.h>

#include <unistd.h>

#define TEST_HOST            "127.0.0.1"
#define TEST_BRIDGE_ID       "001788fffe123456"
#define TEST_OTHER_BRIDGE_ID "001788fffe654321"
#define TEST_APP_KEY_HEADER  "hue-application-key: testkey-0123456789abcdefghijklmnopqrstuv\r\n"
#define TEST_STREAM_MS       (3500UL)
#define TEST_STREAM_EVENTS   (3)
#define TEST_PEM_SIZE_MAX    (8192)
#define TEST_PRESETS_MAX     (8)
#define TEST_SOAP_KEY_MAPPING                                                              \
    "<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope "                                 \
    "xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><u:GetKeyMapping "       \
    "xmlns:u=\"urn:schemas-wiimu-com:service:PlayQueue:1\"></u:GetKeyMapping></s:Body>"    \
    "</s:Envelope>"
#define TEST_SOAP_ACTION_KEY_MAPPING \
    "SOAPACTION: \"urn:schemas-wiimu-com:service:PlayQueue:1#GetKeyMapping\"\r\n"

typedef enum {
    TestPortHue,
    TestPortForeignRoot,
    TestPortHueTls12,
    TestPortTofu,
    TestPortTofuOther,
    TestPortTofuTls12,
    TestPortPlain,
    TestPortMax,
} TestPort;

typedef struct {
    uint32_t button_events;
    char last_button_id[40];
} TestStream;

typedef struct {
    const char* work_dir;
    char hosts[TestPortMax][32];
    char ca_pem[TEST_PEM_SIZE_MAX];
    char linkplay_sha256[80];
    LanHttp* client;
    FuriString* body;
    FuriString* error;
    int http_status;
} TestContext;

static int test_failures;

static void test_report(const TestContext* test, const char* name, bool is_passed, const char* detail) {
    const LanHttpHeapStats* stats = lan_http_get_heap_stats(test->client);
    printf(
        "%s %-48s heap peak %6zu B  %s\n",
        is_passed ? "PASS" : "FAIL",
        name,
        stats->thread_peak,
        detail ? detail : furi_string_get_cstr(test->error));
    if(!is_passed) {
        ++test_failures;
    }
}

static bool test_read_file(const char* dir, const char* name, char* out, size_t out_size) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE* file = fopen(path, "rb");
    if(file == NULL) {
        return false;
    }
    const size_t size = fread(out, 1, out_size - 1, file);
    out[size] = '\0';
    fclose(file);
    return size > 0;
}

static bool test_file_exists(const char* dir, const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return access(path, F_OK) == 0;
}

static LanHttpStatus test_hue(
    TestContext* test,
    TestPort port,
    const char* bridge_id,
    const char* method,
    const char* path,
    const char* body) {
    const LanHttpRequest request = {
        .host = test->hosts[port],
        .security = LanHttpSecurityPinnedCa,
        .ca_pem = test->ca_pem,
        .expected_cn = bridge_id,
        .headers = TEST_APP_KEY_HEADER,
        .method = method,
        .path = path,
        .body = body,
    };
    return lan_http_request(test->client, &request, &test->http_status, test->body, test->error);
}

static LanHttpStatus
    test_tofu(TestContext* test, TestPort port, LanHttpFingerprint* pin, const char* path) {
    const LanHttpRequest request = {
        .host = test->hosts[port],
        .security = LanHttpSecurityTofu,
        .fingerprint = pin,
        .method = "GET",
        .path = path,
    };
    return lan_http_request(test->client, &request, &test->http_status, test->body, test->error);
}

static bool test_body_has(const TestContext* test, const char* needle) {
    return strstr(furi_string_get_cstr(test->body), needle) != NULL;
}

static bool test_error_has(const TestContext* test, const char* needle) {
    return strstr(furi_string_get_cstr(test->error), needle) != NULL;
}

static void test_event_item_callback(const char* container_type, const cJSON* item, void* context) {
    TestStream* stream = context;
    const char* type = hue_events_get_string(item, "type");
    const char* event = hue_events_get_button_event(item);
    const char* id = hue_events_get_string(item, "id");

    if((strcmp(container_type, "update") == 0) && (type != NULL) && (strcmp(type, "button") == 0) &&
       (event != NULL) && (strcmp(event, "short_release") == 0) && (id != NULL)) {
        ++stream->button_events;
        snprintf(stream->last_button_id, sizeof(stream->last_button_id), "%s", id);
    }
}

static void test_pinned_ca(TestContext* test) {
    LanHttpStatus status = test_hue(test, TestPortHue, NULL, "GET", "/api/0/config", NULL);
    test_report(
        test,
        "Hue: chain-only GET /api/0/config",
        status == LanHttpStatusOk && test->http_status == 200 &&
            test_body_has(test, "001788FFFE123456"),
        NULL);

    status = test_hue(
        test,
        TestPortHue,
        TEST_BRIDGE_ID,
        "POST",
        "/api",
        "{\"devicetype\":\"busybar#sidecar\",\"generateclientkey\":true}");
    test_report(
        test,
        "Hue: CN-pinned POST /api (pairing)",
        status == LanHttpStatusOk && test_body_has(test, "username"),
        NULL);

    status = test_hue(
        test,
        TestPortHue,
        TEST_BRIDGE_ID,
        "PUT",
        "/clip/v2/resource/light/3f0c5f5e-1111-4222-8333-944445555666",
        "{\"on\":{\"on\":true}}");
    test_report(
        test,
        "Hue: CN-pinned PUT light with app key header",
        status == LanHttpStatusOk && test->http_status == 200,
        NULL);

    status =
        test_hue(test, TestPortHue, TEST_OTHER_BRIDGE_ID, "GET", "/clip/v2/resource/light", NULL);
    test_report(
        test,
        "Hue: rejects a different bridge id (CN)",
        status == LanHttpStatusErrorConnection && test_error_has(test, "CN mismatch"),
        NULL);

    status = test_hue(test, TestPortForeignRoot, NULL, "GET", "/api/0/config", NULL);
    test_report(
        test,
        "Hue: rejects a cert from another root",
        status == LanHttpStatusErrorConnection && test_error_has(test, "not signed by a trusted CA"),
        NULL);

    status =
        test_hue(test, TestPortHueTls12, TEST_BRIDGE_ID, "GET", "/clip/v2/resource/scene", NULL);
    test_report(
        test,
        "Hue: TLS 1.2-only server, CN pinned",
        status == LanHttpStatusOk && test->http_status == 200,
        NULL);

    status = test_hue(test, TestPortHue, TEST_BRIDGE_ID, "GET", "/big", NULL);
    test_report(
        test,
        "rejects a response over the size limit",
        status == LanHttpStatusErrorTooLarge && furi_string_size(test->body) == 0,
        NULL);
}

static void test_event_stream(TestContext* test) {
    TestStream stream = {0};
    HueEvents* events = hue_events_alloc(test_event_item_callback, &stream);
    const LanHttpRequest request = {
        .host = test->hosts[TestPortHue],
        .security = LanHttpSecurityPinnedCa,
        .ca_pem = test->ca_pem,
        .expected_cn = TEST_BRIDGE_ID,
        .headers = TEST_APP_KEY_HEADER,
        .method = "GET",
        .path = "/eventstream/clip/v2",
    };
    const LanHttpStatus status = lan_http_stream(
        test->client,
        &request,
        TEST_STREAM_MS,
        hue_events_feed,
        events,
        &test->http_status,
        test->error);
    char detail[96];
    snprintf(
        detail,
        sizeof(detail),
        "%u button events, %u items, last %s",
        stream.button_events,
        hue_events_get_item_count(events),
        stream.last_button_id);
    test_report(
        test,
        "Hue: event stream parsed (chunked SSE)",
        status == LanHttpStatusOk && stream.button_events >= TEST_STREAM_EVENTS &&
            strncmp(stream.last_button_id, "00000000-0000-4000-8000-0000000000", 34) == 0,
        detail);
    hue_events_free(events);

    stream.button_events = 0;
    events = hue_events_alloc(test_event_item_callback, &stream);
    const char split_feed[] = "data: [{\"type\":\"update\",\"data\":[{\"type\":\"button\",\"id\":\"b\","
                              "\"button\":{\"last_event\":\"short_release\"}}]}]\r\n\ndata: not json\n";
    for(size_t i = 0; i < sizeof(split_feed) - 1; ++i) {
        hue_events_feed(&split_feed[i], 1, events);
    }
    test_report(
        test,
        "Hue: events split byte by byte, bad JSON skipped",
        stream.button_events == 1 && strcmp(stream.last_button_id, "b") == 0 &&
            hue_events_get_item_count(events) == 1,
        "");
    hue_events_free(events);
}

static void test_tofu_modes(TestContext* test) {
    LanHttpFingerprint pin = {0};
    FuriString* hex = furi_string_alloc();

    LanHttpStatus status = test_tofu(test, TestPortTofu, &pin, "/httpapi.asp?command=getStatusEx");
    lan_http_fingerprint_to_hex(&pin, hex);
    test_report(
        test,
        "TOFU: first use records the cert SHA-256",
        status == LanHttpStatusOk && pin.is_set && test_body_has(test, "Test WiiM") &&
            strcmp(furi_string_get_cstr(hex), test->linkplay_sha256) == 0,
        furi_string_get_cstr(hex));

    status = test_tofu(test, TestPortTofu, &pin, "/httpapi.asp?command=MCUKeyShortClick:3");
    test_report(
        test,
        "TOFU: pinned cert accepted",
        status == LanHttpStatusOk && strcmp(furi_string_get_cstr(test->body), "OK") == 0,
        NULL);

    status = test_tofu(test, TestPortTofuTls12, &pin, "/httpapi.asp?command=getStatusEx");
    test_report(
        test, "TOFU: pinned cert accepted over TLS 1.2", status == LanHttpStatusOk, NULL);

    const LanHttpFingerprint pinned = pin;
    status = test_tofu(test, TestPortTofuOther, &pin, "/httpapi.asp?command=MCUKeyShortClick:1");
    test_report(
        test,
        "TOFU: other cert rejected, nothing sent",
        status == LanHttpStatusErrorPinMismatch && !test_file_exists(test->work_dir, "mismatch_hit") &&
            memcmp(&pin, &pinned, sizeof(pin)) == 0,
        NULL);

    LanHttpFingerprint parsed = {0};
    const bool is_parsed = lan_http_fingerprint_from_hex(test->linkplay_sha256, &parsed);
    test_report(
        test,
        "TOFU: fingerprint hex round trip",
        is_parsed && memcmp(&parsed, &pinned, sizeof(parsed)) == 0 &&
            !lan_http_fingerprint_from_hex("abc", &parsed),
        "");

    furi_string_free(hex);
}

static void test_plain(TestContext* test) {
    const LanHttpRequest request = {
        .host = test->hosts[TestPortPlain],
        .security = LanHttpSecurityPlain,
        .method = "GET",
        .path = "/httpapi.asp?command=getStatusEx",
    };
    const LanHttpStatus status =
        lan_http_request(test->client, &request, &test->http_status, test->body, test->error);
    test_report(
        test,
        "plain HTTP GET",
        status == LanHttpStatusOk && test->http_status == 200 && test_body_has(test, "Test WiiM"),
        NULL);

    const LanHttpRequest refused = {
        .host = TEST_HOST ":1",
        .security = LanHttpSecurityPlain,
        .method = "GET",
        .path = "/",
        .timeout_ms = 2000,
    };
    const LanHttpStatus refused_status =
        lan_http_request(test->client, &refused, &test->http_status, test->body, test->error);
    test_report(
        test,
        "plain HTTP to a closed port fails",
        refused_status == LanHttpStatusErrorConnection ||
            refused_status == LanHttpStatusErrorTimeout,
        NULL);
}

typedef struct {
    uint32_t numbers[TEST_PRESETS_MAX];
    char names[TEST_PRESETS_MAX][WIIM_PRESETS_NAME_SIZE];
    size_t count;
} TestPresets;

static void test_presets_callback(uint32_t number, const char* name, void* context) {
    TestPresets* presets = context;
    if(presets->count < TEST_PRESETS_MAX) {
        presets->numbers[presets->count] = number;
        snprintf(presets->names[presets->count], WIIM_PRESETS_NAME_SIZE, "%s", name);
    }
    ++presets->count;
}

static void test_wiim_presets(TestContext* test) {
    const LanHttpRequest request = {
        .host = test->hosts[TestPortPlain],
        .security = LanHttpSecurityPlain,
        .method = "POST",
        .path = "/upnp/control/PlayQueue1",
        .headers = TEST_SOAP_ACTION_KEY_MAPPING,
        .content_type = "text/xml; charset=\"utf-8\"",
        .body = TEST_SOAP_KEY_MAPPING,
    };
    const LanHttpStatus status =
        lan_http_request(test->client, &request, &test->http_status, test->body, test->error);

    TestPresets presets = {0};
    uint32_t max_number = 0;
    const bool is_parsed = (status == LanHttpStatusOk) &&
                           wiim_presets_parse(
                               furi_string_get_cstr(test->body),
                               test_presets_callback,
                               &presets,
                               &max_number);
    char detail[160];
    snprintf(
        detail,
        sizeof(detail),
        "%zu presets of %u: %u \"%s\", %u \"%s\"",
        presets.count,
        max_number,
        presets.numbers[0],
        presets.names[0],
        presets.numbers[1],
        presets.names[1]);
    test_report(
        test,
        "WiiM: SOAP GetKeyMapping parsed",
        is_parsed && (max_number == 33) && (presets.count == 2) && (presets.numbers[0] == 1) &&
            (strcmp(presets.names[0], "Focus & Flow") == 0) && (presets.numbers[1] == 3) &&
            (strcmp(presets.names[1], "Radio Paradise") == 0),
        detail);

    uint32_t unused_max = 0;
    presets.count = 0;
    test_report(
        test,
        "WiiM: parser rejects a body without KeyList",
        !wiim_presets_parse("<s:Envelope/>", test_presets_callback, &presets, &unused_max) &&
            (presets.count == 0),
        "");
}

static void test_wiim_queue(TestContext* test) {
    static const char* const expected =
        "<?xml version=\"1.0\" ?><PlayList><ListName>Focus &amp; Flow</ListName><ListInfo>"
        "<SourceName>YouTubeMusic</SourceName>"
        "<SearchUrl>https://youtubemediaconnect.googleapis.com/v1/playlists/PLab-12_x:loadItems"
        "?pageSize=50</SearchUrl><TrackNumber>0</TrackNumber><PicUrl></PicUrl>"
        "<StreamType>playlist</StreamType><StreamId>playlists/PLab-12_x</StreamId>"
        "<ShowName>Focus &amp; Flow</ShowName><Quality>182</Quality></ListInfo></PlayList>";
    FuriString* queue = furi_string_alloc();

    bool success = wiim_queue_youtube_music("playlists/PLab-12_x", "Focus & Flow", queue);
    test_report(
        test,
        "WiiM: YouTube Music playlist queue",
        success && (strcmp(furi_string_get_cstr(queue), expected) == 0),
        furi_string_get_cstr(queue));

    success = wiim_queue_youtube_music("artists/UC123", "Artist", queue);
    test_report(
        test,
        "WiiM: YouTube Music artist queue plays top tracks",
        success && (strstr(furi_string_get_cstr(queue), "/v1/artists/UC123:loadTopTracks?") != NULL) &&
            (strstr(furi_string_get_cstr(queue), "<StreamType>artist</StreamType>") != NULL),
        furi_string_get_cstr(queue));

    test_report(
        test,
        "WiiM: YouTube Music resource checks",
        wiim_queue_is_youtube_music_resource("playlists/LM") &&
            wiim_queue_is_youtube_music_resource("albums/MPREb_x-1") &&
            !wiim_queue_is_youtube_music_resource("playlists/") &&
            !wiim_queue_is_youtube_music_resource("tracks/abc") &&
            !wiim_queue_is_youtube_music_resource("playlists/a<b") &&
            !wiim_queue_is_youtube_music_resource("playlists/a/b") &&
            !wiim_queue_youtube_music("playlists/x", "bad\nname", queue) &&
            !wiim_queue_youtube_music("playlists/x", "", queue),
        "");

    furi_string_reset(queue);
    wiim_queue_cat_escaped(queue, "<a href='x'>\"&\"</a>");
    test_report(
        test,
        "WiiM: XML escaping",
        strcmp(furi_string_get_cstr(queue), "&lt;a href=&apos;x&apos;&gt;&quot;&amp;&quot;&lt;/a&gt;") ==
            0,
        furi_string_get_cstr(queue));

    furi_string_free(queue);
}

static void test_wiim_discovery(TestContext* test) {
    // "WiiM Amp\x01Ultra._linkplay._tcp.local" and its address, as one frame.
    static const uint8_t ptr_amp[] = "\x0eWiiM Amp\x01Ultra\x09_linkplay\x04_tcp\x05local";
    static const uint8_t ptr_other[] = "\x04Mini\x05_raop\x04_tcp\x05local";
    static const uint8_t ptr_mini[] = "\x04Mini\x09_LinkPlay\x04_tcp\x05local";
    static const uint8_t ptr_truncated[] = "\x30Short";
    static const uint8_t a_amp[] = {192, 168, 86, 131};
    static const uint8_t a_link_local[] = {169, 254, 1, 2};
    static const uint8_t a_mini[] = {192, 168, 86, 140};
    static WiimDiscovery discovery;

    wiim_discovery_reset(&discovery);

    // Frame 1: the Amp, link-local address first.
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_PTR, ptr_amp, sizeof(ptr_amp), true, false);
    wiim_discovery_add_record(&discovery, 33, (const uint8_t*)"\0\0\0\0\x01\xbb", 6, false, false);
    wiim_discovery_add_record(
        &discovery, WIIM_DISCOVERY_RECORD_A, a_link_local, sizeof(a_link_local), false, false);
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_A, a_amp, sizeof(a_amp), false, true);
    // Frame 2: the Amp again.
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_PTR, ptr_amp, sizeof(ptr_amp), true, false);
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_A, a_amp, sizeof(a_amp), false, true);
    // Frame 3: another service of the Mini.
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_PTR, ptr_other, sizeof(ptr_other), true, false);
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_A, a_mini, sizeof(a_mini), false, true);
    // Frame 4: a malformed name.
    wiim_discovery_add_record(
        &discovery, WIIM_DISCOVERY_RECORD_PTR, ptr_truncated, sizeof(ptr_truncated), true, false);
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_A, a_mini, sizeof(a_mini), false, true);
    // Frame 5: the Mini, address first, last record never flagged.
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_A, a_mini, sizeof(a_mini), true, false);
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_PTR, ptr_mini, sizeof(ptr_mini), false, false);
    wiim_discovery_finish(&discovery);

    char detail[160];
    snprintf(
        detail,
        sizeof(detail),
        "%zu: \"%s\" %s, \"%s\" %s",
        discovery.count,
        discovery.players[0].name,
        discovery.players[0].host,
        discovery.players[1].name,
        discovery.players[1].host);
    test_report(
        test,
        "WiiM: mDNS answers give name and address",
        (discovery.count == 2) && (strcmp(discovery.players[0].name, "WiiM Amp?Ultra") == 0) &&
            (strcmp(discovery.players[0].host, "192.168.86.131") == 0) &&
            (strcmp(discovery.players[1].name, "Mini") == 0) &&
            (strcmp(discovery.players[1].host, "192.168.86.140") == 0),
        detail);

    // A frame without an address gives nothing.
    wiim_discovery_reset(&discovery);
    wiim_discovery_add_record(&discovery, WIIM_DISCOVERY_RECORD_PTR, ptr_amp, sizeof(ptr_amp), true, true);
    wiim_discovery_finish(&discovery);
    test_report(test, "WiiM: mDNS answer without an address skipped", discovery.count == 0, "");
}

static void test_wiim_client(TestContext* test) {
    WiimClient* client = wiim_client_alloc(test->client, 0);
    WiimConfig config = {.scheme = WiimSchemeHttps};

    snprintf(config.host, sizeof(config.host), "%s", test->hosts[TestPortTofu]);
    lan_http_fingerprint_from_hex(test->linkplay_sha256, &config.fingerprint);
    bool success = wiim_client_preset(client, &config, 3);
    test_report(test, "WiiM: preset over pinned HTTPS answers OK", success, wiim_client_get_error(client));

    snprintf(config.host, sizeof(config.host), "%s", test->hosts[TestPortTofuOther]);
    success = wiim_client_preset(client, &config, 3);
    test_report(
        test,
        "WiiM: preset refused on a pin mismatch",
        !success && strstr(wiim_client_get_error(client), "pinned") != NULL,
        wiim_client_get_error(client));

    memset(&config.fingerprint, 0, sizeof(config.fingerprint));
    snprintf(config.host, sizeof(config.host), "%s", test->hosts[TestPortTofu]);
    success = wiim_client_command(client, &config, "getStatusEx");
    test_report(
        test,
        "WiiM: HTTPS command refused without a pin",
        !success && strstr(wiim_client_get_error(client), "wiim set") != NULL,
        wiim_client_get_error(client));

    config.scheme = WiimSchemeHttp;
    snprintf(config.host, sizeof(config.host), "%s", test->hosts[TestPortPlain]);
    success = wiim_client_command(client, &config, "getStatusEx");
    test_report(
        test,
        "WiiM: plain HTTP API command",
        success && strstr(wiim_client_get_body(client), "Test WiiM") != NULL,
        wiim_client_get_error(client));

    wiim_client_free(client);
}

int main(int argc, char** argv) {
    if(argc != 3) {
        fprintf(stderr, "usage: %s <work_dir> <base_port>\n", argv[0]);
        return 2;
    }

    static TestContext test;
    test.work_dir = argv[1];
    const int base_port = atoi(argv[2]);
    for(int i = 0; i < TestPortMax; ++i) {
        snprintf(test.hosts[i], sizeof(test.hosts[i]), TEST_HOST ":%d", base_port + i);
    }

    if(!test_read_file(test.work_dir, "root.pem", test.ca_pem, sizeof(test.ca_pem)) ||
       !test_read_file(
           test.work_dir, "linkplay.sha256", test.linkplay_sha256, sizeof(test.linkplay_sha256))) {
        fprintf(stderr, "server files missing\n");
        return 2;
    }

    test.client = lan_http_alloc();
    test.body = furi_string_alloc();
    test.error = furi_string_alloc();

    test_pinned_ca(&test);
    test_event_stream(&test);
    test_tofu_modes(&test);
    test_plain(&test);
    test_wiim_presets(&test);
    test_wiim_queue(&test);
    test_wiim_discovery(&test);
    test_wiim_client(&test);

    furi_string_free(test.error);
    furi_string_free(test.body);
    lan_http_free(test.client);

    printf("%s\n", test_failures == 0 ? "ALL PASSED" : "FAILURES");
    return test_failures == 0 ? 0 : 1;
}
