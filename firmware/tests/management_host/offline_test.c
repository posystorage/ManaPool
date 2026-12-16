/* Real management storage + query worker + shared Lua, deterministic SDK edges.
 * No network, hardware, user credentials or live scheduler are required. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "unistd.h"
extern uint64_t aqm_test_free_bytes;
static unsigned fail_management_nonblocking;
static const char *unreadable_record;
static const char *recoverable_record;
static const char *observe_commit_record;
static void inspect_pending_cache_commit(void);

#ifdef AQM_COLD_HOME_FRAME_TEST
static int64_t fixture_monotonic_us = 1000000;
static int64_t fixture_storage_ready_us;
static bool drive_worker;
static TickType_t worker_delay;
static jmp_buf worker_wait;
static BaseType_t fixture_query_take(SemaphoreHandle_t semaphore, TickType_t timeout);

static int64_t fixture_timer_time(void)
{
    return fixture_monotonic_us;
}

#define esp_timer_get_time fixture_timer_time
#endif

static BaseType_t fixture_management_take(SemaphoreHandle_t semaphore, uint32_t timeout)
{
    if (timeout == 0 && fail_management_nonblocking)
    {
        fail_management_nonblocking--;
        return 0;
    }
    BaseType_t taken = xSemaphoreTake(semaphore, timeout);
    return taken;
}

static int fixture_record_open(const char *path, int flags, ...)
{
    if (unreadable_record && !strcmp(path, unreadable_record))
    {
        errno = EIO;
        return -1;
    }
    int mode = 0;
    if (flags & O_CREAT)
    {
        va_list arguments;
        va_start(arguments, flags);
        mode = va_arg(arguments, int);
        va_end(arguments);
    }
    int file = open(path, flags, mode);
    return file;
}

static int fixture_record_remove(const char *path)
{
    if (observe_commit_record && !strcmp(path, observe_commit_record))
    {
        inspect_pending_cache_commit();
    }
    int removed = remove(path);
    if (removed == 0 && recoverable_record && !strcmp(path, recoverable_record))
    {
        aqm_test_free_bytes += 4096;
    }
    return removed;
}

#undef open
#define open fixture_record_open
#define remove fixture_record_remove
#define xSemaphoreTake fixture_management_take
#define AQM_RECORD_DIR "offline-records"
/* Exercise the production modules with the fixture's filesystem and lock failures. */
#include "../../components/management/management_json.c"
#include "../../components/management/management_record_store.c"
#include "../../components/management/management_credential.c"
#include "../../components/management/management_cache.c"
#include "../../components/management/management.c"
#undef open
#define open _open
#undef remove
#undef xSemaphoreTake

static esp_http_client_handle_t fixture_http_init(const esp_http_client_config_t *config);
static int fixture_http_perform(esp_http_client_handle_t handle);
static int fixture_http_status(esp_http_client_handle_t handle);
static int fixture_http_cleanup(esp_http_client_handle_t handle);
static time_t simulated_wall_time;
static bool simulated_clock;
static bool fail_query_timestamp;
static bool fail_checkpoint_projection;
static bool fail_query_error_annotation;
static bool fail_compact_parse;
static bool fail_compact_allocation;

static cJSON *fixture_query_number(cJSON *object, const char *key, double value)
{
    if (fail_query_timestamp && !strcmp(key, "queried_at"))
    {
        return NULL;
    }
    cJSON *field = cJSON_AddNumberToObject(object, key, value);
    return field;
}

static cJSON *fixture_query_string(cJSON *object, const char *key, const char *value)
{
    int match = strcmp(key, "error");
    if (fail_query_error_annotation && match == 0)
    {
        return NULL;
    }
    cJSON *field = cJSON_AddStringToObject(object, key, value);
    return field;
}

static bool fixture_checkpoint_capture(const cJSON *data, int64_t queried_at, const char *identity,
                                       const management_account_t *account, uint32_t revision,
                                       management_cache_snapshot_t *snapshot)
{
    bool captured = management_cache_capture(data, queried_at, identity, account, revision, snapshot);
    if (captured && fail_checkpoint_projection)
    {
        cJSON_Delete(snapshot->data);
        snapshot->data = NULL;
    }
    return captured;
}

static cJSON *fixture_checkpoint_capture_card(const card_compact_t *card)
{
    if (fail_checkpoint_projection)
    {
        return NULL;
    }
    cJSON *data = management_cache_capture_card(card);
    return data;
}

static bool fixture_compact_parse(const cJSON *data, card_compact_t *out)
{
    if (fail_compact_parse)
    {
        return false;
    }
    if (fail_compact_allocation)
    {
        const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(data, "metrics");
        int count = cJSON_GetArraySize(metrics);
        if (count > 0 && count != out->data.metric_count)
        {
            return false;
        }
    }
    bool parsed = card_compact_parse(data, out);
    return parsed;
}

static time_t query_fixture_time(time_t *out)
{
    time_t now = simulated_clock ? simulated_wall_time : time(NULL);
    if (out)
    {
        *out = now;
    }
    return now;
}
#define CONFIG_PM_ENABLE 1
#define ESP_PM_NO_LIGHT_SLEEP 1
#define ESP_LOGE(...) ((void)0)
typedef int esp_pm_lock_handle_t;
static bool fixture_query_guard;

static esp_err_t esp_pm_lock_create(int type, int argument, const char *name, esp_pm_lock_handle_t *out)
{
    assert(type == ESP_PM_NO_LIGHT_SLEEP && !argument && name);
    *out = 1;
    return ESP_OK;
}

static esp_err_t esp_pm_lock_acquire(esp_pm_lock_handle_t handle)
{
    assert(handle && !fixture_query_guard);
    fixture_query_guard = true;
    return ESP_OK;
}

static esp_err_t esp_pm_lock_release(esp_pm_lock_handle_t handle)
{
    assert(handle && fixture_query_guard);
    fixture_query_guard = false;
    return ESP_OK;
}

#define esp_http_client_init fixture_http_init
#define esp_http_client_perform fixture_http_perform
#define esp_http_client_get_status_code fixture_http_status
#define esp_http_client_cleanup fixture_http_cleanup
#define cJSON_AddNumberToObject fixture_query_number
#define cJSON_AddStringToObject fixture_query_string
#define management_cache_capture fixture_checkpoint_capture
#define management_cache_capture_card fixture_checkpoint_capture_card
#define card_compact_parse fixture_compact_parse
#define time query_fixture_time
#ifdef AQM_COLD_HOME_FRAME_TEST
#define xSemaphoreTake fixture_query_take
#endif
#include "../../components/management/query_service.c"
#undef CONFIG_PM_ENABLE
#undef ESP_LOGE
#ifdef AQM_COLD_HOME_FRAME_TEST
#undef xSemaphoreTake
#undef esp_timer_get_time
#endif
#undef management_cache_capture
#undef management_cache_capture_card
#undef card_compact_parse
#undef cJSON_AddNumberToObject
#undef cJSON_AddStringToObject
#undef time
#undef esp_http_client_init
#undef esp_http_client_perform
#undef esp_http_client_get_status_code
#undef esp_http_client_cleanup
#undef assert
#define assert(c) do{if(!(c)){fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#c);exit(3);}}while(0)

#ifdef AQM_COLD_HOME_FRAME_TEST
static BaseType_t fixture_query_take(SemaphoreHandle_t semaphore, TickType_t timeout)
{
    if (drive_worker && semaphore == s_wake)
    {
        worker_delay = timeout;
        longjmp(worker_wait, 1);
    }
    BaseType_t taken = xSemaphoreTake(semaphore, timeout);
    return taken;
}

static TickType_t run_worker_until_wait(void)
{
    drive_worker = true;
    if (setjmp(worker_wait) == 0)
    {
        worker(NULL);
    }
    drive_worker = false;
    return worker_delay;
}
#endif

static struct
{
    bool enabled;
    unsigned requests;
    size_t noise_bytes;
    size_t downloaded;
    size_t filtered;
    bool models_unavailable;
    bool summary_unavailable;
    bool organization_usage;
    const char *responses[AQM_MAX_HTTP_REQUESTS];
    bool override_response;
    bool empty_json_body;
    bool complete_headers;
    bool expire_after_headers;
    bool observe_power, permitted, low_power, expect_wait;
    const char *post_body;
    unsigned detached;
    bool fail_body_write;
    bool incomplete, persistent, disconnected, prepare_failure;
    unsigned clients, closed, cleared, prepared;
    bool host_header, agent_header, auth_header;
    int status;
    esp_err_t result;
    esp_http_client_config_t config;
} http_fixture;

static esp_http_client_handle_t fixture_http_init(const esp_http_client_config_t *config)
{
    if (!http_fixture.enabled)
    {
        return NULL;
    }
    http_fixture.config = *config;
    http_fixture.clients++;
    http_fixture.host_header = true;
    http_fixture.agent_header = true;
    http_fixture.auth_header = false;
    return &http_fixture;
}

static int fixture_http_status(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    if (http_fixture.override_response)
    {
        return http_fixture.status;
    }
    return 200;
}

static int fixture_http_cleanup(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    http_fixture.post_body = NULL;
    http_fixture.closed++;
    context_t *query = http_fixture.config.user_data;
    if (query->selector)
    {
        http_fixture.downloaded = aqm_select_received(query->selector);
        http_fixture.filtered = aqm_select_output_size(query->selector);
    }
    return ESP_OK;
}

static esp_err_t fixture_http_feed(esp_http_client_handle_t handle, const char *bytes, int length)
{
    esp_http_client_event_t response = {
        .event_id = HTTP_EVENT_ON_DATA,
        .user_data = http_fixture.config.user_data,
        .client = handle,
        .data = (void *)bytes,
        .data_len = length,
    };
    esp_err_t result = http_fixture.config.event_handler(&response);
    return result;
}

static int fixture_http_perform(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    unsigned step = http_fixture.requests++;
    if (http_fixture.observe_power)
    {
        assert(fixture_query_guard && !http_fixture.low_power);
        assert(http_fixture.host_header && http_fixture.agent_header && http_fixture.auth_header);
        assert(http_fixture.config.disable_auto_redirect && http_fixture.config.max_authorization_retries == -1);
        esp_http_client_event_t sent = {
            .event_id = HTTP_EVENT_HEADERS_SENT,
            .user_data = http_fixture.config.user_data,
            .client = handle,
        };
        esp_err_t sent_result = http_fixture.config.event_handler(&sent);
        assert(sent_result == ESP_OK);
        if (http_fixture.post_body)
        {
            assert(fixture_query_guard && !http_fixture.low_power);
            if (http_fixture.fail_body_write)
            {
                return ESP_ERR_HTTP_WRITE_DATA;
            }
            manapool_http_body_sent(http_fixture.config.event_handler, sent.user_data);
        }
        assert(http_fixture.low_power == http_fixture.expect_wait && fixture_query_guard != http_fixture.expect_wait);
        if (!http_fixture.override_response)
        {
            esp_http_client_event_t reply = {
                .event_id = HTTP_EVENT_ON_HEADERS_COMPLETE,
                .user_data = http_fixture.config.user_data,
                .client = handle,
            };
            esp_err_t result = http_fixture.config.event_handler(&reply);
            assert(result == ESP_OK && fixture_query_guard && !http_fixture.low_power);
        }
    }
    if (http_fixture.responses[0])
    {
        assert(step < AQM_MAX_HTTP_REQUESTS && http_fixture.responses[step]);
        const char *body = http_fixture.responses[step];
        size_t length = strlen(body);
        esp_err_t accepted = fixture_http_feed(handle, body, (int)length);
        return accepted;
    }
    if (http_fixture.organization_usage)
    {
        const char *paths[] = {
            "https://api.openai.com/v1/organization/costs?",
            "https://api.openai.com/v1/organization/usage/completions?"
        };
        const char *values[] = {
            "{\"amount\":{\"value\":1234.56,\"currency\":\"usd\"}}",
            "{\"input_tokens\":1234567890,\"output_tokens\":98765432,\"num_model_requests\":12345}"
        };
        assert(step < 2);
        size_t prefix = strlen(paths[step]);
        int endpoint = strncmp(http_fixture.config.url, paths[step], prefix);
        assert(endpoint == 0);
        char body[256];
        int length = snprintf(body, sizeof(body),
                              "{\"data\":[{\"start_time\":1790812800,\"end_time\":1790899200,"
                              "\"results\":[%s]}],\"has_more\":false}", values[step]);
        assert(length > 0 && (size_t)length < sizeof(body));
        esp_err_t sent = fixture_http_feed(handle, body, length);
        return sent;
    }
    if (http_fixture.override_response)
    {
        assert(http_fixture.config.max_authorization_retries == -1);
        if (http_fixture.complete_headers)
        {
            esp_http_client_event_t headers = {
                .event_id = HTTP_EVENT_ON_HEADERS_COMPLETE,
                .user_data = http_fixture.config.user_data,
                .client = handle,
            };
            esp_err_t reported = http_fixture.config.event_handler(&headers);
            assert(reported == ESP_OK);
            if (http_fixture.observe_power)
            {
                assert(fixture_query_guard && !http_fixture.low_power);
            }
            if (http_fixture.status == 401)
            {
                const char incomplete_body[] = "{\"error\":";
                esp_err_t accepted = fixture_http_feed(handle, incomplete_body,
                                                       (int)sizeof(incomplete_body) - 1);
                assert(accepted == ESP_OK);
            }
        }
        if (http_fixture.expire_after_headers)
        {
            context_t *query = http_fixture.config.user_data;
            query->deadline = 0;
        }
        if (http_fixture.empty_json_body)
        {
            esp_err_t accepted = fixture_http_feed(handle, "{}", 2);
            assert(accepted == ESP_OK);
        }
        return http_fixture.result;
    }
    const char *const endpoints[] = {
        "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
        "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
        "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
    };
    assert(step < sizeof(endpoints) / sizeof(endpoints[0]));
    int matches = strcmp(http_fixture.config.url, endpoints[step]);
    assert(matches == 0);
    esp_err_t result;
    if (step == 0)
    {
        result = fixture_http_feed(handle, "{}", 2);
        return result;
    }
    if (step == 2)
    {
        if (http_fixture.summary_unavailable)
        {
            return ESP_ERR_HTTP_CONNECT;
        }
        const char *summary = http_fixture.models_unavailable ?
            "{\"groups\":[{\"buckets\":[{\"bucketId\":\"gemini-weekly\",\"remainingFraction\":0.63}]}]}" :
            "{\"groups\":[{\"buckets\":[{\"bucketId\":\"gemini-weekly\",\"remainingFraction\":0.75}]}]}";
        int size = (int)strlen(summary);
        result = fixture_http_feed(handle, summary, size);
        return result;
    }
    if (http_fixture.models_unavailable)
    {
        return ESP_ERR_HTTP_CONNECT;
    }

    const char prefix[] = "{\"models\":{\"m\":{\"displayName\":\"Fixture model\",\"quotaInfo\":{\"remainingFraction\":0.4},\"modelExperiments\":\"";
    const char suffix[] = "\"}}}";
    char chunk[2048];
    memset(chunk, 'x', sizeof(chunk));
    context_t *query = http_fixture.config.user_data;
    assert(query->selector && !query->body);
    result = fixture_http_feed(handle, prefix, (int)sizeof(prefix) - 1);
    size_t remaining = http_fixture.noise_bytes;
    while (remaining != 0 && result == ESP_OK)
    {
        size_t count = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        result = fixture_http_feed(handle, chunk, (int)count);
        remaining -= count;
    }
    if (result == ESP_OK)
    {
        result = fixture_http_feed(handle, suffix, (int)sizeof(suffix) - 1);
    }
    return result;
}
static bool storage=true;
static unsigned leases;
static network_state_t net_state=NET_CONNECTED;
static bool offline_activation_available;
static bool leave_offline_after_check;
static size_t alloc_count, fail_alloc;
static void *fault_malloc(size_t n)
{
    alloc_count++;
    if (alloc_count == fail_alloc)
    {
        errno = ENOMEM;
        return NULL;
    }
    void *memory = malloc(n);
    return memory;
}
network_snapshot_t network_snapshot(void){network_snapshot_t s={0};s.state=net_state;return s;}
bool network_query_ready(void){return net_state==NET_CONNECTED;}
esp_err_t network_query_power_acquire(void)
{
    return ESP_OK;
}
void network_query_power_release(void)
{
    http_fixture.low_power = false;
}
bool network_query_wait_begin(void)
{
    http_fixture.low_power = http_fixture.permitted;
    return http_fixture.low_power;
}
void network_query_wait_end(void)
{
    http_fixture.low_power = false;
}
void network_set_query_ready_callback(void (*callback)(void)){(void)callback;}
bool network_offline_activation_available(void)
{
    bool available = offline_activation_available;
    if (leave_offline_after_check)
    {
        offline_activation_available = false;
        leave_offline_after_check = false;
    }
    return available;
}
void card_capture_forget(unsigned id){(void)id;}
void card_capture_show(unsigned id, bool candidate, card_status_icon_t icon)
{
  (void)id;
  (void)candidate;
  (void)icon;
}
cJSON *card_capture_get(unsigned id){(void)id;return NULL;}
esp_err_t card_capture_init(void){return ESP_OK;}
esp_err_t lan_service_bootstrap(void)
{
    return ESP_OK;
}

const char *lan_service_pair(uint8_t key[32])
{
    (void)key;
    return "KEY_GENERATION";
}
esp_err_t device_storage_config_begin(uint32_t ms)
{
#ifdef AQM_COLD_HOME_FRAME_TEST
    int64_t until_ready = fixture_storage_ready_us - fixture_monotonic_us;
    int64_t wait_budget = (int64_t)ms * 1000;
    if (until_ready > wait_budget)
    {
        fixture_monotonic_us += wait_budget;
        return ESP_ERR_TIMEOUT;
    }
    if (until_ready > 0)
    {
        fixture_monotonic_us += until_ready;
    }
#else
    (void)ms;
#endif
    if (!storage)
    {
        return ESP_FAIL;
    }
    leases++;
    return ESP_OK;
}
void device_storage_config_end(void){assert(leases);leases--;}
usb_status_t usb_device_status(void)
{
    usb_status_t status = {0};
    return status;
}
void usb_device_set_request_handler(usb_device_request_handler_t h){(void)h;}
device_config_state_t device_storage_config_state(void)
{
    return storage ? DEVICE_CONFIG_READY : DEVICE_CONFIG_RECOVERY_REQUIRED;
}
bool device_storage_config_select_boot_geometry(void)
{
    return false;
}

