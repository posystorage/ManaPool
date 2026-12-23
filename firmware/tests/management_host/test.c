#include <assert.h>
#include <stdbool.h>
#include "freertos/semphr.h"
static bool management_busy;
static int take_test_lock(SemaphoreHandle_t semaphore, uint32_t timeout)
{
    if (management_busy)
    {
        return 0;
    }
    int acquired = xSemaphoreTake(semaphore, timeout);
    return acquired;
}
#define xSemaphoreTake take_test_lock
#define AQM_RECORD_DIR "records"
/* Keep the production modules in the fixture translation unit to inject lock failures. */
#include "../../components/management/management_json.c"
#include "../../components/management/management_record_store.c"
#include "../../components/management/management_credential.c"
#include "../../components/management/management_cache.c"
#include "../../components/management/management.c"
#undef xSemaphoreTake
#include "query_evidence.h"
#include "nvs.h"
static bool storage=true;
static bool extended_storage;
static bool geometry_restart_required, allow_initialize;
static unsigned rebuild_calls;
static int leases;
static usb_device_request_handler_t handler;
static bool verified;
static bool query_running;
static cJSON *test_report;
bool query_forget(unsigned id){(void)id;return !query_running;}
bool query_cache_generation_matches(unsigned id, uint32_t generation)
{
    (void)id;
    return generation == 0;
}
void query_account_changed(unsigned id, bool enabled, const char *account_id, bool snapshot_only)
{
    (void)snapshot_only;
    (void)id;
    (void)enabled;
    (void)account_id;
}
void card_capture_forget(unsigned id){(void)id;}
bool query_schedule(unsigned id,bool candidate,uint32_t *job){(void)id;(void)candidate;*job=1;return false;}
bool query_schedule_capture(unsigned id, bool candidate, bool capture,
                            query_transport_diagnostic_t diagnostic,
                            unsigned max_http_requests, uint32_t *job)
{
  (void)capture;
  (void)diagnostic;
  (void)max_http_requests;
  bool scheduled = query_schedule(id, candidate, job);
  return scheduled;
}
cJSON *query_result(unsigned id){(void)id;return test_report?cJSON_Duplicate(test_report,true):cJSON_CreateObject();}
bool query_candidate_passed(unsigned id,uint32_t revision,uint32_t auth){(void)id;(void)auth;return verified&&revision==1;}
void query_activated(unsigned id,uint32_t revision){(void)id;(void)revision;}
bool query_offline_activation_begin(unsigned id)
{
    (void)id;
    return !query_running;
}
void query_offline_activation_finish(unsigned id, uint32_t revision)
{
    (void)id;
    (void)revision;
}
bool query_credential_transition_begin(unsigned id)
{
    (void)id;
    return !query_running;
}
void query_credential_transition_end(unsigned id)
{
    (void)id;
}
bool network_offline_activation_available(void)
{
    return false;
}
void query_auth_changed(unsigned id,uint32_t revision){(void)id;(void)revision;}
void query_auth_replaced(unsigned id,uint32_t revision){(void)id;(void)revision;}
esp_err_t lan_service_bootstrap(void)
{
  return ESP_OK;
}

const char *lan_service_pair(uint8_t key[32])
{
  bool generated = management_random(key, 32);
  return generated ? NULL : "KEY_GENERATION";
}
void card_capture_show(unsigned id, bool candidate, card_status_icon_t icon)
{
  (void)id;
  (void)candidate;
  (void)icon;
}
cJSON *card_capture_get(unsigned id){(void)id;return NULL;}
esp_err_t card_capture_init(void){return ESP_OK;}
esp_err_t device_storage_config_begin(uint32_t ms){(void)ms;if(!storage)return ESP_FAIL;leases++;return ESP_OK;}
void device_storage_config_end(void){assert(leases>0);leases--;}
bool device_storage_config_select_boot_geometry(void)
{
    return extended_storage;
}
usb_status_t usb_device_status(void)
{
    usb_status_t status = {0};
    return status;
}
void usb_device_set_request_handler(usb_device_request_handler_t fn){handler=fn;}
static device_config_repair_t repair;
static void (*repair_complete)(esp_err_t);
device_config_state_t device_storage_config_state(void)
{
    if (geometry_restart_required)
    {
        return DEVICE_CONFIG_RESTART_REQUIRED;
    }
    if (storage)
    {
        return DEVICE_CONFIG_READY;
    }
    return allow_initialize ? DEVICE_CONFIG_UNAVAILABLE : DEVICE_CONFIG_RECOVERY_REQUIRED;
}
device_config_repair_t device_storage_config_repair_status(void)
{
    return repair;
}
esp_err_t device_storage_config_repair_start(uint32_t job, bool rebuild, void (*complete)(esp_err_t))
{
    if ((!rebuild && !allow_initialize) || storage)
    {
        return ESP_FAIL;
    }
    rebuild_calls++;
    repair = (device_config_repair_t){.job = job, .running = true};
    repair_complete = complete;
    return ESP_OK;
}
void usb_device_debug_write(const char *text){(void)text;}
static cJSON *call(const char *request,bool success,const char *error) {
    char *body=handler(request);assert(body);
    size_t length = strlen(body);
    assert(length <= AQM_MESSAGE_MAX);
    cJSON *r=cJSON_Parse(body);free(body);assert(r);
    if(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r,"ok"))!=success) {
        cJSON *q=cJSON_Parse(request);
        fprintf(stderr,"Unexpected management result: op=%s id=%s expected_ok=%d error=%s\n",management_json_string(q,"op"),management_json_string(q,"id"),success,management_json_string(r,"error"));
        cJSON_Delete(q);
    }
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r,"ok"))==success);
    if(error)assert(!strcmp(management_json_string(r,"error"),error));
    assert(leases==0);
    return r;
}
static void check_error(const char *request,const char *error){cJSON_Delete(call(request,false,error));}

extern battery_history_t fixture_battery_history;

static void test_power_history(void)
{
    const char *request = "{\"op\":\"power.history\"}";
    char *denied = management_dispatch(request, false);
    const char *reason = strstr(denied, "POWER_SECURE_TRANSPORT_REQUIRED");
    assert(reason);
    free(denied);
    check_error("{\"op\":\"power.history\",\"device_id\":\"different\"}", "DEVICE_ID_MISMATCH");

    cJSON *empty = call(request, true, NULL);
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(empty, "result");
    const cJSON *previous = cJSON_GetObjectItemCaseSensitive(result, "previous");
    const cJSON *current = cJSON_GetObjectItemCaseSensitive(result, "current");
    bool no_previous = cJSON_IsNull(previous);
    bool no_current = cJSON_IsNull(current);
    assert(no_previous && no_current);
    cJSON_Delete(empty);

    battery_history_t *history = &fixture_battery_history;
    history->previous.run = (battery_run_t){
        .seconds = 604875, .start_mv = 4180, .end_mv = 3098, .count = BATTERY_RUN_POINTS};
    history->on_battery = true;
    history->current.run = (battery_run_t){
        .seconds = 604800, .start_mv = 4150, .end_mv = 3320, .count = BATTERY_RUN_POINTS};
    for (unsigned i = 0; i < BATTERY_RUN_POINTS; ++i)
    {
        history->previous.mv[i] = (uint16_t)(4100 - i);
        history->current.mv[i] = (uint16_t)(4000 - i);
    }
    history->previous.mv[1] = 0;
    char *lan = management_dispatch_authenticated_lan(request, 1);
    assert(lan);
    size_t length = strlen(lan);
    assert(length <= AQM_MESSAGE_MAX);
    cJSON *response = cJSON_Parse(lan);
    free(lan);
    result = cJSON_GetObjectItemCaseSensitive(response, "result");
    const cJSON *interval = cJSON_GetObjectItemCaseSensitive(result, "interval_seconds");
    previous = cJSON_GetObjectItemCaseSensitive(result, "previous");
    current = cJSON_GetObjectItemCaseSensitive(result, "current");
    const cJSON *duration = cJSON_GetObjectItemCaseSensitive(previous, "duration_seconds");
    const cJSON *start = cJSON_GetObjectItemCaseSensitive(current, "start_mv");
    const cJSON *end = cJSON_GetObjectItemCaseSensitive(previous, "end_mv");
    assert(interval && interval->valueint == 1800 && duration && duration->valueint == 604875);
    assert(start && start->valueint == 4150 && end && end->valueint == 3098);
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(previous, "samples_mv");
    const cJSON *b = cJSON_GetObjectItemCaseSensitive(current, "samples_mv");
    int previous_count = cJSON_GetArraySize(a);
    int current_count = cJSON_GetArraySize(b);
    assert(previous_count == 336 && current_count == 336);
    const cJSON *gap = cJSON_GetArrayItem(a, 1);
    bool missing = cJSON_IsNull(gap);
    const cJSON *after_gap = cJSON_GetArrayItem(a, 2);
    const cJSON *last = cJSON_GetArrayItem(b, 335);
    assert(missing && after_gap->valueint == 4098 && last->valueint == 3665);
    cJSON_Delete(response);
    fixture_battery_history = (battery_history_t){0};
    int printed = printf("PASS power.history: secure transport, empty history, gaps, 2 x 336 points, %zu bytes\n", length);
    assert(printed > 0);
}

static const cJSON *proxy_result(const cJSON *response)
{
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
    const cJSON *proxy = cJSON_GetObjectItemCaseSensitive(result, "proxy");
    bool object = cJSON_IsObject(proxy);
    assert(object);
    const cJSON *password = cJSON_GetObjectItemCaseSensitive(proxy, "password");
    assert(!password);
    return proxy;
}

