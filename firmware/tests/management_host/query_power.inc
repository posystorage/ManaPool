/* In-memory HTTP state for the production platform_io() and its event callback. */
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t handle, const char *body, int length)
{
    assert(handle == &http_fixture);
    if (body)
    {
        assert(!http_fixture.post_body && length > 0);
    }
    else
    {
        assert(http_fixture.post_body && length == 0);
        http_fixture.detached++;
    }
    http_fixture.post_body = body;
    return ESP_OK;
}

esp_http_state_t esp_http_client_get_state(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    return http_fixture.disconnected ? HTTP_STATE_INIT : HTTP_STATE_CONNECTED;
}

bool esp_http_client_is_complete_data_received(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    return !http_fixture.incomplete;
}

bool esp_http_client_is_persistent_connection(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    return http_fixture.persistent;
}

esp_err_t esp_http_client_delete_all_headers(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    http_fixture.cleared++;
    context_t *query = http_fixture.config.user_data;
    if (query->selector)
    {
        http_fixture.downloaded = aqm_select_received(query->selector);
        http_fixture.filtered = aqm_select_output_size(query->selector);
    }
    http_fixture.host_header = false;
    http_fixture.agent_header = false;
    http_fixture.auth_header = false;
    return ESP_OK;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t handle, const char *key, const char *value)
{
    assert(handle == &http_fixture && key && value);
    int host = strcmp(key, "Host");
    int agent = strcmp(key, "User-Agent");
    int auth = strcmp(key, "Authorization");
    if (host == 0)
    {
        http_fixture.host_header = true;
    }
    if (agent == 0)
    {
        http_fixture.agent_header = true;
    }
    if (auth == 0)
    {
        http_fixture.auth_header = true;
    }
    return ESP_OK;
}

esp_err_t esp_http_client_set_url(esp_http_client_handle_t handle, const char *url)
{
    assert(handle == &http_fixture && url);
    http_fixture.config.url = url;
    return ESP_OK;
}

esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t handle, int timeout)
{
    assert(handle == &http_fixture);
    http_fixture.config.timeout_ms = timeout;
    return ESP_OK;
}

esp_err_t esp_http_client_prepare(esp_http_client_handle_t handle)
{
    assert(handle == &http_fixture);
    http_fixture.prepared++;
    return http_fixture.prepare_failure ? ESP_FAIL : ESP_OK;
}

static void fixture_query_request(context_t *query, const char *request, bool wait, bool reuse, bool keep, bool success)
{
    char output[256];
    http_fixture.expect_wait = wait;
    unsigned requests = http_fixture.requests;
    unsigned clients = http_fixture.clients;
    unsigned cleared = http_fixture.cleared;
    uint32_t waits = query->power.wait_count;
    uint32_t reuses = query->power.reuse_count;
    int result = platform_io(query, request, output, sizeof(output));
    assert((result == 0) == success);
    assert(http_fixture.requests == requests + 1 && http_fixture.clients == clients + !reuse);
    assert(query->power.wait_count == waits + wait && query->power.reuse_count == reuses + reuse);
    assert(http_fixture.cleared == cleared + keep);
    assert((query->connection.handle != NULL) == keep);
    assert(fixture_query_guard && !http_fixture.low_power && !query->waiting);
}