device_config_repair_t device_storage_config_repair_status(void)
{
    device_config_repair_t status = {0};
    return status;
}
esp_err_t device_storage_config_repair_start(uint32_t job, bool rebuild, void (*complete)(esp_err_t))
{
    (void)job;
    (void)rebuild;
    (void)complete;
    return ESP_FAIL;
}
void usb_device_debug_write(const char *s){(void)s;}
static cJSON *command_ok(const char *request)
{
    char *response = management_dispatch(request, true);
    assert(response);
    cJSON *result = cJSON_Parse(response);
    free(response);
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(result, "ok");
    bool success = cJSON_IsTrue(ok);
    if (!success)
    {
        cJSON *command = cJSON_Parse(request);
        fprintf(stderr, "Unexpected operation failure: %s %s\n", management_json_string(command, "op"), management_json_string(result, "error"));
        cJSON_Delete(command);
    }
    assert(success);
    return result;
}
static void command_error(const char *request, bool physical, const char *expected);
static void finish_scheduled(unsigned id, bool candidate, uint32_t job)
{
    /* Same dequeue transition as worker(), with scheduling held deterministic. */
    assert(s_slots[id].pending);
    s_slots[id].pending = false;
    s_slots[id].running = true;
    s_busy = true;
    query_transport_diagnostic_t diagnostic = s_slots[id].transport_diagnostic;
    unsigned max_http_requests = s_slots[id].max_http_requests;
    execute_query_job(id, candidate, false, job, false, diagnostic, max_http_requests);
}
static void reset_query_worker(void)
{
    unsigned limit = management_account_limit();
    for (unsigned i = 0; i < limit; i++)
    {
        cJSON_free(s_slots[i].report_json);
        cJSON_Delete(s_slots[i].report);
        cJSON_Delete(s_slots[i].checkpoint.data);
        card_compact_clear(&s_slots[i].card);
    }
    free(s_storage);
    s_storage = NULL;
    s_slots = NULL;
    s_mutex = NULL;
    s_jobs = 0;
    s_busy = s_paused = false;
}
static void simulate_reboot(void)
{
    reset_query_worker();
    memset(s_account_slots, 0, sizeof(s_account_slots));
    memset(s_account_retry_at, 0, sizeof(s_account_retry_at));
    unsigned limit = management_account_limit();
    memset(s_accounts, 0, limit * sizeof(*s_accounts));
    esp_err_t initialized = query_service_init();
    assert(initialized == ESP_OK);
}
static cJSON *read_checkpoint(unsigned id, uint32_t *revision)
{
    management_cache_restore_t loaded;
    management_cache_status_t status = management_cache_load(id, &loaded, 0);
    *revision = loaded.bundle_revision;
    assert(status != MANAGEMENT_CACHE_OK || loaded.data != NULL);
    assert(status != MANAGEMENT_CACHE_ABSENT || loaded.data == NULL);
    return loaded.data;
}

static bool checkpoint_fixture(const cJSON *report, const char *identity,
                               const management_account_t *account, uint32_t revision,
                               management_cache_snapshot_t *snapshot)
{
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(report, "data");
    const cJSON *when = cJSON_GetObjectItemCaseSensitive(report, "queried_at");
    double queried_at = cJSON_GetNumberValue(when);
    bool captured = management_cache_capture(data, (int64_t)queried_at, identity, account, revision, snapshot);
    return captured;
}
static bool write_checkpoint(unsigned id, uint32_t revision, const cJSON *report)
{
    record_read_status_t state = RECORD_MISSING;
    cJSON *auth = management_record_store_read_checked(id, 1, &state);
    const cJSON *credentials = cJSON_GetObjectItemCaseSensitive(auth, "value");
    char identity[65] = {0};
    bool bound = management_credential_cache_identity(credentials, identity);
    cJSON_Delete(auth);
    management_cache_snapshot_t snapshot = {0};
    bool captured = bound && checkpoint_fixture(report, identity, &s_accounts[id], revision, &snapshot);
    if (!captured)
    {
        return false;
    }
    uint32_t generation = atomic_load(&s_cache_generation[id]);
    management_cache_status_t status = management_cache_save(id, generation, &snapshot);
    cJSON_Delete(snapshot.data);
    return status == MANAGEMENT_CACHE_OK;
}
static cJSON *make_report(unsigned id,double at,const char *value){
 cJSON *r=cJSON_CreateObject();cJSON_AddBoolToObject(r,"ok",true);cJSON_AddBoolToObject(r,"candidate",false);cJSON_AddStringToObject(r,"source","device_live");cJSON_AddNumberToObject(r,"queried_at",at);cJSON_AddNumberToObject(r,"auth_revision",1);
 cJSON *d=cJSON_AddObjectToObject(r,"data"),*m=cJSON_CreateObject();cJSON_AddStringToObject(m,"tag","balance");cJSON_AddStringToObject(m,"label","Balance");cJSON_AddStringToObject(m,"value",value);cJSON_AddStringToObject(m,"unit","USD");cJSON_AddNumberToObject(m,"period_seconds",18000);cJSON_AddItemToArray(cJSON_AddArrayToObject(d,"metrics"),m);
 cJSON_AddStringToObject(d,"access_token","NEVER_CACHE_THIS");cJSON_AddStringToObject(m,"refresh_token","NEVER_CACHE_THIS");cJSON_AddStringToObject(r,"evidence","NEVER_CACHE_THIS");(void)id;return r;
}
static void seal_allocation_failures(void)
{
    cJSON *value = cJSON_CreateString("synthetic");
    assert(value);
    cJSON_Hooks hooks = {fault_malloc, free};
    alloc_count = 0;
    fail_alloc = 0;
    cJSON_InitHooks(&hooks);
    cJSON *sealed = management_seal(value, "fixture");
    size_t total = alloc_count;
    assert(sealed && total > 2);
    cJSON_Delete(sealed);
    for (size_t i = 1; i <= total; i++)
    {
        alloc_count = 0;
        fail_alloc = i;
        sealed = management_seal(value, "fixture");
        assert(!sealed);
    }
    cJSON_InitHooks(NULL);
    fail_alloc = 0;
    cJSON_Delete(value);
}

static void checkpoint_and_recovery(void){
 cJSON_Delete(command_ok("{\"op\":\"account.put\",\"id\":\"deepseek\",\"revision\":0,\"value\":{\"id\":\"deepseek\",\"provider\":\"deepseek\",\"account_name\":\"test\",\"remark\":\"\",\"enabled\":true}}"));
 cJSON_Delete(command_ok("{\"op\":\"credential.copy_static\",\"id\":\"deepseek\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"deepseek-key\",\"value\":{\"access_token\":\"FAKE_TOKEN\"}}"));
 const char *bundle="{\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,\"script\":\"return function(c) return {metrics={{tag='balance',label='Balance',value=42,unit='USD'}}} end\",\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}";
 cJSON *b=cJSON_Parse(bundle);assert(management_record_store_save(0,4,1,b));cJSON_Delete(b);
 uint32_t job;assert(query_schedule(0,true,&job));finish_scheduled(0,true,job);
 if(!query_candidate_passed(0,1,1)){char *why=cJSON_PrintUnformatted(s_slots[0].report);fprintf(stderr,"%s\n",why?why:"NO REPORT");free(why);}
 assert(query_candidate_passed(0,1,1));uint32_t rev;assert(!read_checkpoint(0,&rev));
 cJSON_Delete(command_ok("{\"op\":\"candidate.activate\",\"id\":\"deepseek\",\"revision\":0,\"candidate_revision\":1,\"account_revision\":1,\"auth_revision\":1,\"deferred\":true}"));
 assert(query_schedule(0,false,&job));finish_scheduled(0,false,job);assert(s_slots[0].card.data.valid&&s_slots[0].card.data.metric_count==1);
 cJSON *cached=read_checkpoint(0,&rev);assert(cached&&rev==1);assert(!strcmp(management_json_string(cached,"status"),"STALE / OFFLINE CACHE"));cJSON_Delete(cached);
 b=cJSON_Parse(bundle);cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(b,"script"),"return function(c) return {metrics={{tag='balance',label='Balance',value=99,unit='USD'}}} end");assert(management_record_store_save(0,4,2,b));cJSON_Delete(b);
 assert(query_schedule(0,true,&job));finish_scheduled(0,true,job);assert(query_candidate_passed(0,2,1));
 cached=read_checkpoint(0,&rev);assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cached,"metrics"),0),"value"))==42);cJSON_Delete(cached);
 simulate_reboot();card_data_t *card=calloc(1,sizeof(*card));query_card(0,card);assert(card->valid&&!strcmp(card->metrics[0].value,"42")&&strstr(card->caption,"STALE"));free(card);
 cJSON *r=query_result(0);assert(!cJSON_GetObjectItemCaseSensitive(r,"ok")&&!cJSON_GetObjectItemCaseSensitive(r,"job")&&!cJSON_GetObjectItemCaseSensitive(r,"source"));assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(r,"requested_job"))==0);cJSON_Delete(r);assert(!query_candidate_passed(0,1,1));
 net_state=NET_ERROR;assert(query_schedule(0,false,&job));finish_scheduled(0,false,job);assert(s_slots[0].card.data.valid&&!strcmp(s_slots[0].card.metrics[0].value,"42")&&strstr(s_slots[0].card.data.caption,"STALE"));net_state=NET_CONNECTED;
 bool exists=false;cJSON *old=management_record_store_read(0,7,&exists);double at=cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(old,"value"),"queried_at"));cJSON_Delete(old);
 r=make_report(0,at+1,"43");assert(write_checkpoint(0,1,r));old=management_record_store_read(0,7,&exists);assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(old,"revision"))==2);cJSON_Delete(old);
 cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(r,"queried_at"),at+2);
 assert(write_checkpoint(0,1,r));
 simulate_reboot();
  assert(s_slots[0].card.data.valid && !s_slots[0].cache_queried_at);
  restore_cache(0);
 assert(s_slots[0].cache_queried_at==(int64_t)at+2 && s_slots[0].cache_interval==60);
 assert(!strcmp(s_slots[0].card.metrics[0].value,"43"));
 assert(s_slots[0].boot_refresh_pending);
 apply_cache_deadline(&s_slots[0], (time_t)at + 22, 10000);
 assert(s_slots[0].due == 0);
 s_slots[0].boot_refresh_pending = false;
 apply_cache_deadline(&s_slots[0], (time_t)at + 22, 10000);
 assert(s_slots[0].due == 50000);
 apply_cache_deadline(&s_slots[0], (time_t)at + 62, 50000);
 assert(s_slots[0].due == 50000);
 s_slots[0].boot_refresh_pending = true;
 cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(r,"queried_at"),at+901);fail_sync=1;assert(!write_checkpoint(0,1,r));fail_sync=0;
 cached=read_checkpoint(0,&rev);assert(!strcmp(management_json_string(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cached,"metrics"),0),"value"),"43"));cJSON_Delete(cached);
 /* Fail each allocation in the entire projection, including object keys and
  * metric attachment. No truncated projection may replace the checkpoint. */
 cJSON_Hooks hooks={fault_malloc,free};alloc_count=0;fail_alloc=0;cJSON_InitHooks(&hooks);
  cJSON *projection=cache_projection(cJSON_GetObjectItemCaseSensitive(r,"data"));assert(projection);size_t allocations=alloc_count;cJSON_Delete(projection);cJSON_InitHooks(NULL);
  cJSON *auth = management_record_store_read(0, 1, &exists);
  const cJSON *credentials = cJSON_GetObjectItemCaseSensitive(auth, "value");
  char identity[65] = {0};assert(management_credential_cache_identity(credentials,identity));
 for(size_t i=1;i<=allocations;i++){
    management_cache_snapshot_t snapshot = {0};
    alloc_count=0;fail_alloc=i;cJSON_InitHooks(&hooks);assert(checkpoint_fixture(r,identity,&s_accounts[0],1,&snapshot));cJSON_InitHooks(NULL);
    assert(snapshot.bundle_revision==1 && !snapshot.data);
    old=management_record_store_read(0,7,&exists);assert(old&&cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(old,"revision"))==3);cJSON_Delete(old);
 }
  cJSON_Delete(auth);
  cJSON *metrics = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r,"data"),"metrics");
  cJSON *extra = cJSON_Parse("{\"tag\":\"optional\",\"label\":\"Optional\",\"status\":\"unavailable\"}");
  bool added = cJSON_AddItemToArray(metrics, extra);
  assert(added);
  assert(write_checkpoint(0,1,r));cJSON_Delete(r);
  cached=read_checkpoint(0,&rev);
  metrics = cJSON_GetObjectItemCaseSensitive(cached,"metrics");
  cJSON *metric = cJSON_GetArrayItem(metrics,0);
  assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(metric,"period_seconds"))==18000);
  extra = cJSON_GetArrayItem(metrics,1);
  assert(!strcmp(management_json_string(extra,"status"),"unavailable"));
  cJSON_Delete(cached);
 FILE *f=fopen("offline-records/deepseek-cache.b","rb");assert(f);char bytes[4096]={0};fread(bytes,1,sizeof(bytes)-1,f);fclose(f);assert(!strstr(bytes,"NEVER_CACHE_THIS")&&!strstr(bytes,"access_token")&&!strstr(bytes,"refresh_token"));
 f=fopen("offline-records/deepseek-cache.b","wb");assert(f);fputs("interrupted",f);fclose(f);simulate_reboot();assert(!strcmp(s_slots[0].card.metrics[0].value,"43"));
 r=make_report(0,at+3000,"future");assert(write_checkpoint(0,1,r));
 cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(r,"queried_at"),at+2000);
 cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r,"data"),"metrics"),0),"value"),"corrected");
 assert(write_checkpoint(0,1,r));cJSON_Delete(r);
 cached=read_checkpoint(0,&rev);assert(!strcmp(management_json_string(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cached,"metrics"),0),"value"),"corrected"));cJSON_Delete(cached);
 fail_sync=1;
 assert(query_schedule(0,false,&job));finish_scheduled(0,false,job);
 assert(s_slots[0].card.data.valid && !strcmp(s_slots[0].card.metrics[0].value,"43") && s_slots[0].checkpoint.data);
 assert(query_quiesce()==ESP_FAIL && !s_paused && s_slots[0].checkpoint.data);
 fail_sync=0;
 assert(query_quiesce()==ESP_OK && s_paused && !s_slots[0].checkpoint.data);
 storage=false;net_state=NET_ERROR;simulate_reboot();
 assert(!s_slots[0].card.data.valid && s_slots[0].cache_restore);
 storage=true;restore_cache(0);
 assert(s_slots[0].card.data.valid && !s_slots[0].cache_restore && !strcmp(s_slots[0].card.metrics[0].value,"42"));
 card=calloc(1,sizeof(*card));query_card(0,card);assert(card->valid && strstr(card->caption,"STALE"));free(card);
 net_state=NET_CONNECTED;
 /* This account's last values survive a changed bundle, but do not defer its query. */
 exists=false;b=management_record_store_read(0,3,&exists);assert(b);assert(management_record_store_save(0,3,2,cJSON_GetObjectItemCaseSensitive(b,"value")));cJSON_Delete(b);simulate_reboot();
  restore_cache(0);
 assert(s_slots[0].card.data.valid && s_slots[0].active_revision==2 && !s_slots[0].cache_queried_at);
 b=management_record_store_read(0,3,&exists);assert(management_record_store_save(0,3,3,cJSON_GetObjectItemCaseSensitive(b,"value")));cJSON_Delete(b);
 r=make_report(0,at+2000,"55");assert(write_checkpoint(0,3,r));cJSON_Delete(r);
 cJSON_Delete(command_ok("{\"op\":\"account.put\",\"id\":\"deepseek\",\"revision\":1,\"value\":{\"id\":\"deepseek\",\"provider\":\"deepseek\",\"account_name\":\"changed\",\"device_display_name\":\"alias\",\"remark\":\"note\",\"enabled\":true}}"));
 simulate_reboot();
 assert(s_slots[0].card.data.valid && !strcmp(s_slots[0].card.metrics[0].value,"55"));
 strcpy(s_accounts[0].id,"reused_slot");assert(!read_checkpoint(0,&rev));strcpy(s_accounts[0].id,"deepseek");
 storage=false;assert(!read_checkpoint(0,&rev));storage=true;
 cJSON_Delete(command_ok("{\"op\":\"credential.copy_static\",\"id\":\"deepseek\",\"device_id\":\"AQM-000102030405\",\"revision\":1,\"transfer_id\":\"replacement-key\",\"value\":{\"api_key\":\"SYNTHETIC\"}}"));
 assert(s_slots[0].card.data.valid && !s_slots[0].cache_queried_at);
 simulate_reboot();
 assert(s_slots[0].card.data.valid && !strcmp(s_slots[0].card.metrics[0].value,"55") && !s_slots[0].cache_queried_at);
 puts("PASS real Lua candidate isolation, active cache on reboot, freshness, write faults and shutdown flush, storage recovery, corrupt-slot fallback, metric validity, whitelist, allocation faults and account binding");
}