static void test_device_proxy(void)
{
    const char *get = "{\"op\":\"proxy.get\"}";
    cJSON *response = call(get, true, NULL);
    const cJSON *proxy = proxy_result(response);
    const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(proxy, "enabled");
    const cJSON *scheme = cJSON_GetObjectItemCaseSensitive(proxy, "scheme");
    const cJSON *other_http = cJSON_GetObjectItemCaseSensitive(proxy, "other_http");
    bool disabled = cJSON_IsFalse(enabled);
    bool unconfigured = cJSON_IsNull(scheme);
    bool other_direct = cJSON_IsFalse(other_http);
    assert(disabled && unconfigured && other_direct);
    cJSON_Delete(response);

    char *denied = management_dispatch(get, false);
    const char *secure_error = strstr(denied, "PROXY_SECURE_TRANSPORT_REQUIRED");
    assert(secure_error);
    free(denied);
    check_error("{\"op\":\"proxy.get\",\"device_id\":\"different\"}", "DEVICE_ID_MISMATCH");
    char *lan = management_dispatch_authenticated_lan(get, 1);
    const char *lan_result = strstr(lan, "\"proxy\":");
    assert(lan_result);
    free(lan);

    const char *put =
        "{\"op\":\"proxy.put\",\"expected_revision\":0,\"scheme\":\"socks5\","
        "\"host\":\"[2001:db8::5]\",\"port\":1080,\"credential_action\":\"replace\","
        "\"username\":\"proxy-fixture\",\"password\":\"proxy-test-secret\",\"other_http\":true}";
    response = call(put, true, NULL);
    proxy = proxy_result(response);
    enabled = cJSON_GetObjectItemCaseSensitive(proxy, "enabled");
    const cJSON *has_credentials = cJSON_GetObjectItemCaseSensitive(proxy, "has_credentials");
    const char *host = management_json_string(proxy, "host");
    const char *username = management_json_string(proxy, "username");
    int hostname = strcmp(host, "2001:db8::5");
    int login = strcmp(username, "proxy-fixture");
    disabled = cJSON_IsFalse(enabled);
    bool credentials_present = cJSON_IsTrue(has_credentials);
    assert(disabled && credentials_present && hostname == 0 && login == 0);
    cJSON_Delete(response);
    assert(test_nvs_proxy_size > 0);
    static const char secret[] = "proxy-test-secret";
    for (size_t i = 0; i + sizeof(secret) <= test_nvs_proxy_size; ++i)
    {
        int match = memcmp(test_nvs_proxy_blob + i, secret, sizeof(secret) - 1);
        assert(match != 0);
    }
    check_error(put, "REVISION_CONFLICT");
    esp_err_t toggled = device_proxy_set_enabled(1, true);
    assert(toggled == ESP_OK);
    check_error("{\"op\":\"proxy.put\",\"expected_revision\":2,\"scheme\":\"https\","
                "\"host\":\"proxy.example\",\"port\":443,\"credential_action\":\"keep\"}", "INVALID_PROXY");
    check_error("{\"op\":\"proxy.put\",\"expected_revision\":2,\"scheme\":\"http\","
                "\"host\":\"127.1\",\"port\":8080,\"credential_action\":\"keep\"}", "INVALID_PROXY");
    check_error("{\"op\":\"proxy.put\",\"expected_revision\":2,\"scheme\":\"http\","
                "\"host\":\"[::ffff:127.0.0.1]\",\"port\":8080,\"credential_action\":\"keep\"}", "INVALID_PROXY");
    check_error("{\"op\":\"proxy.put\",\"expected_revision\":2,\"scheme\":\"http\","
                "\"host\":\"proxy.example\",\"port\":8.5,\"credential_action\":\"keep\"}", "INVALID_PROXY");
    const char *update =
        "{\"op\":\"proxy.put\",\"expected_revision\":2,\"scheme\":\"http\","
        "\"host\":\"Proxy.Example\",\"port\":8080,\"credential_action\":\"keep\"}";
    response = call(update, true, NULL);
    cJSON_Delete(response);
    toggled = device_proxy_set_enabled(2, false);
    assert(toggled == ESP_ERR_INVALID_STATE);

    test_nvs_proxy_fail_write = true;
    toggled = device_proxy_set_enabled(3, false);
    assert(toggled != ESP_OK);
    device_proxy_config_t config;
    esp_err_t read = device_proxy_get_snapshot(&config);
    int saved_secret = strcmp(config.password, secret);
    int saved_host = strcmp(config.host, "proxy.example");
    assert(read == ESP_OK && config.enabled && config.revision == 3 && config.other_http &&
           config.scheme == DEVICE_PROXY_HTTP && saved_secret == 0 && saved_host == 0);
    device_proxy_clear_snapshot(&config);
    test_nvs_proxy_fail_write = false;

    const char *clear =
        "{\"op\":\"proxy.put\",\"expected_revision\":3,\"scheme\":\"http\","
        "\"host\":\"proxy.example\",\"port\":8080,\"credential_action\":\"clear\"}";
    response = call(clear, true, NULL);
    proxy = proxy_result(response);
    has_credentials = cJSON_GetObjectItemCaseSensitive(proxy, "has_credentials");
    bool absent = cJSON_IsFalse(has_credentials);
    assert(absent);
    cJSON_Delete(response);

    test_nvs_proxy_guard_present = false;
    response = call(get, true, NULL);
    assert(test_nvs_proxy_guard_present);
    cJSON_Delete(response);

    size_t saved_size = test_nvs_proxy_size;
    test_nvs_proxy_size = 0;
    check_error(get, "PROXY_STORAGE_RECOVERY_REQUIRED");
    read = device_proxy_get_snapshot(&config);
    assert(read != ESP_OK && !config.revision);
    test_nvs_proxy_size = saved_size;
    response = call(get, true, NULL);
    cJSON_Delete(response);

    test_nvs_proxy_partial_write = true;
    toggled = device_proxy_set_enabled(4, false);
    assert(toggled != ESP_OK);
    read = device_proxy_get_snapshot(&config);
    assert(read == ESP_OK && config.revision == 5 && !config.enabled);
    test_nvs_proxy_partial_write = false;

    test_nvs_proxy_blob[test_nvs_proxy_size - 1] ^= 1;
    toggled = device_proxy_set_enabled(5, true);
    assert(toggled != ESP_OK);
    read = device_proxy_get_snapshot(&config);
    assert(read != ESP_OK && !config.enabled && !config.revision);
    check_error(get, "PROXY_STORAGE_RECOVERY_REQUIRED");
    puts("PASS device proxy: authenticated transport and masked credentials, v1 migration, failed and partial writes, missing or tampered profile");
}

static void test_proxy_recovery_boot(bool legacy_namespace)
{
    /* These are the two durable states after an interrupted enrollment, or
     * after NVS discards an existing profile because its CRC is invalid. */
    test_nvs_proxy_namespace = legacy_namespace;
    test_nvs_proxy_guard_present = !legacy_namespace;
    test_nvs_proxy_guard = 1;
    esp_err_t initialized = management_init();
    assert(initialized == ESP_OK);
    const char *get = "{\"op\":\"proxy.get\"}";
    check_error(get, "PROXY_STORAGE_RECOVERY_REQUIRED");
    device_proxy_config_t config;
    esp_err_t read = device_proxy_get_snapshot(&config);
    assert(read != ESP_OK && !config.revision);
    const char *put = "{\"op\":\"proxy.put\",\"expected_revision\":0,\"scheme\":\"http\","
                      "\"host\":\"proxy.example\",\"port\":8080,\"credential_action\":\"keep\"}";
    check_error(put, "PROXY_STORAGE_RECOVERY_REQUIRED");

    const char *account = "{\"op\":\"account.put\",\"id\":\"proxy-recovery-fixture\",\"revision\":0,"
                          "\"value\":{\"id\":\"proxy-recovery-fixture\",\"provider\":\"codex\","
                          "\"account_name\":\"Proxy recovery fixture\",\"remark\":\"\",\"enabled\":true}}";
    cJSON *response = call(account, true, NULL);
    cJSON_Delete(response);

    const char *id = management_device_id();
    char reset[120];
    int written = snprintf(reset, sizeof(reset),
                           "{\"op\":\"proxy.reset\",\"device_id\":\"%s\",\"confirm\":true}", id);
    assert(written > 0 && (size_t)written < sizeof(reset));
    char *denied = management_dispatch(reset, false);
    assert(denied);
    const char *secure_error = strstr(denied, "PROXY_SECURE_TRANSPORT_REQUIRED");
    assert(secure_error);
    free(denied);
    check_error("{\"op\":\"proxy.reset\",\"confirm\":true}", "DEVICE_ID_MISMATCH");
    char unconfirmed[120];
    written = snprintf(unconfirmed, sizeof(unconfirmed), "{\"op\":\"proxy.reset\",\"device_id\":\"%s\"}", id);
    assert(written > 0 && (size_t)written < sizeof(unconfirmed));
    check_error(unconfirmed, "PROXY_RESET_CONFIRM_REQUIRED");

    test_nvs_proxy_fail_write = true;
    check_error(reset, "PROXY_STORAGE_ERROR");
    check_error(get, "PROXY_STORAGE_RECOVERY_REQUIRED");
    read = device_proxy_get_snapshot(&config);
    assert(read != ESP_OK && !config.revision);
    test_nvs_proxy_fail_write = false;
    char *lan = management_dispatch_authenticated_lan(reset, 1);
    assert(lan);
    response = cJSON_Parse(lan);
    free(lan);
    const cJSON *proxy = proxy_result(response);
    const cJSON *scheme = cJSON_GetObjectItemCaseSensitive(proxy, "scheme");
    bool unconfigured = cJSON_IsNull(scheme);
    assert(unconfigured);
    cJSON_Delete(response);
    read = device_proxy_get_snapshot(&config);
    assert(read == ESP_OK && !config.enabled && config.revision && !config.host[0] && !config.password[0]);
    device_proxy_status_t ui_state;
    esp_err_t status = device_proxy_get_status(&ui_state);
    assert(status == ESP_OK && !ui_state.revision);
    check_error(reset, "PROXY_RECOVERY_NOT_REQUIRED");
    check_error(put, "REVISION_CONFLICT");
    response = call("{\"op\":\"account.list\"}", true, NULL);
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
    const cJSON *accounts = cJSON_GetObjectItemCaseSensitive(result, "accounts");
    const cJSON *entry = cJSON_GetArrayItem(accounts, 0);
    const char *account_id = management_json_string(entry, "id");
    int match = strcmp(account_id, "proxy-recovery-fixture");
    assert(match == 0);
    cJSON_Delete(response);
    puts("PASS proxy boot recovery: fail closed, secure confirmed reset, durable disabled record, preserved account and stale-edit rejection");
}