static void query_power_cases(void)
{
    const char first[] = "{\"method\":\"GET\",\"url\":\"https://a.example/test\","
                         "\"headers\":{\"Authorization\":\"one\"}}";
    const char second[] = "{\"method\":\"GET\",\"url\":\"https://a.example/other\","
                          "\"headers\":{\"Authorization\":\"one\"},\"timeout_ms\":1450}";
    const char changed[] = "{\"method\":\"GET\",\"url\":\"https://a.example/test\","
                           "\"headers\":{\"Authorization\":\"two\"}}";
    const char foreign[] = "{\"method\":\"GET\",\"url\":\"https://b.example/test\","
                           "\"headers\":{\"Authorization\":\"two\"}}";
    const char query_string[] = "{\"method\":\"GET\",\"url\":\"https://a.example/test?id=1\","
                                "\"headers\":{\"Authorization\":\"one\"}}";
    const char post[] = "{\"method\":\"POST\",\"url\":\"https://a.example/test\","
                        "\"headers\":{\"Authorization\":\"one\"},\"body\":\"{}\"}";
    void *reset = memset(&http_fixture, 0, sizeof(http_fixture));
    assert(reset == &http_fixture);
    http_fixture.enabled = true;
    http_fixture.override_response = true;
    http_fixture.empty_json_body = true;
    http_fixture.complete_headers = true;
    http_fixture.status = 200;
    http_fixture.result = ESP_OK;
    http_fixture.observe_power = true;
    http_fixture.persistent = true;
    http_fixture.permitted = true;
    esp_err_t guard = query_power_acquire();
    assert(guard == ESP_OK);
    context_t query = {.auth = 3, .optimize = true};
    fixture_query_request(&query, first, true, false, true, true);
    fixture_query_request(&query, second, true, true, true, true);
    assert(http_fixture.config.timeout_ms == 1450 && http_fixture.prepared == 1);
    fixture_query_request(&query, changed, true, false, true, true);
    fixture_query_request(&query, foreign, true, false, true, true);
    query.auth++;
    fixture_query_request(&query, foreign, true, false, true, true);
    fixture_query_request(&query, query_string, true, false, false, true);
    fixture_query_request(&query, first, true, false, true, true);
    fixture_query_request(&query, post, false, false, false, true);
    const char models[] = "{\"method\":\"POST\",\"url\":\"https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels\","
                          "\"headers\":{\"Authorization\":\"Bearer one\"},\"body\":{\"project\":\"one\"}}";
    const char summary[] = "{\"method\":\"POST\",\"url\":\"https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary\","
                           "\"headers\":{\"Authorization\":\"Bearer one\"},\"body\":{\"project\":\"two\"}}";
    const char load[] = "{\"method\":\"POST\",\"url\":\"https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist\","
                        "\"headers\":{\"Authorization\":\"Bearer one\",\"x-goog-api-client\":\"test\"},\"body\":{}}";
    const char renewed[] = "{\"method\":\"POST\",\"url\":\"https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels\","
                           "\"headers\":{\"Authorization\":\"Bearer two\"},\"body\":{}}";
    const char token[] = "{\"method\":\"POST\",\"url\":\"https://oauth2.googleapis.com/token\","
                         "\"headers\":{\"Authorization\":\"Bearer one\"},\"body\":{}}";
    const char generic[] = "{\"method\":\"POST\",\"url\":\"https://a.example/quota\","
                           "\"headers\":{\"Authorization\":\"Bearer one\"},\"body\":{}}";
    const char metadata[] = "{\"method\":\"POST\",\"url\":\"https://a.example/second\","
                            "\"headers\":{\"User-Agent\":\"new\",\"Authorization\":\"Bearer one\"},\"body\":{}}";
    const char sensitive[] = "{\"method\":\"POST\",\"url\":\"https://a.example/second\","
                             "\"headers\":{\"Authorization\":\"Bearer one\",\"X-Secret\":\"new\"},\"body\":{}}";
    const char grant[] = "{\"method\":\"POST\",\"url\":\"https://a.example/exchange\","
                         "\"headers\":{\"Authorization\":\"Bearer one\"},\"body\":{\"grant_type\":\"refresh_token\"}}";
    const char client[] = "{\"method\":\"POST\",\"url\":\"https://a.example/second\","
                          "\"headers\":{\"Authorization\":\"Bearer one\",\"X-Private-Api-Client\":\"other\"},\"body\":{}}";
    const char camel[] = "{\"method\":\"POST\",\"url\":\"https://a.example/exchange\","
                         "\"headers\":{\"Authorization\":\"Bearer one\"},\"body\":{\"refreshToken\":\"synthetic\"}}";
    const char refresh[] = "{\"method\":\"POST\",\"url\":\"https://a.example/exchange\","
                           "\"headers\":{\"Authorization\":\"Bearer one\",\"X-Refresh-Token\":\"synthetic\"},\"body\":{}}";
    fixture_query_request(&query, generic, true, false, true, true);
    fixture_query_request(&query, metadata, true, true, true, true);
    fixture_query_request(&query, client, true, false, true, true);
    fixture_query_request(&query, sensitive, true, false, true, true);
    fixture_query_request(&query, grant, false, false, false, true);
    fixture_query_request(&query, camel, false, false, false, true);
    fixture_query_request(&query, refresh, false, false, false, true);
    unsigned detached = http_fixture.detached;
    fixture_query_request(&query, load, true, false, true, true);
    fixture_query_request(&query, models, true, true, true, true);
    fixture_query_request(&query, summary, true, true, true, true);
    fixture_query_request(&query, renewed, true, false, true, true);
    assert(http_fixture.detached == detached + 4 && !http_fixture.post_body);
    fixture_query_request(&query, token, false, false, false, true);
    fixture_query_request(&query, models, true, false, true, true);
    http_fixture.fail_body_write = true;
    fixture_query_request(&query, summary, false, true, false, false);
    assert(query.conservative && !http_fixture.post_body);
    http_fixture.fail_body_write = false;
    fixture_query_request(&query, summary, false, false, false, true);
    query.conservative = false;
    http_fixture.persistent = false;
    fixture_query_request(&query, first, true, false, false, true);
    http_fixture.persistent = true;
    http_fixture.incomplete = true;
    fixture_query_request(&query, first, true, false, false, true);
    http_fixture.incomplete = false;
    http_fixture.status = 302;
    fixture_query_request(&query, first, true, false, false, true);
    http_fixture.status = 200;
    http_fixture.permitted = false;
    fixture_query_request(&query, first, false, false, true, true);
    http_fixture.permitted = true;
    http_fixture.prepare_failure = true;
    fixture_query_request(&query, first, true, false, true, true);
    http_fixture.prepare_failure = false;
    http_fixture.complete_headers = false;
    http_fixture.empty_json_body = false;
    http_fixture.disconnected = true;
    http_fixture.result = ESP_ERR_HTTP_EAGAIN;
    fixture_query_request(&query, second, true, true, false, false);
    assert(query.conservative);
    http_fixture.complete_headers = true;
    http_fixture.empty_json_body = true;
    http_fixture.disconnected = false;
    http_fixture.result = ESP_OK;
    fixture_query_request(&query, first, false, false, false, true);
    assert(http_fixture.clients == http_fixture.closed);
    query_power_release();
    assert(!fixture_query_guard);
    int printed = puts("PASS GET and quota POST guards, body completion, HTTPS reuse, deadline, isolation and no replay");
    assert(printed >= 0);
}