static void legacy_cache_migration(void)
{
    cJSON_Delete(command_ok("{\"op\":\"account.put\",\"id\":\"legacy_cache\",\"revision\":0,\"value\":"
        "{\"id\":\"legacy_cache\",\"provider\":\"deepseek\",\"account_name\":\"original\",\"remark\":\"\",\"enabled\":true}}"));
    int id = account_lookup("legacy_cache", false);
    assert(id >= 0);
    cJSON *auth = cJSON_Parse("{\"api_key\":\"synthetic-legacy\"}");
    assert(management_record_store_save(id, 1, 1, auth));
    cJSON_Delete(auth);
    cJSON *bundle = cJSON_Parse("{\"runtime_abi\":2,\"interval_seconds\":60,\"hosts\":[\"api.deepseek.com\"],"
        "\"script\":\"return function(c) return {} end\"}");
    assert(management_record_store_save(id, 3, 1, bundle));
    cJSON_Delete(bundle);
    cJSON *legacy = cJSON_Parse("{\"schema\":\"aqm.cache/v1\",\"id\":\"legacy_cache\",\"provider\":\"deepseek\","
        "\"account_revision\":1,\"bundle_revision\":1,"
        "\"data\":{\"metrics\":[{\"tag\":\"balance\",\"label\":\"Balance\",\"value\":91,\"unit\":\"USD\"}]}}");
    assert(management_record_store_save(id, 7, 1, legacy));
    cJSON_Delete(legacy);

    const char *rename = "{\"op\":\"account.put\",\"id\":\"legacy_cache\",\"revision\":1,\"value\":"
        "{\"id\":\"legacy_cache\",\"provider\":\"deepseek\",\"account_name\":\"renamed\",\"remark\":\"\",\"enabled\":true}}";
    fail_sync = 1;
    command_error(rename, true, "STORAGE_WRITE_FAILED");
    fail_sync = 0;
    assert(s_accounts[id].revision == 1);
    cJSON_Delete(command_ok(rename));
    simulate_reboot();
    assert(s_accounts[id].revision == 2 && s_slots[id].card.data.valid);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "91"));
    assert(s_slots[id].cache_queried_at == 0 && s_slots[id].due == 0);
    assert(!s_slots[id].card.data.updated[0]);
    bool exists = false;
    cJSON *stored = management_record_store_read(id, 7, &exists);
    assert(stored && cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(stored, "revision")) == 2);
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(stored, "value");
    assert(!strcmp(management_json_string(value, "schema"), "aqm.cache/v3"));
    cJSON_Delete(stored);
    puts("PASS legacy cache migration: failed write rolls back, rename preserves values, and unknown age restores display with refresh due");
}
static void settings_recovery(void){
 bool vertical=true;assert(management_settings_load(&vertical)&&!vertical);
 assert(management_settings_save(true));assert(management_settings_load(&vertical)&&vertical);
 assert(management_settings_save(true));bool present=false;cJSON *settings=management_record_store_read(0,8,&present);assert(settings&&cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(settings,"revision"))==1);cJSON_Delete(settings);
 fail_sync=1;assert(!management_settings_save(false));fail_sync=0;assert(management_settings_load(&vertical)&&vertical);
 assert(management_settings_save(false));FILE *f=fopen("offline-records/deepseek-settings.b","wb");assert(f);fputs("broken",f);fclose(f);
 assert(management_settings_load(&vertical)&&vertical);storage=false;assert(!management_settings_save(false)&&!management_settings_load(&vertical));storage=true;
 cJSON_Delete(command_ok("{\"op\":\"account.delete\",\"id\":\"deepseek\",\"revision\":2}"));
 bool exists=false;cJSON *cache=management_record_store_read(0,7,&exists);assert(!cache&&!exists);
 assert(management_settings_load(&vertical)&&vertical);
 assert(leases==0);puts("PASS settings defaults, durable reload, fsync failure and corrupt-slot fallback, unavailable storage, account deletion clears cache but preserves global settings, balanced leases");
}
#define OFFLINE_REQUEST_MAX 192

static void format_offline_activation(char request[OFFLINE_REQUEST_MAX], unsigned bundle_revision,
                                      unsigned candidate_revision, unsigned account_revision,
                                      unsigned auth_revision)
{
    int length = snprintf(request, OFFLINE_REQUEST_MAX,
                          "{\"op\":\"candidate.activate\",\"id\":\"acc_offline\",\"revision\":%u,"
        "\"candidate_revision\":%u,\"account_revision\":%u,\"auth_revision\":%u,\"deferred\":true}",
                          bundle_revision, candidate_revision, account_revision, auth_revision);
    assert(length > 0 && length < OFFLINE_REQUEST_MAX);
}

static void command_error(const char *request, bool physical, const char *expected)
{
    char *response = management_dispatch(request, physical);
    assert(response);
    cJSON *result = cJSON_Parse(response);
    assert(result);
    free(response);
    cJSON *ok = cJSON_GetObjectItemCaseSensitive(result, "ok");
    bool rejected = cJSON_IsFalse(ok);
    assert(rejected);
    const char *error = management_json_string(result, "error");
    int match = strcmp(error, expected);
    if (match != 0)
    {
        fprintf(stderr, "Expected %s, got %s\n", expected, error);
    }
    assert(match == 0);
    cJSON_Delete(result);
}

static void assert_active_bundle(unsigned id, uint32_t expected_revision)
{
    uint32_t revision = 0;
    cJSON *bundle = management_record(id, 3, &revision);
    assert(revision == expected_revision);
    assert((bundle != NULL) == (expected_revision != 0));
    cJSON_Delete(bundle);
}

static void assert_hello_capability(bool physical, bool expected_available)
{
    char *response = management_dispatch("{\"op\":\"hello\"}", physical);
    assert(response);
    cJSON *envelope = cJSON_Parse(response);
    assert(envelope);
    free(response);
    cJSON *result = cJSON_GetObjectItemCaseSensitive(envelope, "result");
    cJSON *capabilities = cJSON_GetObjectItemCaseSensitive(result, "capabilities");
    cJSON *capability = cJSON_GetObjectItemCaseSensitive(capabilities, "offline_bundle_activation");
    cJSON *available = cJSON_GetObjectItemCaseSensitive(result, "offline_activation_available");
    bool supported = cJSON_IsTrue(capability);
    bool advertised = cJSON_IsTrue(available);
    bool boolean = cJSON_IsBool(available);
    assert(supported && boolean && advertised == expected_available);
    cJSON_Delete(envelope);
}

static void assert_unqueried_card(unsigned id)
{
    cJSON *report = query_result(id);
    assert(report);
    cJSON *result = cJSON_GetObjectItemCaseSensitive(report, "ok");
    cJSON *job = cJSON_GetObjectItemCaseSensitive(report, "job");
    cJSON *requested_job = cJSON_GetObjectItemCaseSensitive(report, "requested_job");
    double requested = cJSON_GetNumberValue(requested_job);
    assert(!result && !job && requested == 0);
    cJSON_Delete(report);
    assert(!s_slots[id].card.data.valid && s_slots[id].card.data.metric_count == 0);
}

static void run_automatic_query(unsigned id)
{
    /* Model the production dequeue transition; the real run() rechecks readiness. */
    uint32_t job = ++s_jobs;
    s_slots[id].job = job;
    s_slots[id].running = true;
    s_busy = true;
    execute_query_job(id, false, false, job, true, QUERY_TRANSPORT_DIAGNOSTIC_NONE, 0);
}

static unsigned observed_cache_slot, observed_commits;
static const char *previous_cache_value;
static bool change_context_before_commit;

static void inspect_pending_cache_commit(void)
{
    unsigned id = observed_cache_slot;
    assert(s_slots[id].running && s_slots[id].cache_saving);
    if (previous_cache_value)
    {
        assert(s_slots[id].card.data.valid);
        assert(!strcmp(s_slots[id].card.metrics[0].value, previous_cache_value));
    }
    else
    {
        assert(!s_slots[id].card.data.valid);
    }
    cJSON *report = query_result(id);
    const cJSON *reported = cJSON_GetObjectItemCaseSensitive(report, "job");
    double previous_job = cJSON_GetNumberValue(reported);
    assert(previous_job != s_slots[id].job);
    cJSON_Delete(report);
    if (change_context_before_commit)
    {
        s_slots[id].query_context_generation++;
    }
    observed_commits++;
}

static void cold_checkpoint_durability(void)
{
    cJSON_Delete(command_ok("{\"op\":\"account.put\",\"id\":\"cold_cache\",\"revision\":0,\"value\":"
        "{\"id\":\"cold_cache\",\"provider\":\"deepseek\",\"account_name\":\"Fixture\",\"remark\":\"\",\"enabled\":true}}"));
    cJSON_Delete(command_ok("{\"op\":\"credential.copy_static\",\"id\":\"cold_cache\","
        "\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"cold-cache-fixture\","
        "\"value\":{\"api_key\":\"synthetic\"}}"));
    int account = account_lookup("cold_cache", false);
    assert(account >= 0);
    unsigned id = (unsigned)account;
    cJSON *bundle = cJSON_Parse("{\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,"
        "\"script\":\"return function(c) if c.now==1800000050 then c.fail('HTTP_TRANSPORT') end "
        "return {metrics={{tag='balance',label='Balance',"
        "value=c.now-1800000000,unit='USD'}}} end\"}");
    bool stored = management_record_store_save(id, 3, 1, bundle);
    assert(stored);
    cJSON_Delete(bundle);
    char slot_a[128], slot_b[128];
    path(slot_a, id, 7, "a");
    path(slot_b, id, 7, "b");

    uint64_t normal_free = aqm_test_free_bytes;
    aqm_test_free_bytes = 65536;
    net_state = NET_CONNECTED;
    simulated_clock = true;
    simulated_wall_time = 1800000042;
    fail_query_timestamp = true;
    fail_compact_allocation = true;
    run_automatic_query(id);
    fail_compact_allocation = false;
    assert(!s_slots[id].card.data.valid && !s_slots[id].cache_saved && s_slots[id].checkpoint.data);
    observed_cache_slot = id;
    observe_commit_record = slot_a;
    previous_cache_value = NULL;
    run_automatic_query(id);
    observe_commit_record = NULL;
    fail_query_timestamp = false;
    assert(observed_commits == 1 && s_slots[id].cache_saved);
    cJSON *report = query_result(id);
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(report, "ok");
    const cJSON *when = cJSON_GetObjectItemCaseSensitive(report, "queried_at");
    assert(cJSON_IsTrue(ok) && !when);
    cJSON_Delete(report);

    net_state = NET_ERROR;
    simulated_wall_time = 0;
    simulate_reboot();
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "42"));
    assert(!strcmp(s_slots[id].card.data.updated, "1800000042"));

    aqm_test_free_bytes = normal_free;
    net_state = NET_CONNECTED;
    card_metric_t *live_metrics = s_slots[id].card.metrics;
    simulated_wall_time = 1800000043;
    fail_compact_allocation = true;
    run_automatic_query(id);
    assert(s_slots[id].cache_saved && s_slots[id].card.metrics == live_metrics);
    simulated_wall_time = 1800000044;
    observe_commit_record = slot_a;
    previous_cache_value = "43";
    run_automatic_query(id);
    fail_compact_allocation = false;
    observe_commit_record = NULL;
    assert(observed_commits == 2 && s_slots[id].cache_saved && s_slots[id].card.metrics == live_metrics);

    unreadable_record = slot_a;
    simulate_reboot();
    assert(s_slots[id].enabled && s_slots[id].cache_restore && !s_slots[id].cache_queried_at);
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "43"));
    management_cache_restore_t partial;
    management_cache_status_t cache_status = management_cache_load(id, &partial, 0);
    assert(cache_status == MANAGEMENT_CACHE_RETRY && partial.data && !partial.queried_at);
    cJSON_Delete(partial.data);
    simulated_wall_time = 1800000050;
    run_automatic_query(id);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "43") && s_slots[id].cache_restore);
    unreadable_record = NULL;
    fail_compact_parse = true;
    restore_cache(id);
    fail_compact_parse = false;
    assert(!strcmp(s_slots[id].card.metrics[0].value, "43") && s_slots[id].cache_restore);
    restore_cache(id);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "44") && !s_slots[id].cache_restore);
    assert(!strcmp(s_slots[id].card.data.caption, "STALE / HTTP_TRANSPORT"));
    unreadable_record = slot_a;
    simulate_reboot();
    simulated_wall_time = 1800000045;
    uint32_t job;
    bool queued = query_schedule(id, false, &job);
    assert(queued);
    finish_scheduled(id, false, job);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "43") && s_slots[id].checkpoint.data);
    report = query_result(id);
    assert(!strcmp(management_json_string(report, "error"), "CACHE_NOT_SAVED"));
    cJSON_Delete(report);

    cJSON *older_checkpoint = s_slots[id].checkpoint.data;
    uint32_t older_job = s_slots[id].checkpoint.query_job;
    simulated_wall_time = 1800000046;
    fail_checkpoint_projection = true;
    fail_query_error_annotation = true;
    run_automatic_query(id);
    fail_checkpoint_projection = false;
    fail_query_error_annotation = false;
    assert(s_slots[id].checkpoint.data == older_checkpoint && s_slots[id].checkpoint.query_job == older_job);
    assert(!s_slots[id].cache_saved && !strcmp(s_slots[id].card.metrics[0].value, "43"));
    report = query_result(id);
    ok = cJSON_GetObjectItemCaseSensitive(report, "ok");
    assert(cJSON_IsFalse(ok) && !cJSON_GetObjectItemCaseSensitive(report, "data"));
    cJSON_Delete(report);

    unreadable_record = NULL;
    live_metrics = s_slots[id].card.metrics;
    fail_compact_allocation = true;
    fail_sync = 1;
    bool flushed = flush_cache(id);
    fail_sync = 0;
    assert(!flushed && s_slots[id].checkpoint.data == older_checkpoint);
    assert(s_slots[id].card.metrics == live_metrics && !strcmp(live_metrics[0].value, "43"));
    flushed = flush_cache(id);
    fail_compact_allocation = false;
    assert(flushed && !s_slots[id].cache_saved && !strcmp(s_slots[id].card.metrics[0].value, "45"));
    assert(s_slots[id].card.metrics == live_metrics);
    assert(!strcmp(s_slots[id].card.data.caption, "STALE / CACHE_NOT_SAVED"));
    s_slots[id].cache_restore = true;
    unreadable_record = slot_b;
    restore_cache(id);
    unreadable_record = NULL;
    assert(!strcmp(s_slots[id].card.metrics[0].value, "45"));

    aqm_test_free_bytes = 24576;
    recoverable_record = slot_a;
    fail_sync = 1;
    simulated_wall_time = 1800000046;
    run_automatic_query(id);
    fail_sync = 0;
    recoverable_record = NULL;
    assert(aqm_test_free_bytes == 28672 && s_slots[id].checkpoint.data && !s_slots[id].cache_saved);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "45"));
    FILE *survived = fopen(slot_b, "rb");
    assert(survived);
    fclose(survived);
    flushed = flush_cache(id);
    assert(flushed && s_slots[id].cache_saved && !strcmp(s_slots[id].card.metrics[0].value, "46"));
    FILE *pruned = fopen(slot_b, "rb");
    assert(!pruned);

    fail_checkpoint_projection = true;
    simulated_wall_time = 1800000047;
    run_automatic_query(id);
    fail_checkpoint_projection = false;
    assert(!s_slots[id].checkpoint.data && !s_slots[id].cache_saved);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "46"));
    report = query_result(id);
    const cJSON *failed_to_save = cJSON_GetObjectItemCaseSensitive(report, "cache_checkpoint_saved");
    assert(cJSON_IsFalse(failed_to_save) && !strcmp(management_json_string(report, "error"), "CACHE_NOT_SAVED"));
    cJSON_Delete(report);

    aqm_test_free_bytes = 16384;
    simulated_wall_time = 1800000047;
    run_automatic_query(id);
    assert(management_record_store_capacity_error() && s_slots[id].checkpoint.data && !strcmp(s_slots[id].card.metrics[0].value, "46"));
    report = query_result(id);
    ok = cJSON_GetObjectItemCaseSensitive(report, "ok");
    const cJSON *pending = cJSON_GetObjectItemCaseSensitive(report, "cache_checkpoint_pending");
    const cJSON *uncommitted = cJSON_GetObjectItemCaseSensitive(report, "data");
    assert(cJSON_IsFalse(ok) && cJSON_IsTrue(pending) && !uncommitted);
    cJSON_Delete(report);
    simulate_reboot();
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "46"));

    bool resolved = account_slot_resolved(id);
    assert(resolved);
    reset_query_worker();
    fail_management_nonblocking = 1;
    esp_err_t initialized = query_service_init();
    assert(initialized == ESP_OK && fail_management_nonblocking == 0);
    assert(s_slots[id].enabled && s_slots[id].card.data.valid);
    aqm_test_free_bytes = normal_free;
    simulated_wall_time = 1800000048;
    observe_commit_record = slot_b;
    previous_cache_value = "46";
    change_context_before_commit = true;
    live_metrics = s_slots[id].card.metrics;
    fail_compact_allocation = true;
    run_automatic_query(id);
    fail_compact_allocation = false;
    change_context_before_commit = false;
    observe_commit_record = NULL;
    assert(!s_slots[id].cache_saved && !strcmp(s_slots[id].card.metrics[0].value, "46"));
    assert(s_slots[id].card.metrics == live_metrics);
    report = query_result(id);
    assert(!strcmp(management_json_string(report, "error"), "CACHE_NOT_SAVED"));
    cJSON_Delete(report);
    simulated_clock = false;
    puts("PASS cold cache: commit before publication, C metadata, EIO fallback, low-space reclamation and prior-value protection");
}