static void test_account_directory_recovery(void);

static void test_records(void) {
    assert(management_init()==ESP_OK);
    test_account_directory_recovery();
    const char *legacy_account = "{\"op\":\"account.put\",\"id\":\"antigravity\",\"revision\":0,"
        "\"value\":{\"id\":\"antigravity\",\"provider\":\"antigravity\",\"account_name\":\"Antigravity\","
        "\"remark\":\"\",\"enabled\":true}}";
    cJSON_Delete(call(legacy_account, true, NULL));
    cJSON *legacy=cJSON_Parse("{\"access_token\":\"LEGACY_SECRET\"}");assert(management_record_store_save(3,1,1,legacy));cJSON_Delete(legacy);
    cJSON_Delete(call("{\"op\":\"account.put\",\"id\":\"codex\",\"revision\":0,\"value\":{\"id\":\"codex\",\"provider\":\"codex\",\"account_name\":\"test@example.com\",\"remark\":\"work\",\"enabled\":true}}",true,NULL));
    cJSON_Delete(call("{\"op\":\"account.put\",\"id\":\"deepseek\",\"revision\":0,\"value\":{\"id\":\"deepseek\",\"provider\":\"deepseek\",\"account_name\":\"test2@example.com\",\"remark\":\"\",\"enabled\":true}}",true,NULL));
    cJSON *r=call("{\"op\":\"hello\"}",true,NULL);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(r,"result"),"capabilities"),"query_runtime")));cJSON_Delete(r);
    check_error("{\"op\":\"refresh\",\"id\":\"codex\"}","QUERY_BUSY");
    check_error("{\"op\":\"record.get\",\"id\":\"../secret\",\"kind\":\"layout\"}","INVALID_RECORD");
    check_error("{\"op\":\"hello\",\"op\":\"status\"}","INVALID_JSON");
    check_error("{\"op\":\"hello\"} true","INVALID_JSON");
    check_error("{\"op\":\"record.get\",\"id\":\"codex\\u0000x\",\"kind\":\"layout\"}","INVALID_JSON");
    char deep[81];memset(deep,'[',40);memset(deep+40,']',40);deep[80]=0;
    check_error(deep,"INVALID_JSON");
    const char *copy = "{\"op\":\"credential.copy_static\",\"id\":\"codex\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"static-before\",\"value\":{\"access_token\":\"DO_NOT_EXPOSE\"}}";
    cJSON_Delete(call(copy,true,NULL));
    cJSON_Delete(call(copy,true,NULL));
    char *response=handler("{\"op\":\"record.get\",\"id\":\"codex\",\"kind\":\"credentials\"}");
    assert(response&&!strstr(response,"DO_NOT_EXPOSE")&&strstr(response,"\"redacted\":true"));free(response);
    check_error("{\"op\":\"record.put\",\"id\":\"codex\",\"kind\":\"credentials\",\"revision\":1,\"value\":{}}","USE_CREDENTIAL_HANDOFF");
    check_error("{\"op\":\"credential.copy_static\",\"id\":\"codex\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"stale-copy\",\"value\":{\"access_token\":\"SYNTHETIC\"}}","REVISION_CONFLICT");
    const char *next = "{\"op\":\"credential.copy_static\",\"id\":\"codex\",\"device_id\":\"AQM-000102030405\",\"revision\":1,\"transfer_id\":\"static-after\",\"value\":{\"access_token\":\"NEW\"}}";
    fail_sync=1;
    check_error(next,"STORAGE_WRITE_FAILED");
    fail_sync=0;
    cJSON_Delete(call(next,true,NULL));
    FILE *f=fopen("records/codex-credentials.b","wb");assert(f);fputs("{\"interrupted\":",f);fclose(f);
    r=call("{\"op\":\"record.get\",\"id\":\"codex\",\"kind\":\"credentials\"}",true,NULL);
    assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r,"result"),"revision")->valueint==1);
    cJSON_Delete(r);
    f=fopen("records/codex-credentials.a","wb");assert(f);fputs("corrupt",f);fclose(f);
    check_error("{\"op\":\"record.get\",\"id\":\"codex\",\"kind\":\"credentials\"}","RECORD_CORRUPT");
    storage=false;
    check_error("{\"op\":\"cards.get\",\"id\":\"deepseek\"}","STORAGE_UNAVAILABLE");
    storage=true;
    puts("PASS records: redaction, CAS conflict, failed sync, interrupted slot, corrupt records, JSON bounds");
}
static void test_layout(void) {
    const char *json="{\"schema\":\"aqm.card/v1\",\"width\":178,\"height\":138,\"widgets\":[{\"id\":\"v\",\"type\":\"value\",\"x\":10,\"y\":10,\"width\":150,\"height\":40,\"font\":24,\"text\":\"\",\"binding\":\"value\"}]}";
    cJSON *j=cJSON_Parse(json);card_layout_t l;
    assert(card_layout_parse(j,&l)&&l.valid&&l.count==1);
    cJSON *w=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j,"widgets"),0);
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(w,"x"),170);
    assert(!card_layout_parse(j,&l));
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(w,"x"),10);
    cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(w,"binding"),"access_token");
    assert(!card_layout_parse(j,&l));cJSON_Delete(j);
    puts("PASS layout: dimensions, overflow, secret binding rejected");
}
static void test_frames(void) {
    assert(~aqm_crc_part(0xffffffffU,(const uint8_t *)"123456789",9)==0xcbf43926U);
    uint8_t p[64];aqm_frame_make(p,42,3,6,"hello",5);
    assert(aqm_frame_valid(p,64));assert(aqm_u32(p+4)==42);
    p[16]^=1;assert(!aqm_frame_valid(p,64));
    p[16]^=1;assert(!aqm_frame_valid(p,63));
    p[10]=49;assert(!aqm_frame_valid(p,64));
    puts("PASS HID: IEEE CRC32, frame integrity, size bounds");
}
static void test_bundle(void){
 const char *bundle="{\"runtime_abi\":1,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":300,\"script\":\"return function(c) return {value=1,unit='CNY'} end\",\"layout\":{\"schema\":\"aqm.card/v1\",\"width\":178,\"height\":138,\"widgets\":[]}}";
 cJSON *v=cJSON_Parse(bundle);assert(management_record_value_valid(3,v));assert(management_record_store_save(0,4,1,v));cJSON_Delete(v);
 check_error("{\"op\":\"candidate.activate\",\"id\":\"deepseek\",\"revision\":0,\"candidate_revision\":1}","INVALID_ACTIVATION_MODE");
 const char *activate = "{\"op\":\"candidate.activate\",\"id\":\"deepseek\",\"revision\":0,\"candidate_revision\":1,\"account_revision\":1,\"auth_revision\":1,\"deferred\":true}";
 cJSON_Delete(call("{\"op\":\"credential.copy_static\",\"id\":\"deepseek\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"bundle-key\",\"value\":{\"api_key\":\"SYNTHETIC\"}}",true,NULL));
 cJSON_Delete(call(activate,true,NULL));
 check_error(activate,"REVISION_CONFLICT");
 char *r=management_dispatch("{\"op\":\"lan.pair\"}",false);assert(strstr(r,"PHYSICAL_PAIR_REQUIRED"));free(r);
 puts("PASS bundles: atomic activation, verified revision, CAS, LAN cannot pair");
}
static void test_secure_store(void){cJSON *v=cJSON_Parse("{\"access_token\":\"secret\"}");cJSON *sealed=management_seal(v,"account:1");assert(sealed);char *encoded=cJSON_PrintUnformatted(sealed);assert(!strstr(encoded,"secret"));free(encoded);cJSON *plain=management_unseal(sealed,"account:1");assert(plain&&!strcmp(management_json_string(plain,"access_token"),"secret"));cJSON_Delete(plain);assert(!management_unseal(sealed,"other:1"));cJSON *c=cJSON_GetObjectItemCaseSensitive(sealed,"ciphertext");c->valuestring[0]=c->valuestring[0]=='0'?'1':'0';assert(!management_unseal(sealed,"account:1"));cJSON_Delete(v);cJSON_Delete(sealed);puts("PASS credential envelope: real AES-GCM via CNG test adapter, account binding, tamper rejection");}
static void test_lan_crypto_vector(void){uint8_t seed[49],key[32],nonce[12],cipher[64],plain[64];memset(seed,7,32);memset(seed+32,3,16);seed[48]=0;memset(nonce,5,12);management_hash(seed,49,key);size_t size=0;assert(management_aead(true,key,nonce,"aqm-lan/3:AQM-test:request:1",(uint8_t*)"payload",7,cipher,sizeof(cipher),&size));char hex[129];management_hex(cipher,size,hex);assert(!strcmp(hex,"87b510de5cd65e63ac38b5c964d1f439e3e5dda94e159f"));assert(!management_aead(false,key,nonce,"aqm-lan/3:AQM-test:request:2",cipher,size,plain,sizeof(plain),&size));puts("PASS LAN wire vector matches Rust and Node crypto; counter bound into AAD");}
static void test_evidence(void){cJSON *input=cJSON_Parse("{\"access_token\":\"SECRET\",\"email\":\"PRIVATE\",\"five_hour\":{\"utilization\":23},\"models\":{\"model-a\":{\"quotaInfo\":{\"remainingFraction\":0.8}}}}");cJSON *o=query_evidence_body(input,false);char *out=cJSON_PrintUnformatted(o);assert(!strstr(out,"SECRET")&&!strstr(out,"PRIVATE")&&strstr(out,"utilization")&&strstr(out,"model-a"));free(out);cJSON_Delete(o);cJSON_Delete(input);puts("PASS opt-in evidence whitelist and token replacement");}
static void test_antigravity_evidence(void) {
 const char *fixture="{\"cloudaicompanionProject\":{\"id\":\"PROJECT_SECRET\",\"email\":\"PRIVATE_EMAIL\"},"
  "\"paidTier\":{\"id\":\"g1-pro\",\"availableCredits\":[{\"creditType\":\"CREDIT_A\",\"creditAmount\":12}]},"
  "\"currentTier\":{\"id\":\"g1-standard\",\"usesGcpTos\":true},"
  "\"allowedTiers\":[{\"id\":\"g1-free\",\"usesGcpTos\":false,\"isDefault\":true}],"
  "\"groups\":[{\"buckets\":[{\"bucketId\":\"g1:weekly\",\"remainingFraction\":0.8,\"resetTime\":\"2026-10-20T00:00:00Z\",\"displayName\":\"Weekly\",\"email\":\"PRIVATE_EMAIL\"}]}]}";
 cJSON *input=cJSON_Parse(fixture);assert(input);cJSON *o=query_evidence_body(input,false);char *out=cJSON_PrintUnformatted(o);
 assert(!strstr(out,"PROJECT_SECRET")&&!strstr(out,"PRIVATE_EMAIL"));
 assert(!strcmp(management_json_string(cJSON_GetObjectItemCaseSensitive(o,"cloudaicompanionProject"),"id"),"fixture-redacted"));
 assert(!strcmp(management_json_string(cJSON_GetObjectItemCaseSensitive(o,"paidTier"),"id"),"g1-pro"));
 cJSON *tier=cJSON_GetObjectItemCaseSensitive(o,"currentTier");assert(!strcmp(management_json_string(tier,"id"),"g1-standard")&&cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(tier,"usesGcpTos")));
 tier=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(o,"allowedTiers"),0);assert(!strcmp(management_json_string(tier,"id"),"g1-free")&&cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(tier,"isDefault"))&&cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(tier,"usesGcpTos")));
 cJSON *group=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(o,"groups"),0),*bucket=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(group,"buckets"),0);
 assert(!strcmp(management_json_string(bucket,"bucketId"),"g1:weekly")&&!strcmp(management_json_string(bucket,"displayName"),"Weekly"));assert(cJSON_GetObjectItemCaseSensitive(bucket,"remainingFraction")->valuedouble==0.8);assert(!strcmp(management_json_string(bucket,"resetTime"),"2026-10-20T00:00:00Z"));
 free(out);cJSON_Delete(o);cJSON_Delete(input);
 const char *projects[]={"\"PROJECT_SECRET\"","\"aicode-consumers\"","{\"id\":\"aicode-consumers\"}","\" aicode-consumers \"","\"\"","null"};
 for(unsigned i=0;i<6;i++) {
  char body[256];snprintf(body,sizeof(body),"{\"project_id\":%s,\"is_gcp_tos\":true,\"access_token\":\"TOKEN_SECRET\",\"refresh_token\":\"REFRESH_SECRET\"}",projects[i]);
  input=cJSON_Parse(body);assert(input);o=query_evidence_credentials(input);out=cJSON_PrintUnformatted(o);
  assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o,"is_gcp_tos"))&&!strstr(out,"PROJECT_SECRET")&&!strstr(out,"TOKEN_SECRET")&&!strstr(out,"REFRESH_SECRET"));
  if(i>=1&&i<=3)assert(strstr(out,"aicode-consumers"));
  if(i==4)assert(!strcmp(management_json_string(o,"project_id"),""));if(i==5)assert(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(o,"project_id")));
  free(out);cJSON_Delete(o);cJSON_Delete(input);
 }
 input=cJSON_Parse("{\"cloudaicompanionProject\":\"PROJECT_SECRET\",\"error\":{\"message\":\"PRIVATE_MESSAGE\",\"details\":[{\"reason\":\"VALIDATION_REQUIRED\",\"url\":\"https://SECRET\",\"message\":\"PRIVATE_MESSAGE\"},{\"reason\":\"PRIVATE_REASON\"},\"PRIVATE_MESSAGE\"]}}");assert(input);
 o=query_evidence_body(input,false);out=cJSON_PrintUnformatted(o);assert(strstr(out,"VALIDATION_REQUIRED")&&!strstr(out,"PROJECT_SECRET")&&!strstr(out,"PRIVATE")&&!strstr(out,"https://"));free(out);cJSON_Delete(o);cJSON_Delete(input);
 input=cJSON_Parse("{\"error\":\"PRIVATE_MESSAGE\",\"is_gcp_tos\":\"PRIVATE_VALUE\"}");o=query_evidence_body(input,false);out=cJSON_PrintUnformatted(o);assert(!strstr(out,"PRIVATE"));free(out);cJSON_Delete(o);
 o=query_evidence_credentials(input);assert(!cJSON_GetObjectItemCaseSensitive(o,"is_gcp_tos"));cJSON_Delete(o);cJSON_Delete(input);
 puts("PASS Antigravity evidence: summary buckets, public tier IDs, project redaction/sentinel routing, boolean TOS, safe error reasons only");
}
static void account_put(const char *id,unsigned revision,const char *provider,const char *name,bool enabled,bool success,const char *error) {
 char request[1024];snprintf(request,sizeof(request),"{\"op\":\"account.put\",\"id\":\"%s\",\"revision\":%u,\"value\":{\"id\":\"%s\",\"provider\":\"%s\",\"account_name\":\"%s\",\"remark\":\"personal\",\"enabled\":%s}}",id,revision,id,provider,name,enabled?"true":"false");
 cJSON_Delete(call(request,success,error));
}
static void reset_account_reads(void)
{
    memset(s_account_slots, 0, sizeof(s_account_slots));
    memset(s_account_retry_at, 0, sizeof(s_account_retry_at));
}

static void save_account_fixture(unsigned slot, management_record_kind_t kind, uint32_t revision,
                                 const char *json)
{
    cJSON *value = cJSON_Parse(json);
    assert(value);
    bool saved = management_record_store_save(slot, kind, revision, value);
    assert(saved);
    cJSON_Delete(value);
}

static void set_fixture_file(const char *name, const char *value)
{
    FILE *file = fopen(name, "wb");
    assert(file);
    int written = fputs(value, file);
    int closed = fclose(file);
    assert(written >= 0 && closed == 0);
}

static void assert_account_fixture_file(const char *name)
{
    struct stat info;
    int found = stat(name, &info);
    assert(found == 0 && info.st_size > 0);
}

static void remove_account_fixture_file(const char *name)
{
    int removed = remove(name);
    assert(removed == 0);
}

static void reload_account_directory_fixture(void)
{
    reset_account_reads();
    memset(s_accounts, 0, management_account_limit() * sizeof(*s_accounts));
    s_home_order_dirty = true;
}

static void test_account_directory_recovery(void)
{
    const char *list = "{\"op\":\"account.list\"}";
    const char *page = "{\"op\":\"account.list\",\"offset\":0,\"limit\":16}";
    const char *legacy_value = "{\"access_token\":\"FIXTURE_LEGACY_ACCOUNT\"}";
    const char *credential = "{\"access_token\":\"FIXTURE_MODERN_ACCOUNT\"}";
    const char *live = "{\"id\":\"fixture_owner\",\"provider\":\"codex\","
        "\"account_name\":\"Fixture\",\"remark\":\"\",\"enabled\":true}";
    const char *deleted = "{\"id\":\"fixture_previous\",\"deleted\":true}";
    const char *bundle = "{\"runtime_abi\":2,\"hosts\":[\"api.example.com\"],\"interval_seconds\":300,"
        "\"script\":\"return function() return {} end\"}";
    unsigned capacity = management_account_limit();
    unsigned last = capacity - 1;

    /* Fixed provider paths do not prove identity when modern metadata is missing. */
    save_account_fixture(3, MANAGEMENT_RECORD_CREDENTIALS, 1, legacy_value);
    check_error(list, "RECORD_CORRUPT");
    account_put("antigravity", 0, "antigravity", "Fixture", true, false, "RECORD_CORRUPT");
    record_read_status_t status = RECORD_MISSING;
    cJSON *record = management_record_store_read_checked(3, MANAGEMENT_RECORD_ACCOUNT, &status);
    assert(!record && status == RECORD_MISSING);
    char legacy_path[128];
    path(legacy_path, 3, MANAGEMENT_RECORD_CREDENTIALS, "a");
    assert_account_fixture_file(legacy_path);
    remove_account_fixture_file(legacy_path);
    reload_account_directory_fixture();

    char cards_tmp[128];
    path(cards_tmp, last, MANAGEMENT_RECORD_CARDS, "tmp");
    set_fixture_file(cards_tmp, "incomplete card write");
    check_error(page, "RECORD_CORRUPT");
    account_put("unrelated", 0, "codex", "Unknown slot", true, false, "RECORD_CORRUPT");
    assert_account_fixture_file(cards_tmp);
    remove_account_fixture_file(cards_tmp);
    reload_account_directory_fixture();

    /* A surviving tombstone can be older than the missing metadata of a reused slot. */
    save_account_fixture(last, MANAGEMENT_RECORD_ACCOUNT, 2, deleted);
    save_account_fixture(last, MANAGEMENT_RECORD_ACCOUNT, 3, live);
    save_account_fixture(last, MANAGEMENT_RECORD_CREDENTIALS, 1, credential);
    save_account_fixture(last, MANAGEMENT_RECORD_BUNDLE, 1, bundle);
    char account_a[128], account_b[128], credentials_a[128], bundle_a[128];
    path(account_a, last, MANAGEMENT_RECORD_ACCOUNT, "a");
    path(account_b, last, MANAGEMENT_RECORD_ACCOUNT, "b");
    path(credentials_a, last, MANAGEMENT_RECORD_CREDENTIALS, "a");
    path(bundle_a, last, MANAGEMENT_RECORD_BUNDLE, "a");
    set_fixture_file(cards_tmp, "incomplete card write");
    cJSON_Delete(call(page, true, NULL));
    const char *backup = AQM_RECORD_DIR "/saved-account.fixture";
    int moved = rename(account_a, backup);
    assert(moved == 0);
    /* A live registry cache cannot authorize deleting orphaned files. */
    check_error("{\"op\":\"account.delete\",\"id\":\"fixture_owner\",\"revision\":3}", "RECORD_CORRUPT");
    reload_account_directory_fixture();
    check_error(list, "RECORD_CORRUPT");
    check_error(page, "RECORD_CORRUPT");
    account_put("fixture_owner", 0, "codex", "Duplicate", true, false, "RECORD_CORRUPT");
    check_error("{\"op\":\"account.delete\",\"id\":\"fixture_owner\",\"revision\":3}", "RECORD_CORRUPT");

    set_fixture_file(account_a, "{\"interrupted\":");
    reload_account_directory_fixture();
    check_error(page, "RECORD_CORRUPT");
    account_put("unrelated", 0, "codex", "Unknown slot", true, false, "RECORD_CORRUPT");
    assert_account_fixture_file(account_b);
    assert_account_fixture_file(credentials_a);
    assert_account_fixture_file(bundle_a);
    assert_account_fixture_file(cards_tmp);

    remove_account_fixture_file(account_a);
    moved = rename(backup, account_a);
    assert(moved == 0);
    /* An intact live copy can recover the known account from a corrupt alternate. */
    set_fixture_file(account_b, "{\"interrupted\":");
    reload_account_directory_fixture();
    cJSON_Delete(call(page, true, NULL));
    int restored = account_lookup("fixture_owner", false);
    assert(restored == (int)last);
    uint32_t revision = 0;
    cJSON *value = management_record(last, MANAGEMENT_RECORD_CREDENTIALS, &revision);
    const char *token = management_json_string(value, "access_token");
    int matches = strcmp(token, "FIXTURE_MODERN_ACCOUNT");
    assert(revision == 1 && matches == 0);
    cJSON_Delete(value);
    assert_account_fixture_file(bundle_a);
    assert_account_fixture_file(cards_tmp);
    remove_account_fixture_file(account_a);
    remove_account_fixture_file(account_b);
    remove_account_fixture_file(credentials_a);
    remove_account_fixture_file(bundle_a);
    remove_account_fixture_file(cards_tmp);
    reload_account_directory_fixture();

    /* With both matching versions present, interrupted explicit deletion can finish. */
    const char *tombstone = "{\"id\":\"fixture_owner\",\"deleted\":true}";
    save_account_fixture(0, MANAGEMENT_RECORD_ACCOUNT, 1, live);
    save_account_fixture(0, MANAGEMENT_RECORD_ACCOUNT, 2, tombstone);
    save_account_fixture(0, MANAGEMENT_RECORD_CREDENTIALS, 1, credential);
    char retained[128];
    path(retained, 0, MANAGEMENT_RECORD_CREDENTIALS, "a");
    cJSON_Delete(call(list, true, NULL));
    query_running = true;
    account_put("reused_fixture", 0, "codex", "New", true, false, "QUERY_BUSY");
    query_running = false;
    assert_account_fixture_file(retained);
    account_put("reused_fixture", 0, "codex", "New", true, true, NULL);
    int reused = account_lookup("reused_fixture", false);
    assert(reused == 0);
    struct stat info;
    int found = stat(retained, &info);
    assert(found != 0 && errno == ENOENT);
    path(account_a, 0, MANAGEMENT_RECORD_ACCOUNT, "a");
    path(account_b, 0, MANAGEMENT_RECORD_ACCOUNT, "b");
    remove_account_fixture_file(account_a);
    remove_account_fixture_file(account_b);
    reload_account_directory_fixture();
    printf("PASS account directory protection and confirmed deletion recovery (%u slots)\n", capacity);
}