static void reclaim_cache_after_revision_skip(void)
{
    int found = account_lookup("cold_cache", false);
    assert(found >= 0);
    unsigned id = (unsigned)found;
    cJSON *usable = cJSON_Parse("{\"schema\":\"aqm.cache/v3\",\"id\":\"cold_cache\",\"provider\":\"deepseek\","
        "\"data\":{\"metrics\":[{\"tag\":\"balance\",\"value\":46,\"unit\":\"USD\"}]}}");
    cJSON *incomplete = cJSON_Parse("{\"schema\":\"aqm.cache/v3\",\"id\":\"cold_cache\",\"provider\":\"deepseek\","
        "\"data\":{\"status\":\"partial\",\"metrics\":[]}}");
    assert(usable && incomplete);
    bool saved_previous = management_record_store_save(id, MANAGEMENT_RECORD_CACHE, 5, usable);
    bool saved_incomplete = management_record_store_save(id, MANAGEMENT_RECORD_CACHE, 6, incomplete);
    cJSON_Delete(usable);
    cJSON_Delete(incomplete);
    assert(saved_previous && saved_incomplete);
    simulate_reboot();
    assert(s_slots[id].card.data.valid && s_slots[id].cache_display_revision == 5);

    char destination[128];
    path(destination, id, MANAGEMENT_RECORD_CACHE, "b");
    uint64_t normal_free = aqm_test_free_bytes;
    aqm_test_free_bytes = 24576;
    recoverable_record = destination;
    net_state = NET_CONNECTED;
    simulated_clock = true;
    simulated_wall_time = 1800000065;
    run_automatic_query(id);
    recoverable_record = NULL;
    assert(aqm_test_free_bytes == 28672 && s_slots[id].cache_saved);
    record_read_status_t status;
    uint32_t latest = 0;
    cJSON *current = management_record_store_read_cache(id, &s_accounts[id], &latest, &status);
    assert(current && status != RECORD_READ_FAILED && latest == 8);
    cJSON_Delete(current);
    simulate_reboot();
    assert(s_slots[id].card.data.valid && s_slots[id].cache_display_revision == 8);
    assert(strcmp(s_slots[id].card.metrics[0].value, "65") == 0);
    aqm_test_free_bytes = normal_free;
    simulated_clock = false;
    puts("PASS low-space cache reclaims incomplete revision 6 beside usable revision 5, and revision 8 survives reboot");
}

static cJSON *make_full_query_report(void)
{
    cJSON *report = cJSON_CreateObject();
    cJSON *data = cJSON_AddObjectToObject(report, "data");
    cJSON *metrics = cJSON_AddArrayToObject(data, "metrics");
    assert(report && data && metrics);
    for (unsigned index = 0; index < 32; index++)
    {
        cJSON *metric = cJSON_CreateObject();
        assert(metric);
        cJSON *value = cJSON_AddNumberToObject(metric, "value", index);
        assert(value);
        bool added = cJSON_AddItemToArray(metrics, metric);
        assert(added);
    }
    cJSON *evidence = cJSON_AddObjectToObject(report, "evidence");
    cJSON *marker = cJSON_AddStringToObject(evidence, "fixture", "synthetic-evidence");
    assert(evidence && marker);
    return report;
}

static void query_report_storage(unsigned id)
{
    cJSON *report = make_full_query_report();
    store_query_report(&s_slots[id], report);
    assert(s_slots[id].report_json && !s_slots[id].report);
    cJSON *first = command_ok("{\"op\":\"query.result\",\"id\":\"acc_offline\"}");
    cJSON *second = command_ok("{\"op\":\"query.result\",\"id\":\"acc_offline\"}");
    bool equal = cJSON_Compare(first, second, true);
    assert(equal);
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(first, "result");
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(result, "data");
    const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(data, "metrics");
    int count = cJSON_GetArraySize(metrics);
    const cJSON *evidence = cJSON_GetObjectItemCaseSensitive(result, "evidence");
    const char *marker = management_json_string(evidence, "fixture");
    int match = strcmp(marker, "synthetic-evidence");
    assert(count == 32 && match == 0);
    cJSON_Delete(first);
    cJSON_Delete(second);
    bool forgotten = query_forget(id);
    assert(forgotten && !s_slots[id].report_json && !s_slots[id].report);
    assert_unqueried_card(id);

    report = make_full_query_report();
    cJSON_Hooks hooks = {fault_malloc, free};
    alloc_count = 0;
    fail_alloc = 1;
    cJSON_InitHooks(&hooks);
    store_query_report(&s_slots[id], report);
    cJSON_InitHooks(NULL);
    fail_alloc = 0;
    assert(!s_slots[id].report_json && s_slots[id].report == report);
    first = query_result(id);
    second = query_result(id);
    equal = cJSON_Compare(first, second, true);
    assert(equal);
    data = cJSON_GetObjectItemCaseSensitive(first, "data");
    metrics = cJSON_GetObjectItemCaseSensitive(data, "metrics");
    count = cJSON_GetArraySize(metrics);
    evidence = cJSON_GetObjectItemCaseSensitive(first, "evidence");
    marker = management_json_string(evidence, "fixture");
    match = strcmp(marker, "synthetic-evidence");
    assert(count == 32 && match == 0);
    cJSON_Delete(first);
    cJSON_Delete(second);

    report = make_full_query_report();
    store_query_report(&s_slots[id], report);
    assert(s_slots[id].report_json && !s_slots[id].report);
    bool begun = query_offline_activation_begin(id);
    assert(begun);
    query_offline_activation_finish(id, 1);
    assert(!s_slots[id].report_json && !s_slots[id].report);
    assert_unqueried_card(id);
    forgotten = query_forget(id);
    assert(forgotten);
    puts("PASS query report: 32 metrics and evidence repeated reads, allocation fallback, forget and offline activation cleanup");
}

static void offline_activation(void)
{
    cJSON *result = command_ok(
        "{\"op\":\"account.put\",\"id\":\"acc_offline\",\"revision\":0,\"value\":{"
        "\"id\":\"acc_offline\",\"provider\":\"deepseek\",\"account_name\":\"offline fixture\","
        "\"remark\":\"\",\"enabled\":true}}");
    cJSON *account = cJSON_GetObjectItemCaseSensitive(result, "result");
    cJSON *revision = cJSON_GetObjectItemCaseSensitive(account, "revision");
    unsigned account_revision = (unsigned)cJSON_GetNumberValue(revision);
    assert(account_revision > 0);
    cJSON_Delete(result);
    int slot = account_lookup("acc_offline", false);
    assert(slot >= 0);
    unsigned id = (unsigned)slot;
    query_report_storage(id);
    result = command_ok(
        "{\"op\":\"record.put\",\"id\":\"acc_offline\",\"kind\":\"candidate\",\"revision\":0,\"value\":{"
        "\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,"
        "\"script\":\"return function(c) return {metrics={{tag='balance',label='Balance',value=73,unit='USD'}}} end\","
        "\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}}");
    cJSON_Delete(result);

    char activation[OFFLINE_REQUEST_MAX];
    format_offline_activation(activation, 0, 1, account_revision, 0);
    net_state = NET_UNCONFIGURED;
    command_error(
        "{\"op\":\"candidate.activate\",\"id\":\"acc_offline\",\"revision\":0,\"candidate_revision\":1}",
        true, "INVALID_ACTIVATION_MODE");
    format_offline_activation(activation, 1, 1, account_revision, 0);
    command_error(activation, true, "REVISION_CONFLICT");
    format_offline_activation(activation, 0, 2, account_revision, 0);
    command_error(activation, true, "REVISION_CONFLICT");
    format_offline_activation(activation, 0, 1, account_revision + 1, 0);
    command_error(activation, true, "REVISION_CONFLICT");
    format_offline_activation(activation, 0, 1, account_revision, 1);
    command_error(activation, true, "REVISION_CONFLICT");
    format_offline_activation(activation, 0, 1, account_revision, 0);
    command_error(activation, true, "CONFIG_OR_AUTH_MISSING");
    assert_active_bundle(id, 0);

    result = command_ok(
        "{\"op\":\"credential.copy_static\",\"id\":\"acc_offline\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"offline-key\","
        "\"value\":{\"api_key\":\"synthetic-host-fixture\"}}");
    cJSON_Delete(result);
    uint32_t job = 0;
    bool scheduled = query_schedule(id, true, &job);
    assert(scheduled);
    format_offline_activation(activation, 0, 1, account_revision, 1);
    command_error(activation, true, "QUERY_BUSY");
    assert_active_bundle(id, 0);
    finish_scheduled(id, true, job);
    bool verified = query_candidate_passed(id, 1, 1);
    assert(!verified);
    cJSON *offline_report = query_result(id);
    const char *query_error = management_json_string(offline_report, "error");
    int match = strcmp(query_error, "NETWORK_UNAVAILABLE");
    assert(match == 0);
    cJSON_Delete(offline_report);

    fail_sync = 1;
    command_error(activation, true, "STORAGE_WRITE_FAILED");
    fail_sync = 0;
    assert_active_bundle(id, 0);
    result = command_ok(activation);
    cJSON_Delete(result);
    assert_active_bundle(id, 1);
    assert_unqueried_card(id);
    command_error(activation, true, "REVISION_CONFLICT");

    simulate_reboot();
    assert_active_bundle(id, 1);
    assert_unqueried_card(id);
    time_t now = time(NULL);
    const char *prerequisite = query_prerequisite_error(now);
    bool ready = prerequisite == NULL;
    assert(!ready);
    run_automatic_query(id);
    assert(!s_slots[id].running && !s_busy && s_slots[id].failures == 0);
    assert(!s_slots[id].report && !s_slots[id].card.data.valid);
    net_state = NET_CONNECTED;
    offline_activation_available = false;
    prerequisite = query_prerequisite_error((time_t)1699999999);
    ready = prerequisite == NULL;
    assert(!ready);
    prerequisite = query_prerequisite_error(now);
    ready = prerequisite == NULL;
    assert(ready);
    run_automatic_query(id);
    assert(s_slots[id].card.data.valid && s_slots[id].card.data.metric_count == 1);
    int metric = strcmp(s_slots[id].card.metrics[0].value, "73");
    assert(metric == 0);

    result = command_ok(
        "{\"op\":\"record.put\",\"id\":\"acc_offline\",\"kind\":\"candidate\",\"revision\":1,\"value\":{"
        "\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,"
        "\"script\":\"return function(c) return {metrics={{tag='balance',label='Balance',value=79,unit='USD'}}} end\","
        "\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}}");
    cJSON_Delete(result);
    format_offline_activation(activation, 1, 2, account_revision, 1);
    net_state = NET_ERROR;
    result = command_ok(activation);
    cJSON_Delete(result);
    assert_active_bundle(id, 2);
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "73"));
    uint32_t cache_revision = 0;
    cJSON *cache = read_checkpoint(id, &cache_revision);
    assert(cache && cache_revision == 2);
    cJSON_Delete(cache);
    simulate_reboot();
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "73"));
    assert(!s_slots[id].cache_queried_at && !s_slots[id].due);

    net_state = NET_CONNECTED;
    offline_activation_available = false;
    run_automatic_query(id);
    assert(s_slots[id].card.data.valid && s_slots[id].card.data.metric_count == 1);
    metric = strcmp(s_slots[id].card.metrics[0].value, "79");
    assert(metric == 0);
    assert(leases == 0);
    puts("PASS deferred activation while offline, revision checks, write rollback, prior quota retained and first active queries");
}

static void account_cache_across_oauth_handoff(void)
{
    cJSON_Delete(command_ok("{\"op\":\"account.put\",\"id\":\"quota_oauth\",\"revision\":0,"
        "\"value\":{\"id\":\"quota_oauth\",\"provider\":\"codex\",\"account_name\":\"Fixture\",\"remark\":\"\",\"enabled\":true}}"));
    cJSON_Delete(command_ok("{\"op\":\"credential.transfer\",\"id\":\"quota_oauth\",\"revision\":0,"
        "\"transfer_id\":\"fixture-quota-oauth\",\"value\":{\"access_token\":\"fixture-before\",\"refresh_token\":\"fixture-original\"}}"));
    int slot = account_lookup("quota_oauth", false);
    assert(slot >= 0);
    unsigned id = (unsigned)slot;
    cJSON *bundle = cJSON_Parse("{\"runtime_abi\":2,\"hosts\":[\"chatgpt.com\"],\"interval_seconds\":60,"
        "\"script\":\"return function(ctx) local c=ctx.credentials "
        "if c.access_token=='fixture-before' then c.access_token='fixture-after' c.refresh_token='fixture-rotated' ctx.commit_credentials(c) end "
        "if c.access_token~='fixture-after' then ctx.fail('AUTH_REQUIRED') end "
        "local remaining=ctx.now%100 return {metrics={{tag='general.5h',label='5h',value=remaining,unit='%',remaining_percent=remaining,period_seconds=18000}},subscription={plan='fixture-plan'}} end\","
        "\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}");
    assert(management_record_store_save(id, 3, 1, bundle));
    cJSON_Delete(bundle);

    uint32_t credential_revision = 0;
    const char *error = NULL;
    char identity[65] = {0};
    cJSON *auth = management_record_read(id, 1, &credential_revision, &error, identity);
    assert(auth && credential_revision == 1 && identity[0]);
    cJSON_Delete(auth);
    cJSON *legacy = cJSON_Parse("{\"schema\":\"aqm.cache/v2\",\"id\":\"quota_oauth\",\"provider\":\"codex\","
        "\"bundle_revision\":1,\"queried_at\":1800000000,\"data\":{\"metrics\":["
        "{\"tag\":\"general.5h\",\"label\":\"5h\",\"value\":31,\"unit\":\"%\",\"remaining_percent\":31,\"period_seconds\":18000}]}}");
    cJSON_AddStringToObject(legacy, "credential_identity", identity);
    assert(management_record_store_save(id, 7, 1, legacy));
    cJSON_Delete(legacy);

    simulated_clock = true;
    simulated_wall_time = 0;
    net_state = NET_ERROR;
    simulate_reboot();
    card_data_t *card = calloc(1, sizeof(*card));
    assert(card);
    query_card(id, card);
    assert(card->valid && !strcmp(card->metrics[0].value, "31"));
    card_compact_t compact = {0};
    bool stored = card_compact_store(&compact, &card->data, card->metrics);
    assert(stored && compact.data.valid && compact.data.metric_count == 1);
    assert(compact.metrics != s_slots[id].card.metrics);
    assert(!strcmp(compact.metrics[0].value, "31") && compact.metrics[0].period_seconds == 18000);
    bool read = query_card_for_account(id, "different", card, 0);
    assert(!read && card->metric_count == 1 && !strcmp(card->metrics[0].value, "31"));
    card_compact_clear(&compact);
    assert(!strcmp(card->updated, "1800000000") && strstr(card->caption, "STALE"));
    assert(!s_slots[id].job && !s_slots[id].report && !s_slots[id].report_json);
    net_state = NET_CONNECTED;
    query_card(id, card);
    assert(card->valid && strstr(card->caption, "TIME_NOT_SYNCED"));

    cJSON *low_memory = make_report(id, 1800000000, "31");
    cJSON_Hooks hooks = {fault_malloc, free};
    alloc_count = 0;
    fail_alloc = 1;
    cJSON_InitHooks(&hooks);
    bool queued = checkpoint_fixture(low_memory, identity, &s_accounts[id], 1, &s_slots[id].checkpoint);
    cJSON_InitHooks(NULL);
    cJSON_Delete(low_memory);
    assert(queued && s_slots[id].checkpoint.bundle_revision == 1 && !s_slots[id].checkpoint.data);
    assert(query_quiesce() == ESP_OK);
    simulate_reboot();
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "31"));
    assert(s_slots[id].card.metrics[0].remaining_percent == 31);
    assert(s_slots[id].card.metrics[0].period_seconds == 18000);

    simulated_wall_time = 1800000058;
    run_automatic_query(id);
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "58"));
    char rotated_identity[65] = {0};
    auth = management_record_read(id, 1, &credential_revision, &error, rotated_identity);
    assert(auth && credential_revision == 2 && !strcmp(identity, rotated_identity));
    cJSON_Delete(auth);
    simulate_reboot();
    restore_cache(id);
    assert(s_slots[id].cache_queried_at == simulated_wall_time);
    assert(!strcmp(s_slots[id].card.data.plan_name, "fixture-plan"));

    simulated_wall_time = 1800000179;
    fail_sync = 1;
    run_automatic_query(id);
    assert(s_slots[id].checkpoint.bundle_revision == 1);
    cJSON *report = query_result(id);
    assert(!strcmp(management_json_string(report, "error"), "CACHE_NOT_SAVED"));
    assert(!strcmp(s_slots[id].card.metrics[0].value, "58"));
    cJSON_Delete(report);
    fail_sync = 0;
    cJSON_Delete(command_ok("{\"op\":\"credential.reclaim\",\"id\":\"quota_oauth\",\"transfer_id\":\"fixture-quota-oauth\"}"));
    assert(s_slots[id].checkpoint.bundle_revision == 1 && s_slots[id].card.data.valid);
    assert(query_quiesce() == ESP_OK);
    assert(!s_slots[id].checkpoint.bundle_revision);
    net_state = NET_ERROR;
    simulate_reboot();
    query_card(id, card);
    assert(card->valid && !strcmp(card->metrics[0].value, "79") && !s_slots[id].cache_queried_at);
    cJSON_Delete(command_ok("{\"op\":\"credential.reclaim.commit\",\"id\":\"quota_oauth\",\"transfer_id\":\"fixture-quota-oauth\",\"revision\":3}"));
    simulate_reboot();
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.metrics[0].value, "79"));
    assert(!s_slots[id].cache_queried_at);

    cJSON_Delete(command_ok("{\"op\":\"credential.transfer\",\"id\":\"quota_oauth\",\"revision\":4,"
        "\"transfer_id\":\"fixture-quota-replacement\",\"value\":{\"refresh_token\":\"fixture-replacement\"}}"));
    net_state = NET_CONNECTED;
    run_automatic_query(id);
    report = query_result(id);
    assert(!strcmp(management_json_string(report, "error"), "AUTH_REQUIRED"));
    cJSON_Delete(report);
    assert(s_slots[id].auth_blocked && s_slots[id].card.data.valid);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "79"));
    assert(strstr(s_slots[id].card.data.caption, "AUTH_REQUIRED"));

    cJSON *pending = make_report(id, 1800000200, "88");
    management_cache_snapshot_t detached = {0};
    assert(checkpoint_fixture(pending, identity, &s_accounts[id], 1, &detached));
    cJSON_Delete(pending);
    uint32_t before_deletion = atomic_load(&s_cache_generation[id]);
    cJSON_Delete(command_ok("{\"op\":\"account.delete\",\"id\":\"quota_oauth\",\"revision\":1}"));
    cJSON_Delete(command_ok("{\"op\":\"account.put\",\"id\":\"quota_oauth\",\"revision\":0,"
        "\"value\":{\"id\":\"quota_oauth\",\"provider\":\"codex\",\"account_name\":\"Recreated\",\"remark\":\"\",\"enabled\":true}}"));
    int found = account_lookup("quota_oauth", false);
    assert(found == slot);
    assert(management_cache_save(id, before_deletion, &detached) == MANAGEMENT_CACHE_ABSENT);
    cJSON_Delete(detached.data);
    simulate_reboot();
    assert(!s_slots[id].card.data.valid);
    free(card);
    simulated_clock = false;
    puts("PASS v2 cold boot offline without RTC, Lua OAuth rotation, failed write then freeze/flush/reclaim, authorization failure and account recreation isolation");
}

static void assert_automatic_backoff(unsigned id, const char *error)
{
    static const unsigned retries[] = {10, 30, 60, 120, 240, 300, 300};
    for (unsigned i = 0; i < sizeof(retries) / sizeof(retries[0]); ++i)
    {
        run_automatic_query(id);
        cJSON *result = query_result(id);
        const char *actual = management_json_string(result, "error");
        int mismatch = strcmp(actual, error);
        cJSON_Delete(result);
        assert(mismatch == 0);
        uint64_t now = clock_ms(NULL);
        assert(s_slots[id].due == now + retries[i] * 1000);
    }
}

static void partial_and_percent_only_quota(void)
{
    cJSON_Delete(command_ok("{\"op\":\"credential.copy_static\",\"id\":\"quota_oauth\","
        "\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"fixture-percent\",\"value\":{\"api_key\":\"fixture\"}}"));
    int slot = account_lookup("quota_oauth", false);
    assert(slot >= 0);
    unsigned id = (unsigned)slot;
    cJSON *bundle = cJSON_Parse("{\"runtime_abi\":2,\"hosts\":[\"chatgpt.com\"],\"interval_seconds\":60,"
        "\"script\":\"return function(ctx) if ctx.now==1800000001 then return {remaining_percent=37,"
        "metrics={{tag='credit',label='Credit',unit='%',remaining_percent=28}}} end "
        "if ctx.now==1800000002 then return {status='METRICS_TRUNCATED',"
        "metrics={{tag='other',label='Other',value=99,unit='count'}}} end "
        "if ctx.now==1800000003 then return {metrics={{tag='credit',label='Credit',unit='%',status='unavailable'},"
        "{tag='other',label='Other',value=99,unit='count'}}} end "
        "if ctx.now==1800000004 then return {value='--',unit='',status='ok',"
        "metrics={{tag='credit',label='Credit',unit='%',value='   '}}} end "
        "return {status='ok',metrics={{tag='other',label='Other',value=99,unit='count'}}} end\"}");
    assert(management_record_store_save(id, 3, 1, bundle));
    cJSON_Delete(bundle);
    simulated_clock = true;
    simulated_wall_time = 1800000001;
    run_automatic_query(id);
    assert(s_slots[id].card.data.valid && s_slots[id].card.data.remaining_percent == 37);
    assert(!s_slots[id].card.data.value[0] && s_slots[id].card.metrics[0].remaining_percent == 28);
    storage = false;
    simulate_reboot();
    storage = true;
    assert(!s_slots[id].card.data.valid && s_slots[id].cache_restore);
    simulated_wall_time = 1800000002;
    run_automatic_query(id);
    cJSON *result = query_result(id);
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(result, "data");
    const cJSON *preserved = cJSON_GetObjectItemCaseSensitive(result, "cache_checkpoint_preserved");
    assert(!strcmp(management_json_string(data, "status"), "METRICS_TRUNCATED"));
    assert(cJSON_IsTrue(preserved));
    cJSON_Delete(result);
    restore_cache(id);
    assert(s_slots[id].card.data.remaining_percent == 37 && strstr(s_slots[id].card.data.caption, "METRICS_TRUNCATED"));
    simulated_wall_time = 1800000003;
    run_automatic_query(id);
    assert(s_slots[id].card.data.remaining_percent == 37 && s_slots[id].cache_preserved);
    simulated_wall_time = 1800000004;
    assert_automatic_backoff(id, "QUOTA_UNAVAILABLE");
    simulate_reboot();
    assert(s_slots[id].card.data.valid && s_slots[id].card.data.remaining_percent == 37);
    assert(s_slots[id].card.metrics[0].remaining_percent == 28);
    simulated_wall_time = 1800000005;
    fail_checkpoint_projection = true;
    assert_automatic_backoff(id, "CACHE_NOT_SAVED");
    fail_checkpoint_projection = false;
    run_automatic_query(id);
    uint64_t now = clock_ms(NULL);
    assert(s_slots[id].failures == 0 && s_slots[id].due == now + 60000);
    assert(s_slots[id].cache_saved && s_slots[id].card.data.remaining_percent < 0);
    assert(!strcmp(s_slots[id].card.metrics[0].tag, "other"));

    record_read_status_t disk_status = RECORD_MISSING;
    uint32_t latest = 0;
    cJSON *stored = management_record_store_read_cache(id, &s_accounts[id], &latest, &disk_status);
    assert(stored && disk_status == RECORD_VALID);
    cJSON_Delete(stored);
    cJSON *foreign = cJSON_Parse("{\"schema\":\"aqm.cache/v3\",\"id\":\"other_account\","
        "\"provider\":\"codex\",\"bundle_revision\":1,\"data\":{\"value\":123}} ");
    bool saved = management_record_store_save(id, MANAGEMENT_RECORD_CACHE, latest + 1, foreign);
    cJSON_Delete(foreign);
    assert(saved);
    simulate_reboot();
    assert(!strcmp(s_slots[id].card.data.id, "quota_oauth"));
    assert(!strcmp(s_slots[id].card.metrics[0].value, "99"));

    cJSON *unknown_age = cJSON_Parse("{\"schema\":\"aqm.cache/v3\",\"id\":\"quota_oauth\","
        "\"provider\":\"codex\",\"queried_at\":\"unknown\",\"data\":{\"value\":17}} ");
    saved = management_record_store_save(id, MANAGEMENT_RECORD_CACHE, latest + 3, unknown_age);
    cJSON_Delete(unknown_age);
    assert(saved);
    simulate_reboot();
    assert(s_slots[id].card.data.valid && !strcmp(s_slots[id].card.data.value, "17"));
    assert(!s_slots[id].cache_queried_at && !s_slots[id].card.data.updated[0]);
    card_data_t *card = calloc(1, sizeof(*card));
    assert(card);
    bool read = query_card_for_account(id, "quota_oauth", card, 0);
    assert(read && !strcmp(card->value, "17"));
    read = query_card_for_account(id, "other_account", card, 0);
    assert(!read && !strcmp(card->id, "quota_oauth"));
    free(card);

    cJSON *old_partial = cJSON_Parse("{\"schema\":\"aqm.cache/v3\",\"id\":\"quota_oauth\","
        "\"provider\":\"codex\",\"data\":{\"status\":\"METRICS_TRUNCATED\","
        "\"metrics\":[{\"tag\":\"other\",\"value\":99}]}} ");
    saved = management_record_store_save(id, MANAGEMENT_RECORD_CACHE, latest + 4, old_partial);
    cJSON_Delete(old_partial);
    assert(saved);
    char prior_path[128];
    path(prior_path, id, MANAGEMENT_RECORD_CACHE, (latest + 3) % 2 ? "a" : "b");
    unreadable_record = prior_path;
    simulate_reboot();
    assert(s_slots[id].card.data.valid && s_slots[id].cache_display_provisional);
    assert(!strcmp(s_slots[id].card.metrics[0].value, "99"));
    unreadable_record = NULL;
    restore_cache(id);
    assert(s_slots[id].card.data.valid && !s_slots[id].cache_display_provisional);
    assert(!strcmp(s_slots[id].card.data.value, "17"));
    assert(s_slots[id].cache_display_revision == latest + 3);
    uint32_t observed_revision = 0;
    stored = management_record_store_read_cache(id, &s_accounts[id], &observed_revision, &disk_status);
    assert(stored && disk_status == RECORD_VALID && observed_revision == latest + 4);
    cJSON_Delete(stored);
    simulated_clock = false;
    puts("PASS partial/empty refresh preserves percent-only quota, complete shape changes commit, and display uses matching history with optional scheduling metadata");
}

static void optional_quota_windows(void)
{
    const struct
    {
        const char *provider;
        const char *primary;
        const char *optional;
    } inputs[] = {
        {"codex", "general.primary_window", "code_review.primary_window"},
        {"claude", "seven_day", "seven_day_sonnet"},
    };
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
    {
        char text[256];
        int length = snprintf(text, sizeof(text),
            "{\"metrics\":[{\"tag\":\"%s\",\"value\":44},{\"tag\":\"%s\",\"value\":10}]}",
            inputs[i].primary, inputs[i].optional);
        assert(length > 0 && (size_t)length < sizeof(text));
        cJSON *previous = cJSON_Parse(text);
        length = snprintf(text, sizeof(text),
            "{\"metrics\":[{\"tag\":\"%s\",\"value\":57},{\"tag\":\"%s\",\"status\":\"unavailable\"}]}",
            inputs[i].primary, inputs[i].optional);
        assert(length > 0 && (size_t)length < sizeof(text));
        cJSON *next = cJSON_Parse(text);
        assert(previous && next);
        bool loses = management_cache_loses_quota(inputs[i].provider, previous, next);
        assert(!loses);
        cJSON_Delete(next);
        length = snprintf(text, sizeof(text),
            "{\"metrics\":[{\"tag\":\"%s\",\"status\":\"unavailable\"},{\"tag\":\"%s\",\"value\":57}]}",
            inputs[i].primary, inputs[i].optional);
        assert(length > 0 && (size_t)length < sizeof(text));
        next = cJSON_Parse(text);
        assert(next);
        loses = management_cache_loses_quota(inputs[i].provider, previous, next);
        assert(loses);
        cJSON_Delete(next);
        cJSON_Delete(previous);
    }
    puts("PASS Codex and Claude optional windows do not veto fresh primary quotas or replace unavailable primary quotas");
}

static void stage_antigravity(const char *script, uint32_t revision)
{
    cJSON *request = cJSON_Parse(
        "{\"op\":\"record.put\",\"id\":\"acc_antigravity\",\"kind\":\"candidate\",\"revision\":0,\"value\":{"
        "\"runtime_abi\":2,\"hosts\":[\"daily-cloudcode-pa.googleapis.com\"],\"interval_seconds\":60,"
        "\"script\":\"\",\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}}");
    assert(request);
    cJSON *expected_revision = cJSON_GetObjectItemCaseSensitive(request, "revision");
    cJSON_SetNumberValue(expected_revision, revision);
    cJSON *bundle = cJSON_GetObjectItemCaseSensitive(request, "value");
    cJSON *source = cJSON_GetObjectItemCaseSensitive(bundle, "script");
    char *saved = cJSON_SetValuestring(source, script);
    assert(saved);
    char *command = cJSON_PrintUnformatted(request);
    assert(command);
    cJSON *response = command_ok(command);
    cJSON_Delete(response);
    free(command);
    cJSON_Delete(request);
}

static void assert_antigravity_metric(const cJSON *report, const char *tag, double expected)
{
    cJSON *data = cJSON_GetObjectItemCaseSensitive(report, "data");
    cJSON *metrics = cJSON_GetObjectItemCaseSensitive(data, "metrics");
    const cJSON *metric = NULL;
    cJSON_ArrayForEach(metric, metrics)
    {
        const char *metric_tag = management_json_string(metric, "tag");
        int match = strcmp(metric_tag, tag);
        if (match == 0)
        {
            cJSON *value = cJSON_GetObjectItemCaseSensitive(metric, "remaining_percent");
            double remaining = cJSON_GetNumberValue(value);
            assert(remaining == expected);
            return;
        }
    }
    assert(false);
}

static void run_antigravity_query(unsigned id, bool candidate, size_t bytes, size_t expected_limit)
{
    http_fixture.enabled = true;
    http_fixture.requests = 0;
    http_fixture.noise_bytes = bytes;
    http_fixture.downloaded = 0;
    http_fixture.filtered = 0;
    if (candidate)
    {
        cJSON *response = command_ok("{\"op\":\"candidate.test\",\"id\":\"acc_antigravity\"}");
        cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
        cJSON *requested_job = cJSON_GetObjectItemCaseSensitive(result, "job");
        uint32_t job = (uint32_t)cJSON_GetNumberValue(requested_job);
        assert(job > 0);
        cJSON_Delete(response);
        finish_scheduled(id, true, job);
    }
    else
    {
        run_automatic_query(id);
    }
    http_fixture.enabled = false;
    cJSON *report = query_result(id);
    assert(report);
    cJSON *ok = cJSON_GetObjectItemCaseSensitive(report, "ok");
    bool success = cJSON_IsTrue(ok);
    if (expected_limit != 0)
    {
        assert(!success && http_fixture.filtered == 0);
        const char *error = management_json_string(report, "error");
        int matches = strcmp(error, "HTTP_SELECT_DOWNLOAD_LIMIT");
        assert(matches == 0 && http_fixture.requests == 2);
        assert(http_fixture.downloaded > expected_limit && http_fixture.downloaded <= expected_limit + 2048);
    }
    else
    {
        assert(success && http_fixture.requests == 3);
        assert(http_fixture.filtered > 0 && http_fixture.filtered < 1024);
        assert(http_fixture.downloaded > bytes);
        assert_antigravity_metric(report, "model.m", 40);
        assert_antigravity_metric(report, "quota.gemini-weekly", 75);
    }
    cJSON_Delete(report);
}

static void organization_usage_query(void)
{
    cJSON *reply = command_ok(
        "{\"op\":\"account.put\",\"id\":\"org_usage\",\"revision\":0,\"value\":{"
        "\"id\":\"org_usage\",\"provider\":\"openai-usage\",\"account_name\":\"Fixture\",\"remark\":\"\",\"enabled\":true}}");
    cJSON_Delete(reply);
    reply = command_ok(
        "{\"op\":\"credential.copy_static\",\"id\":\"org_usage\",\"device_id\":\"AQM-000102030405\","
        "\"revision\":0,\"transfer_id\":\"org-fixture\",\"value\":{\"api_key\":\"synthetic-admin-key\"}}");
    cJSON_Delete(reply);
    int id = account_lookup("org_usage", false);
    assert(id >= 0);
    /* A previously edited bundle must still run the shipped query against the official host. */
    cJSON *bundle = cJSON_Parse("{\"runtime_abi\":2,\"interval_seconds\":300,\"hosts\":[\"fixture.invalid\"],"
                                "\"script\":\"return function(c) c.fail('CUSTOM_SCRIPT') end\"}");
    bool saved = management_record_store_save(id, 3, 1, bundle);
    cJSON_Delete(bundle);
    assert(saved);
    simulated_clock = true;
    simulated_wall_time = 1790985600;
    net_state = NET_CONNECTED;
    http_fixture.enabled = true;
    http_fixture.organization_usage = true;
    http_fixture.requests = 0;
    run_automatic_query((unsigned)id);
    assert(http_fixture.requests == 2);
    const card_compact_t *card = &s_slots[id].card;
    assert(card->data.valid && card->data.metric_count == 4);
    const char *expected[] = {"1234.56", "1234567890", "98765432", "12345"};
    for (unsigned index = 0; index < 4; index++)
    {
        int match = strcmp(card->metrics[index].value, expected[index]);
        assert(match == 0);
    }
    memset(&http_fixture, 0, sizeof(http_fixture));
    simulated_clock = false;
    puts("PASS organization usage: copied synthetic key, pinned query and endpoints, cached fee and full counts");
}