static void test_accounts(void) {
 int legacy=account_lookup("antigravity", false);assert(legacy==3&&s_accounts[legacy].revision==1);
 uint32_t legacy_rev=0;cJSON *legacy_creds=management_record(legacy,1,&legacy_rev);assert(legacy_rev==1&&!strcmp(management_json_string(legacy_creds,"access_token"),"LEGACY_SECRET"));cJSON_Delete(legacy_creds);
 account_put("antigravity",1,"antigravity","migrated@example.com",true,true,NULL);
 check_error("{\"op\":\"record.put\",\"id\":\"acc_new\",\"kind\":\"credentials\",\"revision\":0,\"value\":{\"access_token\":\"NO_METADATA\"}}","INVALID_RECORD");
 account_put("../bad",0,"codex","bad",true,false,"INVALID_ACCOUNT");
 account_put("acc_work",0,"codex","work@example.com",true,true,NULL);
 account_put("acc_home",0,"codex","home@example.com",true,true,NULL);
 fail_sync=1;account_put("acc_home",1,"codex","lost@example.com",true,false,"STORAGE_WRITE_FAILED");fail_sync=0;
 int home = account_lookup("acc_home", false);
 int persisted_name = strcmp(s_accounts[home].account_name, "home@example.com");
 assert(s_accounts[home].revision == 1 && persisted_name == 0);
 cJSON_Delete(call("{\"op\":\"credential.copy_static\",\"id\":\"acc_work\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"work-key\",\"value\":{\"access_token\":\"WORK_SECRET\"}}",true,NULL));
 cJSON_Delete(call("{\"op\":\"credential.copy_static\",\"id\":\"acc_home\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"home-key\",\"value\":{\"access_token\":\"HOME_SECRET\"}}",true,NULL));
 int work = account_lookup("acc_work", false);
 assert(work >= 0 && home >= 0 && work != home);
 uint32_t rev; cJSON *creds=management_record(work,1,&rev);assert(rev==1&&!strcmp(management_json_string(creds,"access_token"),"WORK_SECRET"));cJSON_Delete(creds);
 creds=management_record(home,1,&rev);assert(rev==1&&!strcmp(management_json_string(creds,"access_token"),"HOME_SECRET"));cJSON_Delete(creds);
 char *list=handler("{\"op\":\"account.list\"}");assert(strstr(list,"work@example.com")&&!strstr(list,"SECRET"));free(list);
 account_put("acc_work",0,"codex","overwrite",true,false,"REVISION_CONFLICT");
 account_put("acc_work",1,"claude","overwrite",true,false,"PROVIDER_IMMUTABLE");
 query_running=true;check_error("{\"op\":\"account.delete\",\"id\":\"acc_work\",\"revision\":1}","QUERY_BUSY");query_running=false;
 check_error("{\"op\":\"account.delete\",\"id\":\"acc_work\",\"revision\":0}","REVISION_CONFLICT");
 cJSON_Delete(call("{\"op\":\"account.delete\",\"id\":\"acc_work\",\"revision\":1}",true,NULL));
 reset_account_reads();
 memset(s_accounts, 0, management_account_limit() * sizeof(*s_accounts));
 cJSON_Delete(call("{\"op\":\"account.list\"}",true,NULL));
 int deleted = account_lookup("acc_work", false);
 assert(deleted == -1);
 account_put("acc_reused",0,"codex","new@example.com",true,true,NULL);
 int reused=account_lookup("acc_reused", false); assert(reused==work);assert(management_record(reused,1,&rev)==NULL&&rev==0);
 char mask_put[512];
 snprintf(mask_put, sizeof(mask_put), "{\"op\":\"account.put\",\"id\":\"acc_reused\",\"revision\":%u,\"value\":{\"id\":\"acc_reused\",\"provider\":\"codex\",\"account_name\":\"new@example.com\",\"device_display_name\":\"n*w@example.com\",\"remark\":\"new@example.com\",\"enabled\":true}}",
          (unsigned)s_accounts[reused].revision);
 cJSON *masked = call(mask_put, true, NULL);
 cJSON_Delete(masked);
 reset_account_reads();
 cJSON *listed = call("{\"op\":\"account.list\"}", true, NULL);
 cJSON_Delete(listed);
 const char *display_name = management_account_display_name(&s_accounts[reused]);
 const char *display_remark = management_account_display_remark(&s_accounts[reused]);
 int name_matches = strcmp(display_name, "n*w@example.com");
 int remark_matches = strcmp(display_remark, display_name);
 int identity_matches = strcmp(s_accounts[reused].account_name, "new@example.com");
 assert(name_matches == 0 && remark_matches == 0 && identity_matches == 0);
 account_put("acc_reused",s_accounts[reused].revision,"codex","new@example.com",true,true,NULL);
 display_name = management_account_display_name(&s_accounts[reused]);
 name_matches = strcmp(display_name, "new@example.com");
 assert(name_matches == 0 && !s_accounts[reused].has_device_display_name);
 puts("PASS account display name: persisted override, original identity retained, omission restores original");
 unsigned limit = management_account_limit();
 assert(limit == AQM_ACCOUNT_LIMIT_STANDARD);
 unsigned count=0;for(unsigned i=0;i<limit;i++)if(s_accounts[i].present)count++;
 for(unsigned i=count;i<limit;i++) {char id[32];snprintf(id,sizeof(id),"acc_%u",i);account_put(id,0,"codex","same@example.com",true,true,NULL);}
 account_put("acc_overflow",0,"codex","overflow",true,false,"ACCOUNT_LIMIT");
 storage=false;check_error("{\"op\":\"account.list\"}","STORAGE_UNAVAILABLE");storage=true;
 puts("PASS accounts: metadata first, same-provider credential isolation, CAS, immutable provider, running delete guard, tombstone reload, safe slot reuse, 16-account cap, no auto storage initialization");
}
static void test_query_envelope(void) {
 test_report=cJSON_CreateObject();cJSON *data=cJSON_AddObjectToObject(test_report,"data"),*metrics=cJSON_AddArrayToObject(data,"metrics");
 char payload[97];memset(payload,'x',96);payload[96]=0;
 for(unsigned i=0;i<32;i++) {char tag[16];snprintf(tag,sizeof(tag),"quota_%u",i);cJSON *m=cJSON_CreateObject();cJSON_AddStringToObject(m,"tag",tag);
  const char *fields[]={"label","value","unit","reset_at","status","pool","window"};
  for(unsigned j=0;j<7;j++)cJSON_AddStringToObject(m,fields[j],payload);cJSON_AddItemToArray(metrics,m);}
 char *large=malloc(20001);assert(large);memset(large,'x',20000);large[20000]=0;
 cJSON *evidence=cJSON_AddObjectToObject(test_report,"evidence"),*layout=cJSON_AddObjectToObject(test_report,"layout");
 cJSON_AddStringToObject(evidence,"large",large);cJSON_AddStringToObject(layout,"large",large);free(large);
 cJSON *r=call("{\"op\":\"query.result\",\"id\":\"acc_home\"}",true,NULL);char *encoded=cJSON_PrintUnformatted(r);assert(encoded&&strlen(encoded)<=AQM_MESSAGE_MAX);free(encoded);
 cJSON *result=cJSON_GetObjectItemCaseSensitive(r,"result");assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result,"layout_omitted")));
 assert(!strcmp(management_json_string(result,"evidence_error"),"RESPONSE_LIMIT"));assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(result,"data"),"metrics"))==32);
 cJSON_Delete(r);cJSON_Delete(test_report);test_report=NULL;
 puts("PASS query envelope: all32metrics preserved, optional evidence/layout omitted explicitly, HID message bound");
}
static void test_ownership_and_display(void){
 const char *transfer="{\"op\":\"credential.transfer\",\"id\":\"acc_home\",\"revision\":1,\"transfer_id\":\"stable-transfer\",\"value\":{\"access_token\":\"AT_OLD\",\"refresh_token\":\"RT_OLD\",\"expires_at\":100}}";
 cJSON_Delete(call(transfer,true,NULL));
 int slot=account_lookup("acc_home", false);cJSON *rotation=cJSON_Parse("{\"access_token\":\"AT_NEW\",\"refresh_token\":\"RT_NEW\",\"expires_at\":200}");assert(management_commit(slot,1,2,rotation));cJSON_Delete(rotation);
 cJSON_Delete(call(transfer,true,NULL));uint32_t rev=0;cJSON *stored=management_record(slot,1,&rev);assert(rev==3&&!strcmp(management_json_string(stored,"refresh_token"),"RT_NEW"));cJSON_Delete(stored);
 cJSON *r=call("{\"op\":\"credential.access\",\"id\":\"acc_home\"}",true,NULL);char *wire=cJSON_PrintUnformatted(r);assert(strstr(wire,"AT_NEW")&&!strstr(wire,"RT_NEW")&&!strstr(wire,"refresh_token"));free(wire);cJSON_Delete(r);
 check_error("{\"op\":\"record.put\",\"id\":\"acc_home\",\"kind\":\"credentials\",\"revision\":3,\"value\":{\"access_token\":\"PC_STALE\"}}","USE_CREDENTIAL_HANDOFF");
 check_error("{\"op\":\"credential.copy_static\",\"id\":\"acc_home\",\"device_id\":\"AQM-000102030405\",\"revision\":3,\"transfer_id\":\"other\",\"value\":{\"access_token\":\"PC_STALE\"}}","DEVICE_REFRESH_TOKEN_PROTECTED");
 check_error("{\"op\":\"credential.transfer\",\"id\":\"acc_home\",\"revision\":3,\"transfer_id\":\"other\",\"value\":{\"access_token\":\"PC_STALE\"}}","INVALID_VALUE");
 cJSON_Delete(call("{\"op\":\"display.put\",\"revision\":0,\"value\":{\"order\":[\"acc_home\",\"codex\"],\"home_left\":\"codex\",\"home_right\":\"acc_home\"}}",true,NULL));
 management_home_order_t order = {0};
 management_account_t view[AQM_ACCOUNT_MAX] = {0};
 bool collected = management_home_snapshot(view, &order, 0);
 int codex = account_lookup("codex", false);
 assert(collected && order.count >= 4 && order.slots[0] == (unsigned)codex && order.slots[1] == (unsigned)slot);
 management_home_order_t original = order;
 storage = false;
 management_busy = true;
 collected = management_home_snapshot(view, &order, 0);
 int unchanged = memcmp(&order, &original, sizeof(order));
 assert(!collected && unchanged == 0);
 management_busy = false;
 collected = management_home_snapshot(view, &order, 0);
 unchanged = memcmp(&order, &original, sizeof(order));
 assert(collected && unchanged == 0);
 storage = true;
 collected = management_home_snapshot(view, &order, 0);
 unchanged = memcmp(&order, &original, sizeof(order));
 assert(collected && unchanged == 0);
 puts("PASS homepage: page two retains both accounts through storage and management contention");
 check_error("{\"op\":\"display.put\",\"revision\":0,\"value\":{\"order\":[],\"home_left\":null,\"home_right\":null}}","REVISION_CONFLICT");
 r=call("{\"op\":\"display.get\"}",true,NULL);assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r,"result"),"revision")->valuedouble==1);cJSON_Delete(r);
 puts("PASS ownership/display: ACK loss recovery after rotation, AT snapshot never exports RT, stale PC AT protected, independent display CAS persistence");
}
static void test_storage_admission(void) {
 extern uint64_t aqm_test_free_bytes;
 const char *put="{\"op\":\"display.put\",\"revision\":1,\"value\":{\"order\":[],\"home_left\":null,\"home_right\":null}}";
 cJSON *before=call("{\"op\":\"display.get\"}",true,NULL);
 aqm_test_free_bytes=65536;
 check_error(put,"STORAGE_FULL");
 cJSON *after=call("{\"op\":\"display.get\"}",true,NULL);
 assert(cJSON_Compare(cJSON_GetObjectItemCaseSensitive(before,"result"),cJSON_GetObjectItemCaseSensitive(after,"result"),true));
 cJSON_Delete(before);cJSON_Delete(after);
 aqm_test_free_bytes=1024*1024;
 cJSON *accepted=call(put,true,NULL);
 assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(accepted,"result"),"revision"))==2);
 cJSON_Delete(accepted);
 puts("PASS storage admission: real save path reserves 64KiB, STORAGE_FULL retains old revision/content, restored capacity permits atomic commit");
}
static void test_storage_reclaim(void) {
 extern uint64_t aqm_test_free_bytes;
 /* The account-limit test leaves a fresh disposable account in the last slot. */
 unsigned slot = management_account_limit() - 1;
 assert(s_accounts[slot].present && s_accounts[slot].revision == 1);
 char gc_id[49];snprintf(gc_id,sizeof(gc_id),"%s",s_accounts[slot].id);
 uint32_t revision=s_accounts[slot].revision;
 cJSON *secret=cJSON_Parse("{\"access_token\":\"RECLAIM_SECRET\"}");
 assert(management_record_store_save(slot,1,1,secret));cJSON_Delete(secret);
 /* A successful first write of the second registry copy costs one FAT cluster.
  * Model that actual cluster usage without making the host filesystem pretend
  * to be FAT. This is a reachable state using only admitted ordinary writes. */
 aqm_test_free_bytes=77824;
 account_put(gc_id,revision,"codex","new name",true,true,NULL);revision++;
 aqm_test_free_bytes-=4096;
 account_put(gc_id,revision,"codex","blocked",true,false,"STORAGE_FULL");
 char request[160];snprintf(request,sizeof(request),"{\"op\":\"account.delete\",\"id\":\"%s\",\"revision\":%u}",gc_id,(unsigned)revision);
 /* Even deletion must retain enough space for its temporary durable record. */
 aqm_test_free_bytes=12287;
 check_error(request,"STORAGE_FULL");
 assert(s_accounts[slot].present&&s_accounts[slot].revision==revision);
 bool exists=false;cJSON *record=management_record_store_read(slot,1,&exists);assert(record&&exists);cJSON_Delete(record);
 /* An ordinary save must not accidentally bypass the reserve for tombstones. */
 aqm_test_free_bytes=73728;
 fail_sync=1;check_error(request,"STORAGE_WRITE_FAILED");fail_sync=0;
 assert(s_accounts[slot].present&&s_accounts[slot].revision==revision);
 record=management_record_store_read(slot,1,&exists);assert(record&&exists);cJSON_Delete(record);
 cJSON *tomb=cJSON_CreateObject();cJSON_AddStringToObject(tomb,"id",gc_id);cJSON_AddBoolToObject(tomb,"deleted",true);
 assert(!management_record_store_save(slot,5,revision+1,tomb));cJSON_Delete(tomb);
 cJSON_Delete(call(request,true,NULL));
 assert(!s_accounts[slot].present);
 exists=false;record=management_record_store_read(slot,1,&exists);assert(!record&&!exists);
 record=management_record_store_read(slot,5,&exists);assert(record&&exists);
 assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(record,"value"),"deleted")));
 cJSON_Delete(record);
 reset_account_reads();
 load_accounts();
 int deleted = account_lookup(gc_id, false);
 assert(deleted == -1);
 /* Ordinary writes still fail until reclaimed clusters are available. */
 account_put("storage_gc",0,"codex","still full",true,false,"STORAGE_FULL");
 aqm_test_free_bytes=1024*1024;
 account_put("storage_gc",0,"codex","reused",true,true,NULL);
 puts("PASS storage reclaim: admitted write reaches low space, ordinary writes stay blocked, failed tombstone preserves files, durable delete reclaims files and survives reload");
}
static void test_config_recovery(void)
{
    storage = false;
    cJSON *status = call("{\"op\":\"status\"}", true, NULL);
    cJSON *result = cJSON_GetObjectItemCaseSensitive(status, "result");
    const char *state = management_json_string(result, "storage_state");
    assert(strcmp(state, "recovery_required") == 0);
    cJSON_Delete(status);

    char request[160];
    snprintf(request, sizeof(request),
             "{\"op\":\"storage.repair.start\",\"mode\":\"rebuild\",\"job\":1,\"confirmation\":\"%s\"}", s_id);
    char *lan_reply = management_dispatch(request, false);
    cJSON *lan = cJSON_Parse(lan_reply);
    const char *lan_error = management_json_string(lan, "error");
    assert(strcmp(lan_error, "USB_REQUIRED") == 0);
    cJSON_Delete(lan);
    free(lan_reply);
    check_error("{\"op\":\"storage.rebuild\"}", "STORAGE_ASYNC_CLIENT_REQUIRED");
    check_error("{\"op\":\"storage.repair.start\",\"confirmation\":\"wrong-id\"}", "CONFIRM_DEVICE_ID");
    assert(rebuild_calls == 0);
    for (unsigned retry = 0; retry < 2; retry++)
    {
        cJSON *started = call(request, true, NULL);
        cJSON *job = cJSON_GetObjectItemCaseSensitive(started, "result");
        const char *running = management_json_string(job, "state");
        assert(strcmp(running, "running") == 0);
        assert(rebuild_calls == 1);
        cJSON_Delete(started);
    }
    bool available = ota_service_power_acquire();
    assert(!available);
    BaseType_t locked = xSemaphoreTake(s_lock, 0);
    assert(locked == pdTRUE);
    cJSON *polled = call("{\"op\":\"storage.repair.status\"}", true, NULL);
    cJSON *job = cJSON_GetObjectItemCaseSensitive(polled, "result");
    const char *running = management_json_string(job, "state");
    assert(strcmp(running, "running") == 0);
    cJSON_Delete(polled);
    xSemaphoreGive(s_lock);
    repair_complete(ESP_OK);
    repair.running = false;
    available = ota_service_power_acquire();
    assert(available);
    ota_service_power_release();
    polled = call("{\"op\":\"storage.repair.status\"}", true, NULL);
    job = cJSON_GetObjectItemCaseSensitive(polled, "result");
    const char *completed = management_json_string(job, "state");
    assert(strcmp(completed, "succeeded") == 0);
    cJSON_Delete(polled);
    storage = true;
}