static void antigravity_download_budget(void)
{
    FILE *source = fopen(AQM_ANTIGRAVITY_SCRIPT, "rb");
    assert(source);
    char current[8193];
    size_t length = fread(current, 1, sizeof(current), source);
    int read_failed = ferror(source);
    fclose(source);
    assert(!read_failed && length > 0 && length < sizeof(current));
    current[length] = '\0';
    char previous[sizeof(current)];
    memcpy(previous, current, length + 1);
    const char new_limit[] = "max_download_bytes=1048576";
    const char old_limit[] = "max_download_bytes=262144";
    char *limit = strstr(previous, new_limit);
    assert(limit);
    const char *rest = limit + sizeof(new_limit) - 1;
    size_t tail = strlen(rest);
    memmove(limit + sizeof(old_limit) - 1, rest, tail + 1);
    memcpy(limit, old_limit, sizeof(old_limit) - 1);

    cJSON *response = command_ok(
        "{\"op\":\"account.put\",\"id\":\"acc_antigravity\",\"revision\":0,\"value\":{"
        "\"id\":\"acc_antigravity\",\"provider\":\"antigravity\",\"account_name\":\"Antigravity fixture\","
        "\"remark\":\"\",\"enabled\":true}}");
    cJSON_Delete(response);
    response = command_ok(
        "{\"op\":\"credential.copy_static\",\"id\":\"acc_antigravity\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"antigravity-key\","
        "\"value\":{\"access_token\":\"synthetic-host-fixture\"}}");
    cJSON_Delete(response);
    int slot = account_lookup("acc_antigravity", false);
    assert(slot >= 0);
    unsigned id = (unsigned)slot;

    stage_antigravity(previous, 0);
    run_antigravity_query(id, true, 128 * 1024, 0);
    response = command_ok("{\"op\":\"candidate.activate\",\"id\":\"acc_antigravity\",\"revision\":0,\"candidate_revision\":1,\"account_revision\":1,\"auth_revision\":1,\"deferred\":true}");
    cJSON_Delete(response);
    run_antigravity_query(id, false, 400 * 1024, 256 * 1024);
    stage_antigravity(current, 1);
    run_antigravity_query(id, true, 400 * 1024, 0);
    response = command_ok("{\"op\":\"candidate.activate\",\"id\":\"acc_antigravity\",\"revision\":1,\"candidate_revision\":2,\"account_revision\":1,\"auth_revision\":1,\"deferred\":true}");
    cJSON_Delete(response);
    simulate_reboot();
    uint32_t revision = 0;
    cJSON *active = management_record(id, 3, &revision);
    assert(active && revision == 2);
    const char *active_script = management_json_string(active, "script");
    int match = strcmp(active_script, current);
    assert(match == 0);
    cJSON_Delete(active);
    /* Run the real three-request provider script with a persistent peer.
     * Client metadata changes, but all three share the same authorization. */
    http_fixture.observe_power = true;
    http_fixture.permitted = true;
    http_fixture.persistent = true;
    http_fixture.expect_wait = true;
    unsigned clients_before = http_fixture.clients;
    unsigned detached_before = http_fixture.detached;
    query_power_stats_t before = query_power_stats();
    run_antigravity_query(id, false, 400 * 1024, 0);
    query_power_stats_t after = query_power_stats();
    assert(http_fixture.clients == clients_before + 1 && http_fixture.detached == detached_before + 3);
    assert(after.reuse_count == before.reuse_count + 2 && after.wait_count == before.wait_count + 3);
    assert(!http_fixture.post_body && !fixture_query_guard && !http_fixture.low_power);
    http_fixture.observe_power = false;
    http_fixture.permitted = false;
    http_fixture.persistent = false;
    http_fixture.expect_wait = false;
    int logged = puts("PASS provider Lua: three completed POST bodies, three waits, one client, two reuses");
    assert(logged >= 0);
    unsigned full_count = s_slots[id].card.data.metric_count;
    assert(full_count >= 2);
    http_fixture.enabled = true;
    http_fixture.models_unavailable = true;
    http_fixture.requests = 0;
    http_fixture.noise_bytes = 0;
    run_automatic_query(id);
    http_fixture.enabled = false;
    http_fixture.models_unavailable = false;
    cJSON *partial_report = query_result(id);
    const cJSON *partial_data = cJSON_GetObjectItemCaseSensitive(partial_report, "data");
    const char *partial_status = management_json_string(partial_data, "status");
    bool models_partial = strncmp(partial_status, "MODELS_HTTP_", 12) == 0;
    if (!models_partial)
    {
        fprintf(stderr, "Expected Antigravity models failure; status=%s error=%s requests=%u\n",
                partial_status, management_json_string(partial_report, "error"), http_fixture.requests);
    }
    assert(models_partial && s_slots[id].cache_saved && s_slots[id].card.data.metric_count < full_count);
    card_data_t *display = calloc(1, sizeof(*display));
    assert(display);
    query_card(id, display);
    const card_metric_t *weekly = card_layout_metric(display, "quota.gemini-weekly");
    assert(weekly && weekly->remaining_percent == 63);
    cJSON_Delete(partial_report);

    http_fixture.enabled = true;
    http_fixture.summary_unavailable = true;
    http_fixture.requests = 0;
    run_automatic_query(id);
    http_fixture.enabled = false;
    http_fixture.summary_unavailable = false;
    assert(s_slots[id].cache_preserved);
    query_card(id, display);
    weekly = card_layout_metric(display, "quota.gemini-weekly");
    assert(weekly && weekly->remaining_percent == 63);
    net_state = NET_ERROR;
    simulate_reboot();
    query_card(id, display);
    weekly = card_layout_metric(display, "quota.gemini-weekly");
    assert(display->valid && weekly && weekly->remaining_percent == 63);
    free(display);
    net_state = NET_CONNECTED;
    run_antigravity_query(id, false, 1024 * 1024, 1024 * 1024);
    assert(leases == 0);
    puts("PASS real Antigravity Lua: models failure allows summary update; summary failure retains quota after reboot; download bound enforced");
}

static cJSON *handoff_request(const char *request, bool encrypted, const char *expected_error)
{
    char *wire = encrypted ? management_dispatch_authenticated_lan(request, 0)
                           : management_dispatch(request, true);
    assert(wire);
    cJSON *envelope = cJSON_Parse(wire);
    free(wire);
    assert(envelope);
    cJSON *ok = cJSON_GetObjectItemCaseSensitive(envelope, "ok");
    bool success = cJSON_IsTrue(ok);
    assert(success == !expected_error);
    if (expected_error)
    {
        const char *error = management_json_string(envelope, "error");
        int match = strcmp(error, expected_error);
        assert(match == 0);
    }
    cJSON *result = cJSON_DetachItemFromObjectCaseSensitive(envelope, "result");
    cJSON_Delete(envelope);
    return result;
}

static void assert_handoff_snapshot(const cJSON *report, unsigned revision, bool frozen,
                                    const char *expected_token)
{
    const cJSON *revision_field = cJSON_GetObjectItemCaseSensitive(report, "revision");
    double number = cJSON_GetNumberValue(revision_field);
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(report, "frozen");
    bool is_frozen = cJSON_IsTrue(state);
    assert(number == revision && is_frozen == frozen);
    const char *account = management_json_string(report, "id");
    const char *device = management_json_string(report, "device_id");
    const char *transfer = management_json_string(report, "transfer_id");
    int account_match = strcmp(account, "acc_handoff");
    int device_match = strcmp(device, s_id);
    int transfer_match = strcmp(transfer, "fixture-transfer-1");
    assert(!account_match && !device_match && !transfer_match);
    const cJSON *credentials = cJSON_GetObjectItemCaseSensitive(report, "credentials");
    const char *token = management_json_string(credentials, "refresh_token");
    int token_match = strcmp(token, expected_token);
    bool private_metadata = has_credential_metadata(credentials);
    assert(token_match == 0 && !private_metadata);
}

static void assert_completed_handoff(const cJSON *result)
{
    const cJSON *revision_field = cJSON_GetObjectItemCaseSensitive(result, "revision");
    const cJSON *frozen_revision = cJSON_GetObjectItemCaseSensitive(result, "frozen_revision");
    const cJSON *reclaimed = cJSON_GetObjectItemCaseSensitive(result, "reclaimed");
    const cJSON *frozen = cJSON_GetObjectItemCaseSensitive(result, "frozen");
    const cJSON *credentials = cJSON_GetObjectItemCaseSensitive(result, "credentials");
    double revision_number = cJSON_GetNumberValue(revision_field);
    double frozen_number = cJSON_GetNumberValue(frozen_revision);
    bool reclaimed_value = cJSON_IsTrue(reclaimed);
    bool frozen_value = cJSON_IsFalse(frozen);
    assert(revision_number == 4 && frozen_number == 3 && reclaimed_value && frozen_value && !credentials);
}

static void credential_backup_and_reclaim(void)
{
    const char *backup = "{\"op\":\"credential.backup\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-1\"}";
    const char *reclaim = "{\"op\":\"credential.reclaim\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-1\"}";
    const char *commit = "{\"op\":\"credential.reclaim.commit\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-1\",\"revision\":3}";
    const char *new_transfer = "{\"op\":\"credential.transfer\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-2\",\"revision\":4,\"value\":{\"refresh_token\":\"synthetic-rt-two\"}}";
    const char *credential_metadata = "{\"op\":\"record.get\",\"id\":\"acc_handoff\",\"kind\":\"credentials\"}";

    cJSON *result = handoff_request("{\"op\":\"account.put\",\"id\":\"acc_handoff\",\"revision\":0,\"value\":{\"id\":\"acc_handoff\",\"provider\":\"codex\",\"account_name\":\"Fixture\",\"remark\":\"\",\"enabled\":true}}", false, NULL);
    cJSON_Delete(result);
    int slot = account_lookup("acc_handoff", false);
    assert(slot >= 0);
    unsigned id = (unsigned)slot;
    cJSON *bundle = cJSON_Parse("{\"runtime_abi\":2,\"hosts\":[\"chatgpt.com\"],\"interval_seconds\":60,\"script\":\"return function(c) if c.credentials.refresh_token then c.fail('AUTH_REQUIRED') end return {metrics={{tag='fixture',label='Fixture',value=1,unit='count'}}} end\",\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}");
    bool saved = management_record_store_save(id, 3, 1, bundle);
    cJSON_Delete(bundle);
    assert(saved);
    /* Old firmware's sealed payload carries a transfer ID but no state. */
    cJSON *legacy = cJSON_Parse("{\"access_token\":\"synthetic-at\",\"refresh_token\":\"synthetic-original\",\"_transfer_id\":\"fixture-transfer-1\"}");
    saved = management_record_store_save(id, 1, 1, legacy);
    cJSON_Delete(legacy);
    assert(saved);

    const char *const restricted[] = {backup, reclaim, commit};
    for (unsigned index = 0; index < sizeof(restricted) / sizeof(restricted[0]); ++index)
    {
        char *plain = management_dispatch(restricted[index], false);
        char *required = strstr(plain, "CREDENTIAL_SECURE_TRANSPORT_REQUIRED");
        char *token = strstr(plain, "synthetic-original");
        assert(required && !token);
        free(plain);
    }
    result = handoff_request("{\"op\":\"credential.backup\",\"id\":\"acc_handoff\",\"transfer_id\":\"wrong\"}", false, "TRANSFER_MISMATCH");
    assert(!result);
    result = handoff_request("{\"op\":\"credential.backup\",\"id\":\"acc_handoff\",\"device_id\":\"other-s3\",\"transfer_id\":\"fixture-transfer-1\"}", true, "DEVICE_ID_MISMATCH");
    assert(!result);
    result = handoff_request(backup, true, NULL);
    assert_handoff_snapshot(result, 1, false, "synthetic-original");
    cJSON_Delete(result);

    result = handoff_request("{\"op\":\"credential.backup\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-1\",\"check_backup\":true}", true, NULL);
    assert_handoff_snapshot(result, 1, false, "synthetic-original");
    const char *tag = management_json_string(result, "backup_tag");
    size_t length = strlen(tag);
    assert(length == 64);
    char conditional[256];
    int count = snprintf(conditional, sizeof(conditional),
                         "{\"op\":\"credential.backup\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-1\","
                         "\"check_backup\":true,\"known_revision\":1,\"known_tag\":\"%s\"}", tag);
    assert(count > 0 && (size_t)count < sizeof(conditional));
    cJSON_Delete(result);
    result = handoff_request(conditional, true, NULL);
    const cJSON *omitted = cJSON_GetObjectItemCaseSensitive(result, "credentials");
    const cJSON *flag = cJSON_GetObjectItemCaseSensitive(result, "unchanged");
    bool matched = cJSON_IsTrue(flag);
    assert(matched && !omitted);
    cJSON_Delete(result);

    /* A damaged alternate slot falls back to the intact record; damage to
     * both slots must instead be reported as actual corruption. */
    char valid_file[128];
    char damaged_file[128];
    path(valid_file, id, 1, "a");
    path(damaged_file, id, 1, "b");
    FILE *file = fopen(valid_file, "rb");
    assert(file);
    char saved_bytes[AQM_MESSAGE_MAX + 2];
    size_t saved_size = fread(saved_bytes, 1, sizeof(saved_bytes), file);
    int closed = fclose(file);
    assert(saved_size > 0 && saved_size < sizeof(saved_bytes) && closed == 0);
    /* A different valid record at the same revision must be exported so the
     * desktop can detect a fork. Restore the original before testing damage. */
    cJSON *forked = cJSON_Parse("{\"access_token\":\"synthetic-at\",\"refresh_token\":\"synthetic-fork\",\"_transfer_id\":\"fixture-transfer-1\"}");
    saved = management_record_store_save(id, MANAGEMENT_RECORD_CREDENTIALS, 1, forked);
    cJSON_Delete(forked);
    assert(saved);
    result = handoff_request(conditional, true, NULL);
    assert_handoff_snapshot(result, 1, false, "synthetic-fork");
    cJSON_Delete(result);
    bool restored = write_record_bytes(valid_file, saved_bytes, saved_size);
    assert(restored);
    file = fopen(damaged_file, "wb");
    assert(file);
    size_t written = fwrite("corrupt", 1, 7, file);
    closed = fclose(file);
    assert(written == 7 && closed == 0);
    result = handoff_request(backup, true, NULL);
    assert_handoff_snapshot(result, 1, false, "synthetic-original");
    cJSON_Delete(result);
    file = fopen(valid_file, "wb");
    assert(file);
    written = fwrite("corrupt", 1, 7, file);
    closed = fclose(file);
    assert(written == 7 && closed == 0);
    result = handoff_request(backup, true, "RECORD_CORRUPT");
    assert(!result);
    result = handoff_request(conditional, true, "RECORD_CORRUPT");
    assert(!result);
    file = fopen(valid_file, "wb");
    assert(file);
    written = fwrite(saved_bytes, 1, saved_size, file);
    closed = fclose(file);
    assert(written == saved_size && closed == 0);
    int removed = remove(damaged_file);
    assert(removed == 0);

    /* Inject an allocation failure at each cJSON allocation reached by the
     * read-only request. At least one must surface as a storage read failure,
     * rather than misclassifying the intact encrypted record as corrupt. */
    cJSON_Hooks hooks = {fault_malloc, free};
    alloc_count = 0;
    fail_alloc = 0;
    cJSON_InitHooks(&hooks);
    char *healthy_wire = management_dispatch(backup, true);
    size_t request_allocations = alloc_count;
    cJSON_InitHooks(NULL);
    assert(healthy_wire);
    free(healthy_wire);
    bool saw_read_failure = false;
    for (size_t index = 1; index <= request_allocations; index++)
    {
        alloc_count = 0;
        fail_alloc = index;
        cJSON_InitHooks(&hooks);
        char *fault_wire = management_dispatch(backup, true);
        cJSON_InitHooks(NULL);
        if (fault_wire)
        {
            char *read_failure = strstr(fault_wire, "STORAGE_READ_FAILED");
            char *corrupt = strstr(fault_wire, "RECORD_CORRUPT");
            assert(!corrupt);
            if (read_failure)
            {
                saw_read_failure = true;
            }
            free(fault_wire);
        }
    }
    fail_alloc = 0;
    assert(saw_read_failure);
    result = handoff_request(backup, true, NULL);
    assert_handoff_snapshot(result, 1, false, "synthetic-original");
    cJSON_Delete(result);

    s_slots[id].running = true;
    result = handoff_request(reclaim, false, "QUERY_BUSY");
    assert(!result);
    cJSON *rotation = cJSON_Parse("{\"access_token\":\"synthetic-at-two\",\"refresh_token\":\"synthetic-rotated\"}");
    bool rotated = management_commit(id, 1, 1, rotation);
    assert(rotated);
    s_slots[id].running = false;
    alloc_count = 0;
    fail_alloc = 0;
    cJSON_InitHooks(&hooks);
    healthy_wire = management_dispatch(backup, true);
    request_allocations = alloc_count;
    cJSON_InitHooks(NULL);
    assert(healthy_wire);
    free(healthy_wire);
    saw_read_failure = false;
    for (size_t index = 1; index <= request_allocations; index++)
    {
        alloc_count = 0;
        fail_alloc = index;
        cJSON_InitHooks(&hooks);
        char *fault_wire = management_dispatch(backup, true);
        cJSON_InitHooks(NULL);
        if (fault_wire)
        {
            char *read_failure = strstr(fault_wire, "STORAGE_READ_FAILED");
            char *corrupt = strstr(fault_wire, "RECORD_CORRUPT");
            char *stale_token = strstr(fault_wire, "synthetic-original");
            assert(!corrupt && !stale_token);
            if (read_failure)
            {
                saw_read_failure = true;
            }
            free(fault_wire);
        }
    }
    fail_alloc = 0;
    assert(saw_read_failure);
    fail_sync = 1;
    result = handoff_request(reclaim, false, "STORAGE_WRITE_FAILED");
    assert(!result);
    fail_sync = 0;
    result = handoff_request(backup, false, NULL);
    assert_handoff_snapshot(result, 2, false, "synthetic-rotated");
    cJSON_Delete(result);
    result = handoff_request(conditional, true, NULL);
    assert_handoff_snapshot(result, 2, false, "synthetic-rotated");
    cJSON_Delete(result);
    result = handoff_request(reclaim, false, NULL);
    assert_handoff_snapshot(result, 3, true, "synthetic-rotated");
    cJSON_Delete(result);
    result = handoff_request(conditional, true, NULL);
    assert_handoff_snapshot(result, 3, true, "synthetic-rotated");
    cJSON_Delete(result);
    result = handoff_request(new_transfer, false, "CREDENTIAL_FROZEN");
    assert(!result);
    result = handoff_request("{\"op\":\"record.put\",\"id\":\"acc_handoff\",\"kind\":\"credentials\",\"revision\":3,\"value\":{\"access_token\":\"synthetic-overlay\"}}", false,
                             "USE_CREDENTIAL_HANDOFF");
    assert(!result);
    simulate_reboot();
    result = handoff_request(reclaim, true, NULL);
    assert_handoff_snapshot(result, 3, true, "synthetic-rotated");
    cJSON_Delete(result);
    rotated = management_commit(id, 1, 3, rotation);
    assert(!rotated);
    cJSON_Delete(rotation);
    uint32_t job = 0;
    bool scheduled = query_schedule(id, false, &job);
    assert(scheduled);
    finish_scheduled(id, false, job);
    cJSON *query = query_result(id);
    const cJSON *query_ok = cJSON_GetObjectItemCaseSensitive(query, "ok");
    bool query_passed = cJSON_IsTrue(query_ok);
    assert(query_passed);
    cJSON_Delete(query);

    fail_sync = 1;
    result = handoff_request(commit, false, "STORAGE_WRITE_FAILED");
    assert(!result);
    fail_sync = 0;
    result = handoff_request("{\"op\":\"credential.reclaim.commit\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-1\",\"revision\":2}", false, "REVISION_CONFLICT");
    assert(!result);
    /* Simulate loss of power after the commit marker is durable but before
     * the previously active encrypted slot has been unlinked. */
    cJSON *marker = cJSON_Parse("{\"access_token\":\"synthetic-at-two\",\"_transfer_id\":\"fixture-transfer-1\",\"_aqm_refresh_state\":\"reclaimed\",\"_aqm_frozen_revision\":3}");
    saved = management_record_store_save(id, 1, 4, marker);
    cJSON_Delete(marker);
    assert(saved);
    simulate_reboot();
    char old_file[128];
    path(old_file, id, 1, "a");
    cJSON *old = NULL;
    record_read_status_t old_status = load_file(old_file, 1, &old);
    assert(old && old_status == RECORD_VALID);
    cJSON_Delete(old);
    result = handoff_request(commit, true, NULL);
    assert_completed_handoff(result);
    cJSON_Delete(result);
    old_status = load_file(old_file, 1, &old);
    assert(!old && old_status == RECORD_MISSING);
    result = handoff_request(commit, false, NULL);
    assert_completed_handoff(result);
    cJSON_Delete(result);
    result = handoff_request(backup, false, "CREDENTIAL_RECLAIMED");
    assert(!result);
    result = handoff_request(credential_metadata, false, NULL);
    const cJSON *has_refresh = cJSON_GetObjectItemCaseSensitive(result, "has_refresh_token");
    const cJSON *is_reclaimed = cJSON_GetObjectItemCaseSensitive(result, "reclaimed");
    const cJSON *redacted = cJSON_GetObjectItemCaseSensitive(result, "value");
    bool refresh_absent = cJSON_IsFalse(has_refresh);
    bool done = cJSON_IsTrue(is_reclaimed);
    bool data_redacted = cJSON_IsNull(redacted);
    assert(refresh_absent && done && data_redacted);
    cJSON_Delete(result);

    result = handoff_request(new_transfer, false, NULL);
    cJSON_Delete(result);
    result = handoff_request(commit, false, "TRANSFER_MISMATCH");
    assert(!result);
    result = handoff_request("{\"op\":\"account.delete\",\"id\":\"acc_handoff\",\"revision\":1,\"credential_revision\":4}", false, "REVISION_CONFLICT");
    assert(!result);
    result = handoff_request("{\"op\":\"account.delete\",\"id\":\"acc_handoff\",\"revision\":1,\"credential_revision\":5,\"device_id\":\"wrong\"}", false, "DEVICE_ID_MISMATCH");
    assert(!result);
    result = handoff_request("{\"op\":\"credential.reclaim\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-2\"}", false, NULL);
    cJSON_Delete(result);
    char frozen_file[128];
    path(frozen_file, id, 1, "b");
    cJSON *frozen_record = NULL;
    record_read_status_t frozen_status = load_file(frozen_file, 1, &frozen_record);
    assert(frozen_record && frozen_status == RECORD_VALID);
    cJSON_Delete(frozen_record);
    result = handoff_request("{\"op\":\"credential.reclaim.commit\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-2\",\"revision\":6}", false, NULL);
    const cJSON *following_revision = cJSON_GetObjectItemCaseSensitive(result, "revision");
    double following_number = cJSON_GetNumberValue(following_revision);
    assert(following_number == 7);
    cJSON_Delete(result);
    frozen_status = load_file(frozen_file, 1, &frozen_record);
    assert(!frozen_record && frozen_status == RECORD_MISSING);
    simulate_reboot();
    result = handoff_request("{\"op\":\"credential.backup\",\"id\":\"acc_handoff\",\"transfer_id\":\"fixture-transfer-2\"}", false, "CREDENTIAL_RECLAIMED");
    assert(!result);
    result = handoff_request("{\"op\":\"account.delete\",\"id\":\"acc_handoff\",\"revision\":1,\"credential_revision\":7}", false, NULL);
    cJSON_Delete(result);
    assert(leases == 0);
    puts("PASS bound credential backup, serialized freeze, reboot/cleanup retry, replacement and revision-guarded delete");
}

static void transport_diagnostics_require_empty_credentials(void)
{
    const char account[] =
        "{\"op\":\"account.put\",\"id\":\"diag\",\"revision\":0,\"value\":"
        "{\"id\":\"diag\",\"provider\":\"deepseek\",\"account_name\":\"diagnostic\",\"remark\":\"\",\"enabled\":false}}";
    cJSON *result = command_ok(account);
    cJSON_Delete(result);
    int id = account_lookup("diag", false);
    assert(id >= 0);
    const char credentials[] =
        "{\"op\":\"credential.copy_static\",\"id\":\"diag\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"diagnostic-key\","
        "\"value\":{\"api_key\":\"SYNTHETIC_DIAGNOSTIC_CREDENTIAL\"}}";
    result = command_ok(credentials);
    cJSON_Delete(result);
    const char bundle[] =
        "{\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,"
        "\"script\":\"return function(c) c.request('GET', 'https://api.deepseek.com/user/balance') end\","
        "\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}";
    cJSON *candidate = cJSON_Parse(bundle);
    bool saved = management_record_store_save(id, 4, 1, candidate);
    cJSON_Delete(candidate);
    assert(saved);

    const char request[] = "{\"op\":\"candidate.test\",\"id\":\"diag\",\"transport_diagnostic\":\"blocking\"}";
    result = command_ok(request);
    const cJSON *scheduled_result = cJSON_GetObjectItemCaseSensitive(result, "result");
    const cJSON *scheduled_job = cJSON_GetObjectItemCaseSensitive(scheduled_result, "job");
    uint32_t job = (uint32_t)cJSON_GetNumberValue(scheduled_job);
    cJSON_Delete(result);
    assert(job);

    unsigned before = http_fixture.requests;
    finish_scheduled(id, true, job);
    cJSON *report = query_result(id);
    const char *error = management_json_string(report, "error");
    int expected = strcmp(error, "TRANSPORT_DIAGNOSTIC_REQUIRES_EMPTY_CREDENTIALS");
    assert(expected == 0);
    assert(http_fixture.requests == before);
    cJSON_Delete(report);
    puts("PASS transport diagnostic refuses stored account credentials");
}

static void long_oauth_header_fits_idf_tx_buffer(void)
{
    const char url[] = "https://chatgpt.com/backend-api/wham/usage";
    const char prefix[] = "{\"kind\":\"http\",\"method\":\"GET\",\"headers\":{\"Authorization\":\"Bearer ";
    const size_t lengths[] = {32, 2048, 3072};
    char request[3400];
    http_fixture.enabled = true;
    http_fixture.override_response = true;
    http_fixture.complete_headers = true;
    http_fixture.expire_after_headers = false;
    http_fixture.status = 200;
    http_fixture.result = ESP_OK;
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
    {
        size_t size = lengths[i];
        size_t pos = sizeof(prefix) - 1;
        memcpy(request, prefix, pos);
        memset(request + pos, 'x', size);
        pos += size;
        int written = snprintf(request + pos, sizeof(request) - pos, "\"},\"url\":\"%s\"}", url);
        assert(written > 0 && (size_t)written < sizeof(request) - pos);
        char response[128];
        context_t context = {0};
        int result = platform_io(&context, request, response, sizeof(response));
        assert(result == 0 && context.http_attempts == 1);
        size_t required = sizeof("Authorization: Bearer \r\n") + size + 2;
        assert((size_t)http_fixture.config.buffer_size_tx >= required);
        if (size == 32)
        {
            assert(http_fixture.config.buffer_size_tx == 2048);
        }
    }
    memset(&http_fixture, 0, sizeof(http_fixture));
    puts("PASS firmware HTTP transmit buffer fits supported OAuth bearer headers");
}

static void forwarded_auth_status_requires_received_headers(void)
{
    const char request[] =
        "{\"kind\":\"http\",\"method\":\"GET\",\"url\":\"https://api.deepseek.com/user/balance\","
        "\"response\":{\"mode\":\"json_select\",\"keep\":[[\"error\"]],"
        "\"max_output_bytes\":1024,\"max_download_bytes\":4096}}";
    const struct
    {
        bool complete_headers;
        bool expire_after_headers;
        int status;
        esp_err_t io_result;
        bool accepted;
        bool timed_out;
    } cases[] = {
        {true, false, 401, ESP_FAIL, true, false},
        {false, false, 401, ESP_FAIL, false, false},
        {true, false, 200, ESP_FAIL, false, false},
        {true, false, 401, ESP_ERR_TIMEOUT, false, true},
        {true, true, 401, ESP_FAIL, false, true},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        http_fixture.enabled = true;
        http_fixture.override_response = true;
        http_fixture.complete_headers = cases[i].complete_headers;
        http_fixture.expire_after_headers = cases[i].expire_after_headers;
        http_fixture.status = cases[i].status;
        http_fixture.result = cases[i].io_result;

        context_t context = {0};
        context.evidence = cJSON_CreateArray();
        assert(context.evidence);
        char out[256] = {0};
        unsigned before = http_fixture.requests;
        int result = platform_io(&context, request, out, sizeof(out));
        assert(http_fixture.requests == before + 1);
        cJSON *response = cJSON_Parse(out);
        const cJSON *status = cJSON_GetObjectItemCaseSensitive(response, "status");
        int evidence_count = cJSON_GetArraySize(context.evidence);
        if (cases[i].accepted)
        {
            const cJSON *body = cJSON_GetObjectItemCaseSensitive(response, "body");
            double status_code = cJSON_GetNumberValue(status);
            bool has_null_body = cJSON_IsNull(body);
            const cJSON *sample = cJSON_GetArrayItem(context.evidence, 0);
            const cJSON *captured_body = cJSON_GetObjectItemCaseSensitive(sample, "body");
            bool captured_null = cJSON_IsNull(captured_body);
            assert(result == 0 && status_code == 401 && has_null_body);
            assert(evidence_count == 1 && captured_null);
        }
        else
        {
            assert(result != 0 && !status && evidence_count == 0);
            if (cases[i].timed_out)
            {
                const char *error = management_json_string(response, "error");
                int expected = strcmp(error, "HTTP_TIMEOUT");
                assert(expected == 0);
            }
        }
        cJSON_Delete(response);
        cJSON_Delete(context.evidence);
    }

    http_fixture.complete_headers = true;
    http_fixture.expire_after_headers = false;
    http_fixture.status = 401;
    http_fixture.result = ESP_FAIL;
    const char script[] =
        "return function(ctx) local r=ctx.request('GET','https://api.deepseek.com/user/balance') "
        "return {metrics={{tag='http',label='HTTP',unit='code',value=r.status}}} end";
    context_t context = {0};
    char out[8192] = {0};
    int ran = aqm_run(script, "{}", "[\"api.deepseek.com\"]", 1770000000,
                      platform_io, clock_ms, &context, out, sizeof(out));
    assert(ran == 0);
    cJSON *report = cJSON_Parse(out);
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(report, "ok");
    bool succeeded = cJSON_IsTrue(ok);
    const cJSON *trace = cJSON_GetObjectItemCaseSensitive(report, "trace");
    const cJSON *step = cJSON_GetArrayItem(trace, 0);
    const cJSON *status = cJSON_GetObjectItemCaseSensitive(step, "status");
    double code = cJSON_GetNumberValue(status);
    assert(succeeded && code == 401);
    cJSON_Delete(report);

    memset(&http_fixture, 0, sizeof(http_fixture));
    puts("PASS parsed HTTP 401 survives disabled auth retry; incomplete body, other failures and deadline handled");
}

static void candidate_http_budget_blocks_before_send(void)
{
    const char account[] =
        "{\"op\":\"account.put\",\"id\":\"budget\",\"revision\":0,\"value\":"
        "{\"id\":\"budget\",\"provider\":\"deepseek\",\"account_name\":\"budget\",\"remark\":\"\",\"enabled\":false}}";
    cJSON *result = command_ok(account);
    cJSON_Delete(result);
    int id = account_lookup("budget", false);
    assert(id >= 0);
    cJSON *empty = cJSON_CreateObject();
    assert(management_record_store_save(id, 1, 1, empty));
    cJSON_Delete(empty);
    const char bundle[] =
        "{\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,"
        "\"script\":\"return function(c) c.request('GET','https://api.deepseek.com/user/balance');"
        " c.request('GET','https://api.deepseek.com/user/balance') end\","
        "\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}";
    cJSON *candidate = cJSON_Parse(bundle);
    bool saved = management_record_store_save(id, 4, 1, candidate);
    cJSON_Delete(candidate);
    assert(saved);

    const char invalid[] = "{\"op\":\"candidate.test\",\"id\":\"budget\",\"max_http_requests\":1.5}";
    char *response = management_dispatch(invalid, true);
    result = cJSON_Parse(response);
    free(response);
    const char *invalid_error = management_json_string(result, "error");
    int invalid_limit = strcmp(invalid_error, "INVALID_HTTP_REQUEST_LIMIT");
    assert(invalid_limit == 0);
    cJSON_Delete(result);

    const char request[] = "{\"op\":\"candidate.test\",\"id\":\"budget\",\"max_http_requests\":1}";
    result = command_ok(request);
    const cJSON *scheduled = cJSON_GetObjectItemCaseSensitive(result, "result");
    const cJSON *scheduled_job = cJSON_GetObjectItemCaseSensitive(scheduled, "job");
    uint32_t job = (uint32_t)cJSON_GetNumberValue(scheduled_job);
    cJSON_Delete(result);
    assert(job);

    http_fixture.enabled = true;
    http_fixture.override_response = true;
    http_fixture.complete_headers = true;
    http_fixture.status = 200;
    http_fixture.result = ESP_OK;
    unsigned before = http_fixture.requests;
    finish_scheduled(id, true, job);
    result = query_result(id);
    const cJSON *attempts = cJSON_GetObjectItemCaseSensitive(result, "http_attempts");
    double sent = cJSON_GetNumberValue(attempts);
    const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(result, "metrics");
    const cJSON *requests = cJSON_GetObjectItemCaseSensitive(metrics, "requests");
    double intents = cJSON_GetNumberValue(requests);
    const char *error = management_json_string(result, "error");
    int budget_reached = strcmp(error, "HTTP_COUNT_LIMIT");
    assert(budget_reached == 0 && sent == 1 && intents == 2);
    assert(http_fixture.requests == before + 1);
    cJSON_Delete(result);
    memset(&http_fixture, 0, sizeof(http_fixture));
    puts("PASS candidate HTTP limit blocks the second request and reports one upstream attempt");
}

static void deferred_activation_and_refresh(void)
{
    cJSON *reply = command_ok("{\"op\":\"account.put\",\"id\":\"acc_deferred\",\"revision\":0,\"value\":{"
                              "\"id\":\"acc_deferred\",\"provider\":\"deepseek\",\"account_name\":\"deferred\","
                              "\"remark\":\"\",\"enabled\":true}}");
    cJSON_Delete(reply);
    reply = command_ok("{\"op\":\"credential.copy_static\",\"id\":\"acc_deferred\",\"device_id\":\"AQM-000102030405\",\"revision\":0,\"transfer_id\":\"deferred-key\","
                       "\"value\":{\"access_token\":\"fixture-only\"}}");
    cJSON_Delete(reply);
    reply = command_ok("{\"op\":\"record.put\",\"id\":\"acc_deferred\",\"kind\":\"candidate\",\"revision\":0,\"value\":{"
                       "\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,"
                       "\"script\":\"return function(c) return {metrics={{tag='balance',label='Balance',value=19,unit='USD'}}} end\","
                       "\"layout\":{\"schema\":\"aqm.card/v2\",\"width\":178,\"height\":138,\"widgets\":[]}}}");
    cJSON_Delete(reply);
    int found = account_lookup("acc_deferred", false);
    assert(found >= 0);
    unsigned id = (unsigned)found;
    net_state = NET_CONNECTED;
    command_error("{\"op\":\"candidate.activate\",\"id\":\"acc_deferred\",\"revision\":0,\"candidate_revision\":1,"
                  "\"account_revision\":1,\"auth_revision\":2,\"deferred\":true}", true, "REVISION_CONFLICT");
    assert_active_bundle(id, 0);
    s_slots[id].failures = 4;
    s_slots[id].config_missing = true;
    reply = command_ok("{\"op\":\"candidate.activate\",\"id\":\"acc_deferred\",\"revision\":0,\"candidate_revision\":1,"
                       "\"account_revision\":1,\"auth_revision\":1,\"deferred\":true}");
    cJSON_Delete(reply);
    assert_active_bundle(id, 1);
    assert(s_slots[id].failures == 0 && !s_slots[id].config_missing);
    assert_unqueried_card(id);
    card_layout_t layout = {0};
    management_card_layout(id, false, &layout);
    assert(layout.valid && layout.revision == 1 && layout.width == AQM_CARD_NARROW_WIDTH);
    reply = command_ok("{\"op\":\"cards.put\",\"id\":\"acc_deferred\",\"revision\":1,\"value\":{"
                       "\"schema\":\"aqm.layouts/v1\","
                       "\"side\":{\"schema\":\"aqm.card/v3\",\"width\":186,\"height\":211,\"widgets\":[]},"
                       "\"stack\":{\"schema\":\"aqm.card/v3\",\"width\":382,\"height\":101,\"widgets\":[]}}}");
    cJSON_Delete(reply);
    management_card_layout(id, false, &layout);
    assert(layout.valid && layout.revision == 1 && layout.width == AQM_CARD_NARROW_WIDTH);
    cJSON_Hooks hooks = {fault_malloc, free};
    invalidate_layout(id, false);
    alloc_count = 0;
    fail_alloc = 1;
    cJSON_InitHooks(&hooks);
    management_card_layout(id, false, &layout);
    cJSON_InitHooks(NULL);
    assert(!s_layout_loaded[id] && layout.valid && layout.revision == 1);
    invalidate_layout(id, true);
    alloc_count = 0;
    cJSON_InitHooks(&hooks);
    management_card_layout(id, false, &layout);
    cJSON_InitHooks(NULL);
    assert(!s_layout_loaded[id] && !layout.valid);
    s_layout_retry_at[id] = 0;
    management_card_layout(id, true, &layout);
    assert(s_layout_loaded[id] && layout.valid && layout.revision == 1);
    assert(layout.width == AQM_CARD_WIDE_WIDTH);
    puts("PASS layout cache preserves a valid layout and retries transient reads after startup");
    uint32_t job = 0, duplicate = 0;
    bool scheduled = query_schedule(id, false, &job);
    bool joined = query_schedule(id, false, &duplicate);
    assert(scheduled && joined && job == duplicate);
    uint32_t record_revision = 0;
    const char *record_error = NULL;
    alloc_count = 0;
    fail_alloc = 1;
    cJSON_InitHooks(&hooks);
    cJSON *failed_read = management_record_read(id, 3, &record_revision, &record_error, NULL);
    cJSON_InitHooks(NULL);
    assert(!failed_read && record_revision == 0 && record_error);
    int transient = strcmp(record_error, "STORAGE_READ_FAILED");
    assert(transient == 0);
    alloc_count = 0;
    cJSON_InitHooks(&hooks);
    finish_scheduled(id, false, job);
    cJSON_InitHooks(NULL);
    fail_alloc = 0;
    assert(s_slots[id].card.data.valid && s_slots[id].card.data.metric_count == 1);
    assert(s_slots[id].card.data.caption[0] == '\0');
    puts("PASS manual refresh recovers a transient bundle read within the same job");
}