static void test_geometry_restart(void)
{
    storage = false;
    allow_initialize = true;
    esp_err_t initialized = management_init();
    assert(initialized == ESP_OK);
    unsigned capacity = management_account_limit();
    assert(capacity == AQM_ACCOUNT_LIMIT_STANDARD);
    const char *const operations[] = {
        "{\"op\":\"account.list\"}",
        "{\"op\":\"account.list\",\"offset\":0,\"limit\":8}",
        "{\"op\":\"account.put\",\"id\":\"existing_extended_account\",\"revision\":0}",
        "{\"op\":\"account.delete\",\"id\":\"existing_extended_account\",\"revision\":1}",
        "{\"op\":\"display.get\"}",
        "{\"op\":\"record.get\",\"id\":\"existing_extended_account\",\"kind\":\"bundle\"}",
        "{\"op\":\"query.result\",\"id\":\"existing_extended_account\"}"
    };
    check_error(operations[0], "STORAGE_UNAVAILABLE");
    char request[160];
    snprintf(request, sizeof(request),
             "{\"op\":\"storage.repair.start\",\"mode\":\"initialize\",\"job\":1,\"confirmation\":\"%s\"}", s_id);
    cJSON *started = call(request, true, NULL);
    cJSON_Delete(started);
    assert(repair.running);
    for (unsigned i = 0; i < sizeof(operations) / sizeof(operations[0]); i++)
    {
        check_error(operations[i], "STORAGE_UNAVAILABLE");
    }
    geometry_restart_required = true;
    for (unsigned i = 0; i < sizeof(operations) / sizeof(operations[0]); i++)
    {
        check_error(operations[i], "STORAGE_RESTART_REQUIRED");
    }
    check_error("{\"op\":\"storage.repair.status\"}", "STORAGE_RESTART_REQUIRED");
    repair_complete(ESP_ERR_INVALID_STATE);
    repair.running = false;
    repair.result = ESP_ERR_INVALID_STATE;
    for (unsigned i = 0; i < sizeof(operations) / sizeof(operations[0]); i++)
    {
        check_error(operations[i], "STORAGE_RESTART_REQUIRED");
    }
    check_error(request, "STORAGE_RESTART_REQUIRED");
    check_error("{\"op\":\"storage.repair.status\"}", "STORAGE_RESTART_REQUIRED");
    cJSON *status = call("{\"op\":\"status\"}", true, NULL);
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(status, "result");
    const char *state = management_json_string(result, "storage_state");
    const cJSON *ready = cJSON_GetObjectItemCaseSensitive(result, "storage_ready");
    bool ready_false = cJSON_IsFalse(ready);
    assert(strcmp(state, "restart_required") == 0 && ready_false);
    cJSON_Delete(status);
    puts("PASS management rejects account enumeration and mutation during recovery and reports restart on changed geometry");
}
static void test_card_pair(void)
{
    const char *read = "{\"op\":\"cards.get\",\"id\":\"acc_home\"}";
    const char *save = "{\"op\":\"cards.put\",\"id\":\"acc_home\",\"revision\":0,\"value\":{"
        "\"schema\":\"aqm.layouts/v1\","
        "\"side\":{\"schema\":\"aqm.card/v3\",\"width\":186,\"height\":211,\"widgets\":[]},"
        "\"stack\":{\"schema\":\"aqm.card/v3\",\"width\":382,\"height\":101,\"widgets\":[]}}}";
    const char *invalid = "{\"op\":\"cards.put\",\"id\":\"acc_home\",\"revision\":1,\"value\":{"
        "\"schema\":\"aqm.layouts/v1\","
        "\"side\":{\"schema\":\"aqm.card/v3\",\"width\":186,\"height\":211,\"widgets\":[]},"
        "\"stack\":{\"schema\":\"aqm.card/v3\",\"width\":366,\"height\":66,\"widgets\":[]}}}";
    cJSON *response = call(read, true, NULL);
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
    const cJSON *before = cJSON_GetObjectItemCaseSensitive(result, "value");
    bool missing = cJSON_IsNull(before);
    assert(missing);
    cJSON_Delete(response);
    response = call(save, true, NULL);
    cJSON_Delete(response);
    response = call(save, true, NULL);
    cJSON_Delete(response);
    check_error(invalid, "INVALID_CARD_LAYOUTS");
    response = call(read, true, NULL);
    result = cJSON_GetObjectItemCaseSensitive(response, "result");
    const cJSON *rev = cJSON_GetObjectItemCaseSensitive(result, "revision");
    assert(rev && rev->valueint == 1);
    cJSON_Delete(response);
    int account = account_lookup("acc_home", false);
    assert(account >= 0);
    card_layout_t side = {0}, stack = {0};
    management_card_layout(account, false, &side);
    management_card_layout(account, true, &stack);
    assert(side.valid && side.revision == 1 && side.width == 186);
    assert(stack.valid && stack.revision == 1 && stack.width == 382);
    invalidate_layout(account, true);
    memset(&stack, 0, sizeof(stack));
    management_card_layout(account, true, &stack);
    assert(stack.valid && stack.revision == 1 && stack.width == 382);
    puts("PASS: dual card write is atomic, retry-safe, reloadable and rejects legacy dimensions");
}