static uint64_t run_deadline_clock(void *context)
{
    unsigned *calls = context;
    uint64_t now = *calls == 0 ? 100 : 30100;
    ++*calls;
    return now;
}

static void runtime_boundaries(void)
{
    static const char *simple = "return function() return {value=1,unit='count'} end";
    char output[4096];
    int ran = aqm_run(simple, NULL, "[]", 0, NULL, NULL, NULL, output, sizeof(output));
    assert(ran == 0);
    const char *input_error = strstr(output, "\"error\":\"INPUT_SCHEMA\"");
    assert(input_error);
    ran = aqm_run(simple, "{}", NULL, 0, NULL, NULL, NULL, output, sizeof(output));
    assert(ran == 0);
    input_error = strstr(output, "\"error\":\"INPUT_SCHEMA\"");
    assert(input_error);

    unsigned clock_calls = 0;
    ran = aqm_run(simple, "{}", "[]", 0, NULL, run_deadline_clock, &clock_calls,
                  output, sizeof(output));
    assert(ran == 0);
    const char *timeout = strstr(output, "\"error\":\"RUN_TIMEOUT\"");
    assert(timeout);

    static const char *native_functions =
        "return function() local dest={} table.move({'b','c','a'},1,3,1,dest) "
        "table.sort(dest) local asc=table.concat(dest) "
        "table.sort(dest,function(a,b) return a>b end) "
        "local text=setmetatable({}, {__index={label=asc..':'..table.concat(dest)}}) "
        "return {value=text.label..':'..('x'):rep(3,'-')..string.rep('',3),unit='test'} end";
    ran = aqm_run(native_functions, "{}", "[]", 0, NULL, NULL, NULL, output, sizeof(output));
    assert(ran == 0);
    const char *native_result = strstr(output, "\"value\":\"abc:cba:x-x-x\"");
    assert(native_result);
    puts("PASS runtime input schema, final deadline, and supported native functions");
}

#ifdef AQM_COLD_HOME_FRAME_TEST
void verify_cold_home_frame(int64_t wall_time);

static void seed_first_frame_account(const char *id, const char *provider, unsigned expected_slot,
                                     const char *script)
{
    char command[768];
    int length = snprintf(command, sizeof(command),
        "{\"op\":\"account.put\",\"id\":\"%s\",\"revision\":0,\"value\":{\"id\":\"%s\","
        "\"provider\":\"%s\",\"account_name\":\"%s\",\"remark\":\"\",\"enabled\":true}}",
        id, id, provider, id);
    assert(length > 0 && (size_t)length < sizeof(command));
    cJSON *result = command_ok(command);
    cJSON_Delete(result);
    int slot = account_lookup(id, false);
    assert(slot == (int)expected_slot);
    if (!script)
    {
        return;
    }
    length = snprintf(command, sizeof(command),
        "{\"op\":\"credential.copy_static\",\"id\":\"%s\",\"device_id\":\"AQM-000102030405\","
        "\"revision\":0,\"transfer_id\":\"first-frame-fixture\",\"value\":{\"api_key\":\"synthetic\"}}", id);
    assert(length > 0 && (size_t)length < sizeof(command));
    result = command_ok(command);
    cJSON_Delete(result);
    length = snprintf(command, sizeof(command),
        "{\"runtime_abi\":2,\"hosts\":[\"api.deepseek.com\"],\"interval_seconds\":60,\"script\":\"%s\"}", script);
    assert(length > 0 && (size_t)length < sizeof(command));
    cJSON *bundle = cJSON_Parse(command);
    assert(bundle);
    bool stored = management_record_store_save(expected_slot, MANAGEMENT_RECORD_BUNDLE, 1, bundle);
    cJSON_Delete(bundle);
    assert(stored);
}

static void seed_first_frame_layout(const char *id, const char *widgets)
{
    char layouts[2600];
    int length = snprintf(layouts, sizeof(layouts),
        "{\"op\":\"cards.put\",\"id\":\"%s\",\"revision\":0,\"value\":{\"schema\":\"aqm.layouts/v1\","
        "\"side\":{\"schema\":\"aqm.card/v3\",\"width\":186,\"height\":211,\"widgets\":[%s]},"
        "\"stack\":{\"schema\":\"aqm.card/v3\",\"width\":382,\"height\":101,\"widgets\":[%s]}}}",
        id, widgets, widgets);
    assert(length > 0 && (size_t)length < sizeof(layouts));
    cJSON *result = command_ok(layouts);
    cJSON_Delete(result);
}

static void seed_first_frame_query(unsigned id)
{
    run_automatic_query(id);
    cJSON *report = query_result(id);
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(report, "ok");
    const cJSON *saved = cJSON_GetObjectItemCaseSensitive(report, "cache_checkpoint_saved");
    bool succeeded = cJSON_IsTrue(ok);
    bool committed = cJSON_IsTrue(saved);
    if (!succeeded || !committed)
    {
        const char *error = management_json_string(report, "error");
        fprintf(stderr, "fixture query failed: %s\n", error);
    }
    assert(succeeded && committed);
    cJSON_Delete(report);
}

static void seed_first_frame(void)
{
    seed_first_frame_account("Gemini", "antigravity", 0,
        "return function(ctx) if ctx.now > 1800000001 then ctx.fail('QUOTA_MISSING') end "
        "local first=ctx.now==1800000000; local left=first and 44 or 57; "
        "return {status='METRICS_TRUNCATED',metrics={{tag='quota.gemini-weekly',label='Gemini Weekly',"
        "value=left,unit='%',remaining_percent=left,reset_at=1800007200},"
        "{tag=first and 'model.old' or 'model.new',label='Model',value=10,unit='%'}}} end");
    seed_first_frame_account("Allowance", "codex", 1,
        "return function() return {metrics={{tag='general.primary_window',label='Allowance',unit='%',remaining_percent=0},"
        "{tag='reset_credits.available_count',label='Reset credits',value=1,unit='count'}}} end");
    seed_first_frame_account("Unreadable", "deepseek", 2, NULL);

    seed_first_frame_layout("Gemini",
        "{\"id\":\"title\",\"type\":\"text\",\"x\":18,\"y\":9,\"width\":151,\"height\":24,"
        "\"font\":18,\"text\":\"\",\"binding\":\"provider_name\"},"
        "{\"id\":\"quota\",\"type\":\"value\",\"x\":10,\"y\":43,\"width\":120,\"height\":28,"
        "\"font\":24,\"text\":\"\",\"binding\":\"value_unit\",\"metric_tag\":\"quota.gemini-weekly\"},"
        "{\"id\":\"reset\",\"type\":\"text\",\"x\":10,\"y\":75,\"width\":166,\"height\":18,"
        "\"font\":12,\"text\":\"\",\"binding\":\"reset_in\",\"metric_tag\":\"quota.gemini-weekly\"}");
    seed_first_frame_layout("Allowance",
        "{\"id\":\"quota\",\"type\":\"value\",\"x\":10,\"y\":30,\"width\":120,\"height\":24,"
        "\"font\":18,\"text\":\"\",\"binding\":\"value\",\"metric_tag\":\"general.primary_window\"},"
        "{\"id\":\"bar\",\"type\":\"bar\",\"x\":10,\"y\":57,\"width\":120,\"height\":5,"
        "\"font\":10,\"text\":\"\",\"binding\":\"remaining_percent\",\"metric_tag\":\"general.primary_window\"},"
        "{\"id\":\"credits\",\"type\":\"value\",\"x\":10,\"y\":68,\"width\":120,\"height\":18,"
        "\"font\":12,\"text\":\"\",\"binding\":\"value_unit\",\"metric_tag\":\"reset_credits.available_count\"}");

    seed_first_frame_query(0);
    seed_first_frame_query(1);
    simulated_wall_time++;
    seed_first_frame_query(0);
    simulated_wall_time++;
    run_automatic_query(0);
    cJSON *failed = query_result(0);
    const cJSON *ok = cJSON_GetObjectItemCaseSensitive(failed, "ok");
    bool rejected = cJSON_IsFalse(ok);
    assert(rejected);
    cJSON_Delete(failed);
    /* Return without quiescing storage or transferring any in-memory state. */
}

static void seed_boot_worker(void)
{
    const char *script = "return function(c) c.request('GET','https://api.deepseek.com/user/balance'); "
                         "return {metrics={{tag='balance',label='Balance',value=42,unit='USD'}}} end";
    seed_first_frame_account("cached", "deepseek", 0, script);
    seed_first_frame_account("uncached", "deepseek", 1, script);
    http_fixture.enabled = true;
    http_fixture.override_response = true;
    http_fixture.empty_json_body = true;
    http_fixture.complete_headers = true;
    http_fixture.status = 200;
    http_fixture.result = ESP_OK;
    seed_first_frame_query(0);
    assert(http_fixture.requests == 1);
}

static void verify_boot_worker(void)
{
    http_fixture.enabled = true;
    http_fixture.override_response = true;
    http_fixture.empty_json_body = true;
    http_fixture.complete_headers = true;
    http_fixture.status = 200;
    http_fixture.result = ESP_OK;
    assert(s_slots[0].enabled && s_slots[1].enabled && s_slots[0].card.data.valid);
    TickType_t delay = run_worker_until_wait();
    assert(delay > 0 && http_fixture.requests == 0 && s_jobs == 0);
    printf("offline: requests=%u jobs=%lu wait=%lu ms\n", http_fixture.requests,
           (unsigned long)s_jobs, (unsigned long)delay);
    net_state = NET_CONNECTED;
    query_network_changed();
    delay = run_worker_until_wait();
    assert(delay > 0 && http_fixture.requests == 0 && s_jobs == 0);
    printf("network without time: requests=%u jobs=%lu wait=%lu ms\n", http_fixture.requests,
           (unsigned long)s_jobs, (unsigned long)delay);
    simulated_wall_time = 1800000002;
    query_time_synced(NULL);
    delay = run_worker_until_wait();
    assert(delay > 0 && http_fixture.requests == 2 && s_slots[0].job == 1 && s_slots[1].job == 2);
    printf("after sync: requests=%u cached_job=%lu uncached_job=%lu wait=%lu ms\n",
           http_fixture.requests, (unsigned long)s_slots[0].job, (unsigned long)s_slots[1].job,
           (unsigned long)delay);
    simulated_wall_time = 1800000061;
    fixture_monotonic_us += 59000000;
    delay = run_worker_until_wait();
    assert(delay > 0 && http_fixture.requests == 2);
    simulated_wall_time = 1800000062;
    fixture_monotonic_us += 1000000;
    delay = run_worker_until_wait();
    assert(delay > 0 && http_fixture.requests == 4 && s_slots[0].job == 3 && s_slots[1].job == 4);
    printf("after 60 s: requests=%u cached_job=%lu uncached_job=%lu wait=%lu ms\n",
           http_fixture.requests, (unsigned long)s_slots[0].job, (unsigned long)s_slots[1].job,
           (unsigned long)delay);
    puts("PASS cold worker: both accounts refresh once after sync, wait for interval, then refresh again");
}
#endif

static void seed_boot_priority(void)
{
    const char *commands[] = {
        "{\"op\":\"account.put\",\"id\":\"boot_a\",\"revision\":0,\"value\":{\"id\":\"boot_a\",\"provider\":\"deepseek\",\"account_name\":\"A\",\"remark\":\"\",\"enabled\":true}}",
        "{\"op\":\"account.put\",\"id\":\"boot_b\",\"revision\":0,\"value\":{\"id\":\"boot_b\",\"provider\":\"deepseek\",\"account_name\":\"B\",\"remark\":\"\",\"enabled\":true}}",
        "{\"op\":\"account.put\",\"id\":\"boot_c\",\"revision\":0,\"value\":{\"id\":\"boot_c\",\"provider\":\"deepseek\",\"account_name\":\"C\",\"remark\":\"\",\"enabled\":true}}",
        "{\"op\":\"display.put\",\"revision\":0,\"value\":{\"order\":[\"boot_c\",\"boot_b\",\"boot_a\"],\"home_left\":\"boot_c\",\"home_right\":\"boot_b\"}}"
    };
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
    {
        cJSON *result = command_ok(commands[i]);
        cJSON_Delete(result);
    }
}

static void verify_boot_priority(void)
{
    int a = account_lookup("boot_a", false);
    int b = account_lookup("boot_b", false);
    int c = account_lookup("boot_c", false);
    assert(a == 0 && b == 1 && c == 2);
    unsigned limit = management_account_limit();
    int64_t deadline = INT64_MAX;
    int selected = select_automatic_query(0, 0, &deadline, limit);
    assert(selected == c);
    selected = select_automatic_query(0, 0, &deadline, limit);
    assert(selected == b);
    selected = select_automatic_query(0, 0, &deadline, limit);
    assert(selected == a);
    puts("PASS persisted home order drives automatic query selection before UI startup");
}

#include "snapshot_and_providers.inc"
#include "query_power.inc"

int main(int argc, char **argv)
{
#ifdef AQM_COLD_HOME_FRAME_TEST
    char unreadable_account[128];
    const char *mode = argc == 2 ? argv[1] : "";
    int draw_mode = strcmp(mode, "--draw-cold-home");
    int seed_mode = strcmp(mode, "--seed-cold-home");
    int retry_mode = strcmp(mode, "--verify-home-retry");
    int worker_seed_mode = strcmp(mode, "--seed-boot-worker");
    bool draw = draw_mode == 0;
    bool seed = seed_mode == 0;
    bool retry = retry_mode == 0;
    bool worker_seed = worker_seed_mode == 0;
    int64_t started = fixture_monotonic_us;
    if (draw || retry)
    {
        path(unreadable_account, 2, MANAGEMENT_RECORD_ACCOUNT, "a");
        unreadable_record = unreadable_account;
        net_state = NET_ERROR;
        simulated_clock = true;
        simulated_wall_time = 60;
        fixture_storage_ready_us = started + (draw ? 180000 : 300000);
    }
    else if (seed || worker_seed)
    {
        simulated_clock = true;
        simulated_wall_time = 1800000000;
    }
#else
    (void)argc;
    (void)argv;
#endif
    esp_err_t entropy = management_entropy_bootstrap();
    assert(entropy == ESP_OK);
    esp_err_t initialized = management_init();
    assert(initialized == ESP_OK);
    initialized = query_service_init();
    assert(initialized == ESP_OK);
    if (argc == 2)
    {
        int seed_priority = strcmp(argv[1], "--seed-boot-priority");
        int verify_priority = strcmp(argv[1], "--verify-boot-priority");
        if (seed_priority == 0)
        {
            seed_boot_priority();
            return 0;
        }
        if (verify_priority == 0)
        {
            verify_boot_priority();
            return 0;
        }
    }
#ifdef AQM_COLD_HOME_FRAME_TEST
    if (worker_seed)
    {
        seed_boot_worker();
        memset(&http_fixture, 0, sizeof(http_fixture));
        net_state = NET_ERROR;
        simulated_wall_time = 60;
        simulate_reboot();
        verify_boot_worker();
        return 0;
    }
    if (seed)
    {
        seed_first_frame();
        return 0;
    }
    if (draw)
    {
        int64_t waited = fixture_monotonic_us - started;
        assert(waited == 180000 && s_slots[0].card.data.valid && s_slots[1].card.data.valid);
        verify_cold_home_frame(simulated_wall_time);
        return 0;
    }
    if (retry)
    {
        assert(!s_slots[0].card.data.valid && !s_slots[1].card.data.valid);
        TickType_t delay = run_worker_until_wait();
        assert(delay > 0 && delay <= 100 && !s_slots[0].card.data.valid);
        fixture_monotonic_us += (int64_t)delay * 1000;
        TickType_t next_delay = run_worker_until_wait();
        int64_t waited = fixture_monotonic_us - started;
        assert(waited <= 350000 && s_slots[0].card.data.valid && s_slots[1].card.data.valid);
        assert(next_delay >= 1000 && s_slots[0].job == 0 && s_slots[1].job == 0);
        puts("PASS cold offline startup: the real query worker recovers established values within 350 ms under temporary storage contention");
        return 0;
    }
#endif
    seal_allocation_failures();
    checkpoint_and_recovery();
    legacy_cache_migration();
    settings_recovery();
    offline_activation();
    account_cache_across_oauth_handoff();
    partial_and_percent_only_quota();
    optional_quota_windows();
    antigravity_download_budget();
    credential_backup_and_reclaim();
    transport_diagnostics_require_empty_credentials();
    long_oauth_header_fits_idf_tx_buffer();
    forwarded_auth_status_requires_received_headers();
    candidate_http_budget_blocks_before_send();
    deferred_activation_and_refresh();
    cold_checkpoint_durability();
    reclaim_cache_after_revision_skip();
    runtime_boundaries();
    organization_usage_query();
    snapshot_roundtrip();
    extended_provider_replay();
    query_power_cases();
    return 0;
}