static void put_long_account(unsigned slot, unsigned revision, bool enabled, const char *error)
{
    char id[49], name[193], remark[193], display[193];
    snprintf(id, sizeof(id), "extended_account_%030u", slot);
    memset(name, '"', 192);
    name[192] = '\0';
    memset(remark, '\\', 192);
    remark[192] = '\0';
    memset(display, '"', 192);
    display[192] = '\0';
    display[0] = 'D';
    cJSON *request = cJSON_CreateObject();
    cJSON *op = cJSON_AddStringToObject(request, "op", "account.put");
    cJSON *request_id = cJSON_AddStringToObject(request, "id", id);
    cJSON *expected = cJSON_AddNumberToObject(request, "revision", revision);
    cJSON *value = cJSON_AddObjectToObject(request, "value");
    cJSON *value_id = cJSON_AddStringToObject(value, "id", id);
    cJSON *provider = cJSON_AddStringToObject(value, "provider", "codex");
    cJSON *account_name = cJSON_AddStringToObject(value, "account_name", name);
    cJSON *account_remark = cJSON_AddStringToObject(value, "remark", remark);
    cJSON *display_name = cJSON_AddStringToObject(value, "device_display_name", display);
    cJSON *enabled_field = cJSON_AddBoolToObject(value, "enabled", enabled);
    assert(op && request_id && expected && value && value_id && provider && account_name &&
           account_remark && display_name && enabled_field);
    char *body = cJSON_PrintUnformatted(request);
    assert(body);
    cJSON *response = call(body, error == NULL, error);
    cJSON_Delete(response);
    free(body);
    cJSON_Delete(request);
}

static cJSON *paged_account_result(const char *request)
{
    cJSON *response = call(request, true, NULL);
    cJSON *result = cJSON_DetachItemFromObjectCaseSensitive(response, "result");
    assert(result);
    cJSON_Delete(response);
    return result;
}

static void test_extended_accounts(void)
{
    esp_err_t started = management_init();
    assert(started == ESP_OK);
    unsigned capacity = management_account_limit();
    assert(capacity == 32);
    test_account_directory_recovery();
    cJSON *hello_response = paged_account_result("{\"op\":\"hello\"}");
    const cJSON *hello_limit = cJSON_GetObjectItemCaseSensitive(hello_response, "max_accounts");
    const cJSON *capabilities = cJSON_GetObjectItemCaseSensitive(hello_response, "capabilities");
    const cJSON *pager = cJSON_GetObjectItemCaseSensitive(capabilities, "account_list_paged");
    bool paged = cJSON_IsTrue(pager);
    assert(hello_limit && hello_limit->valueint == 32 && paged);
    cJSON_Delete(hello_response);
    for (unsigned slot = 0; slot < capacity; slot++)
    {
        put_long_account(slot, 0, true, NULL);
    }
    put_long_account(capacity, 0, true, "ACCOUNT_LIMIT");
    check_error("{\"op\":\"account.list\"}", "PAGINATION_REQUIRED");
    check_error("{\"op\":\"account.list\",\"offset\":1,\"limit\":16}", "INVALID_PAGE");
    check_error("{\"op\":\"account.list\",\"limit\":17}", "INVALID_PAGE");
    check_error("{\"op\":\"account.list\",\"offset\":0.5}", "INVALID_PAGE");
    const char *first_request = "{\"op\":\"account.list\",\"offset\":0,\"limit\":16}";
    cJSON *page = paged_account_result(first_request);
    const cJSON *first = cJSON_GetObjectItemCaseSensitive(page, "accounts");
    const cJSON *total = cJSON_GetObjectItemCaseSensitive(page, "total");
    const cJSON *next_offset = cJSON_GetObjectItemCaseSensitive(page, "next_offset");
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(page, "revision");
    int first_count = cJSON_GetArraySize(first);
    assert(first_count == 16 && total && total->valueint == 32 && next_offset &&
           next_offset->valueint == 16 && revision);
    char next_page[160];
    snprintf(next_page, sizeof(next_page),
             "{\"op\":\"account.list\",\"offset\":16,\"limit\":16,\"revision\":%.0f}", revision->valuedouble);
    cJSON_Delete(page);

    fail_sync = 1;
    put_long_account(31, 1, false, "STORAGE_WRITE_FAILED");
    fail_sync = 0;
    page = paged_account_result(next_page);
    const cJSON *continuation = cJSON_GetObjectItemCaseSensitive(page, "accounts");
    next_offset = cJSON_GetObjectItemCaseSensitive(page, "next_offset");
    int second_count = cJSON_GetArraySize(continuation);
    bool final = cJSON_IsNull(next_offset);
    assert(second_count == 16 && final);
    for (unsigned i = 0; i < 16; i++)
    {
        const cJSON *item = cJSON_GetArrayItem(continuation, i);
        const cJSON *slot = cJSON_GetObjectItemCaseSensitive(item, "slot");
        const char *name = management_json_string(item, "account_name");
        const char *display = management_json_string(item, "device_display_name");
        size_t name_len = strlen(name);
        size_t display_len = strlen(display);
        assert(slot && slot->valueint == (int)i + 16 && name_len == 192 && display_len == 192);
    }
    cJSON_Delete(page);
    put_long_account(31, 1, false, NULL);
    check_error(next_page, "REVISION_CONFLICT");

    char delete_request[160];
    snprintf(delete_request, sizeof(delete_request),
             "{\"op\":\"account.delete\",\"id\":\"extended_account_%030u\",\"revision\":1}", 17u);
    cJSON *deleted = call(delete_request, true, NULL);
    cJSON_Delete(deleted);
    reset_account_reads();
    memset(s_accounts, 0, capacity * sizeof(*s_accounts));
    page = paged_account_result(first_request);
    total = cJSON_GetObjectItemCaseSensitive(page, "total");
    revision = cJSON_GetObjectItemCaseSensitive(page, "revision");
    assert(total && total->valueint == 31 && revision);
    snprintf(next_page, sizeof(next_page),
             "{\"op\":\"account.list\",\"offset\":16,\"limit\":16,\"revision\":%.0f}", revision->valuedouble);
    cJSON_Delete(page);
    page = paged_account_result(next_page);
    continuation = cJSON_GetObjectItemCaseSensitive(page, "accounts");
    second_count = cJSON_GetArraySize(continuation);
    const cJSON *after_hole = cJSON_GetArrayItem(continuation, 1);
    const cJSON *its_slot = cJSON_GetObjectItemCaseSensitive(after_hole, "slot");
    assert(second_count == 15 && its_slot && its_slot->valueint == 18);
    cJSON_Delete(page);
    put_long_account(capacity, 0, true, NULL);
    check_error(next_page, "REVISION_CONFLICT");
    const char *last_path = management_record_slot_name(31);
    const char *legacy_path = management_record_slot_name(3);
    assert(strcmp(last_path, "slot31") == 0 && strcmp(legacy_path, "antigravity") == 0);
    puts("PASS extended account registry: 32 long accounts, bounded pages, update and deletion, retry and slot reuse");
}

static int run_sync_device(void)
{
    esp_err_t started = management_init();
    if (started != ESP_OK)
    {
        return 1;
    }
    char request[AQM_MESSAGE_MAX + 3];
    for (;;)
    {
        char *line = fgets(request, sizeof(request), stdin);
        if (!line)
        {
            break;
        }
        char *response = handler(line);
        if (!response)
        {
            return 1;
        }
        int sent = puts(response);
        free(response);
        int flushed = fflush(stdout);
        if (sent == EOF || flushed == EOF)
        {
            return 1;
        }
    }
    int read_error = ferror(stdin);
    return read_error ? 1 : 0;
}

int main(int argc, char **argv)
{
    esp_err_t entropy = management_entropy_bootstrap();
    if (entropy != ESP_OK)
    {
        return 1;
    }
    if (argc == 2)
    {
        int sync_mode = strcmp(argv[1], "--sync-device");
        int extended_test = strcmp(argv[1], "--extended-accounts");
        int geometry_test = strcmp(argv[1], "--geometry-restart");
        int missing_namespace = strcmp(argv[1], "--proxy-guard-without-namespace");
        int missing_legacy_key = strcmp(argv[1], "--proxy-legacy-namespace-without-key");
        if (missing_namespace == 0 || missing_legacy_key == 0)
        {
            test_proxy_recovery_boot(missing_legacy_key == 0);
            return 0;
        }
        if (geometry_test == 0)
        {
            test_geometry_restart();
            return 0;
        }
        extended_storage = true;
        if (sync_mode == 0)
        {
            int result = run_sync_device();
            return result;
        }
        if (extended_test == 0)
        {
            test_extended_accounts();
            return 0;
        }
        return 1;
    }
    test_frames();
    test_layout();
    test_records();
    test_power_history();
    test_secure_store();
    test_bundle();
    test_lan_crypto_vector();
    test_evidence();
    test_antigravity_evidence();
    test_accounts();
    test_query_envelope();
    test_ownership_and_display();
    test_card_pair();
    test_storage_admission();
    test_storage_reclaim();
    test_config_recovery();
    test_device_proxy();
    return 0;
}

