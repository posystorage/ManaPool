/* Uses offline_test.c's real dispatch, record store, worker and deterministic HTTP fixture. */
#define TEST_TARGET "\"id\":\"extended_test\",\"device_id\":\"AQM-000102030405\","

static unsigned register_test_account(const char *provider)
{
    char request[512];
    int length = snprintf(request, sizeof(request), "{\"op\":\"account.put\"," TEST_TARGET
        "\"revision\":0,\"value\":{\"id\":\"extended_test\",\"account_name\":\"Fixture\","
        "\"remark\":\"\",\"enabled\":true,\"provider\":\"%s\"}}", provider);
    assert(length > 0 && (size_t)length < sizeof(request));
    cJSON *result = command_ok(request);
    cJSON_Delete(result);
    int slot = account_lookup("extended_test", false);
    assert(slot >= 0);
    return (unsigned)slot;
}

static void delete_test_account(unsigned id)
{
    char request[256];
    int length = snprintf(request, sizeof(request), "{\"op\":\"account.delete\"," TEST_TARGET
                          "\"revision\":%u}", (unsigned)s_accounts[id].revision);
    assert(length > 0 && (size_t)length < sizeof(request));
    cJSON *result = command_ok(request);
    cJSON_Delete(result);
}

static void activate_fixture(unsigned id, unsigned auth, const char *expected_error)
{
    char request[512];
    int written = snprintf(request, sizeof(request), "{\"op\":\"candidate.activate\"," TEST_TARGET
        "\"account_revision\":%u,\"candidate_revision\":1,\"revision\":0,\"auth_revision\":%u,\"deferred\":true}",
        (unsigned)s_accounts[id].revision, auth);
    assert(written > 0 && (size_t)written < sizeof(request));
    if (expected_error)
    {
        command_error(request, true, expected_error);
        return;
    }
    cJSON *reply = command_ok(request);
    cJSON_Delete(reply);
}

static void snapshot_roundtrip(void)
{
    const char *stage = "{\"op\":\"record.put\"," TEST_TARGET "\"kind\":\"candidate\",\"revision\":0,"
        "\"value\":{\"runtime_abi\":2,\"interval_seconds\":60,\"snapshot_only\":true,"
        "\"hosts\":[\"snapshot.invalid\"],\"script\":\"return function(c) c.fail('UNREACHABLE') end\"}}";
    const char *copy = "{\"op\":\"credential.copy_static\"," TEST_TARGET
        "\"transfer_id\":\"fixture\",\"revision\":0,\"value\":{\"api_key\":\"synthetic\"}}";
    unsigned id = register_test_account("openai-usage");
    cJSON *reply = command_ok(copy);
    cJSON_Delete(reply);
    reply = command_ok(stage);
    cJSON_Delete(reply);
    activate_fixture(id, 1, "SNAPSHOT_CREDENTIAL_CONFLICT");
    delete_test_account(id);

    id = register_test_account("openai-usage");
    reply = command_ok(stage);
    cJSON_Delete(reply);
    simulated_clock = true;
    simulated_wall_time = 45;
    net_state = NET_UNCONFIGURED;
    activate_fixture(id, 0, NULL);
    command_error(copy, true, "SNAPSHOT_ONLY");
    command_error("{\"op\":\"refresh\"," TEST_TARGET "\"capture\":false}", true, "SNAPSHOT_ONLY");
    command_error("{\"op\":\"snapshot.put\",\"id\":\"extended_test\"}", true, "DEVICE_ID_MISMATCH");
    command_error("{\"op\":\"snapshot.put\"," TEST_TARGET "\"account_revision\":0}", true, "REVISION_CONFLICT");
    const char *format = "{\"op\":\"snapshot.put\"," TEST_TARGET "\"account_revision\":%u,\"bundle_revision\":1,"
        "\"value\":{\"queried_at\":%u,\"data\":{\"metrics\":[{\"tag\":\"quota\",\"value\":%d}],"
        "\"evidence\":\"excluded\",\"credentials\":\"excluded\"}}}";
    char request[512];
    unsigned rev = s_accounts[id].revision;
    int written = snprintf(request, sizeof(request), format, rev, 1800000000U, 89);
    assert(written > 0 && (size_t)written < sizeof(request));
    command_error(request, false, "SNAPSHOT_SECURE_TRANSPORT_REQUIRED");
    reply = command_ok(request);
    cJSON_Delete(reply);
    char *response = management_dispatch_authenticated_lan(request, 1);
    const char *source = strstr(response, "desktop_snapshot");
    assert(source);
    free(response);
    written = snprintf(request, sizeof(request), format, rev, 1799999999U, 11);
    assert(written > 0 && (size_t)written < sizeof(request));
    command_error(request, true, "SNAPSHOT_STALE");
    written = snprintf(request, sizeof(request), format, rev, 1800000000U, 10);
    assert(written > 0 && (size_t)written < sizeof(request));
    command_error(request, true, "SNAPSHOT_STALE");
    restore_cache_display(id);
    assert(s_slots[id].card.data.valid);
    simulate_reboot();
    uint32_t job = 0;
    bool scheduled = query_schedule(id, false, &job);
    assert(!scheduled && !job && s_slots[id].snapshot_only);
    scheduled = query_schedule(id, true, &job);
    assert(!scheduled && !job);
    int64_t deadline = INT64_MAX;
    unsigned start = s_next_account;
    uint32_t served = s_auto_served;
    s_next_account = id;
    s_auto_served = 0;
    int selected = select_automatic_query(1800000000, 1, &deadline, id + 1);
    assert(selected != (int)id);
    s_next_account = start;
    s_auto_served = served;
    card_data_t card = {0};
    query_card(id, &card);
    int match = strcmp(card.caption, "STALE / DESKTOP_SNAPSHOT");
    int amount = strcmp(card.metrics[0].value, "89");
    int timestamp = strcmp(card.updated, "1800000000");
    assert(match == 0 && amount == 0 && timestamp == 0);
    const card_metric_t *first = card_layout_metric(&card, "aqm:metric:1");
    const card_metric_t *absent = card_layout_metric(&card, "aqm:metric:2");
    assert(first == &card.metrics[0] && !absent);
    response = management_dispatch("{\"op\":\"query.result\",\"id\":\"extended_test\"}", true);
    source = strstr(response, "desktop_snapshot");
    const char *sensitive = strstr(response, "excluded");
    assert(source && !sensitive);
    free(response);
    delete_test_account(id);
    int logged = puts("PASS snapshot: no credentials, secure USB/LAN, monotonic revisions and timestamps, offline cold restore");
    (void)logged;
}

static void verify_auth_pause(unsigned id, const char *expected)
{
    cJSON *report = query_result(id);
    const char *error = management_json_string(report, "error");
    int match = strcmp(error, expected);
    assert(match == 0 && s_slots[id].auth_blocked);
    cJSON_Delete(report);
    net_state = NET_ERROR;
    card_data_t card = {0};
    query_card(id, &card);
    const char *reason = strstr(card.caption, expected);
    assert(reason && card.valid && card.metric_count);
    net_state = NET_CONNECTED;
    int64_t deadline = INT64_MAX;
    s_next_account = id;
    s_auto_served = 0;
    s_home_priority[id] = 1;
    int selected = select_automatic_query(simulated_wall_time, INT64_C(1000000000000), &deadline, id + 1);
    assert(selected != (int)id);
    s_home_priority[id] = 0;
}

static void exercise_access_expiry(unsigned id, const char *provider, const char *extra)
{
    simulated_wall_time = 1800000100;
    unsigned requests = http_fixture.requests;
    run_automatic_query(id);
    int copilot = strcmp(provider, "copilot");
    const char *expected = copilot == 0 ? "AUTH_REQUIRED" : "AUTH_RELOGIN_REQUIRED";
    verify_auth_pause(id, expected);
    assert(http_fixture.requests == requests);
    char request[640];
    int length = snprintf(request, sizeof(request), "{\"op\":\"credential.copy_static\"," TEST_TARGET
        "\"transfer_id\":\"replaced\",\"revision\":1,\"value\":{\"provider\":\"%s\","
        "\"access_token\":\"replacement\"%s}}", provider, extra);
    assert(length > 0 && (size_t)length < sizeof(request));
    cJSON *reply = command_ok(request);
    cJSON_Delete(reply);
    assert(!s_slots[id].auth_blocked);
    http_fixture.requests = 0;
    run_automatic_query(id);
    assert(http_fixture.requests == requests && s_slots[id].card.data.valid && !s_slots[id].auth_blocked);
    simulated_wall_time = 1800000000;
}

static void grok_handoff_after_reboot(unsigned id)
{
    const char *backup = "{\"op\":\"credential.backup\"," TEST_TARGET "\"transfer_id\":\"fixture\"}";
    const char *freeze = "{\"op\":\"credential.reclaim\"," TEST_TARGET "\"transfer_id\":\"fixture\"}";
    const char *commit = "{\"op\":\"credential.reclaim.commit\"," TEST_TARGET
        "\"transfer_id\":\"fixture\",\"revision\":3}";
    cJSON *saved = handoff_request(backup, true, NULL);
    const cJSON *credentials = cJSON_GetObjectItemCaseSensitive(saved, "credentials");
    const char *token = management_json_string(credentials, "refresh_token");
    int rotated = strcmp(token, "rotated-rt");
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(saved, "revision");
    double number = cJSON_GetNumberValue(revision);
    assert(rotated == 0 && number == 2);
    cJSON *frozen = handoff_request(freeze, false, NULL);
    const cJSON *copy = cJSON_GetObjectItemCaseSensitive(frozen, "credentials");
    bool equal = cJSON_Compare(credentials, copy, true);
    assert(equal);
    cJSON_Delete(frozen);
    simulate_reboot();
    cJSON *reply = handoff_request(commit, true, NULL);
    assert_completed_handoff(reply);
    cJSON_Delete(reply);
    reply = handoff_request(commit, false, NULL);
    assert_completed_handoff(reply);
    cJSON_Delete(reply);
    command_error(backup, true, "CREDENTIAL_RECLAIMED");
    simulated_wall_time = 1800004000;
    http_fixture.requests = 0;
    run_automatic_query(id);
    verify_auth_pause(id, "AUTH_REFRESH_DEVICE_REQUIRED");
    assert(http_fixture.requests == 0);

    char *payload = cJSON_PrintUnformatted(credentials);
    assert(payload);
    char request[1024];
    int length = snprintf(request, sizeof(request), "{\"op\":\"credential.transfer\"," TEST_TARGET
        "\"transfer_id\":\"second\",\"revision\":4,\"value\":%s}", payload);
    assert(length > 0 && (size_t)length < sizeof(request));
    free(payload);
    cJSON_Delete(saved);
    reply = command_ok(request);
    cJSON_Delete(reply);
    assert(!s_slots[id].auth_blocked);
    length = snprintf(request, sizeof(request), "{\"op\":\"candidate.activate\"," TEST_TARGET
        "\"account_revision\":%u,\"candidate_revision\":1,\"revision\":1,\"auth_revision\":5,\"deferred\":true}",
        (unsigned)s_accounts[id].revision);
    assert(length > 0 && (size_t)length < sizeof(request));
    reply = command_ok(request);
    cJSON_Delete(reply);
    http_fixture.override_response = true;
    http_fixture.status = 429;
    http_fixture.responses[0] = "{}";
    int64_t started = clock_ms(NULL);
    run_automatic_query(id);
    cJSON *limited = query_result(id);
    const char *reason = management_json_string(limited, "error");
    int throttled = strcmp(reason, "AUTH_REFRESH_RATE_LIMITED");
    assert(throttled == 0 && http_fixture.requests == 1 && !s_slots[id].auth_blocked);
    assert(s_slots[id].due >= started + 60000);
    cJSON_Delete(limited);
    simulated_wall_time += 60;
    http_fixture.requests = 0;
    http_fixture.override_response = false;
    http_fixture.responses[0] = "{\"access_token\":\"second-at\",\"refresh_token\":\"second-rt\",\"expires_in\":3600}";
    run_automatic_query(id);
    assert(http_fixture.requests == 2 && !s_slots[id].auth_blocked && s_slots[id].card.data.valid);
    simulate_reboot();
    command_error(backup, true, "TRANSFER_MISMATCH");
    reply = handoff_request("{\"op\":\"credential.backup\"," TEST_TARGET "\"transfer_id\":\"second\"}", true, NULL);
    credentials = cJSON_GetObjectItemCaseSensitive(reply, "credentials");
    token = management_json_string(credentials, "refresh_token");
    rotated = strcmp(token, "second-rt");
    revision = cJSON_GetObjectItemCaseSensitive(reply, "revision");
    number = cJSON_GetNumberValue(revision);
    assert(rotated == 0 && number == 6 && s_slots[id].card.data.valid);
    cJSON_Delete(reply);
    simulated_wall_time = 1800000000;
    int logged = puts("PASS Grok rotation, restart, backup, frozen restart, reclaim retry, redeployment and second rotation");
    (void)logged;
}

static void extended_provider_replay(void)
{
    static const char renewal[] = "{\"access_token\":\"rotated\",\"refresh_token\":\"rotated-rt\",\"expires_in\":3600}";
    static const char resource[] = "{\"data\":{\"resources\":[{\"PackageName\":\"test\","
        "\"CycleCapacitySize\":100,\"CycleCapacityUsed\":25}]}}";
    static const char work_resource[] = "{\"Response\":{\"Data\":{\"Accounts\":[{\"ResourceId\":42,"
        "\"PackageName\":\"test\",\"CycleCapacitySize\":100,\"CycleCapacityUsed\":25}],\"TotalCount\":1}}}";
    static const char quota[] = "{\"usageBreakdownList\":[{\"usageLimit\":100,\"currentUsage\":22}]}";
    static const char pack[] = "{\"data\":{\"user_entitlement_pack_list\":[{\"status\":1,"
        "\"entitlement_base_info\":{\"entitlement_id\":\"base\",\"quota\":{\"basic_usage_limit\":100}},"
        "\"usage\":{\"basic_usage_amount\":25}}]}}";
    static const struct
    {
        const char *provider;
        const char *hosts;
        const char *extra;
        bool rotate;
        const char *responses[3];
    } cases[] = {
        {"copilot", "\"api.github.com\"", "", false, {"{}", "{\"quota_snapshots\":{\"chat\":{\"percent_remaining\":78}}}"}},
        {"grok", "\"cli-chat-proxy.grok.com\",\"auth.x.ai\"", ",\"client_version\":\"1.0\"", true,
            {"{\"config\":{\"creditUsagePercent\":45}}"}},
        {"kiro", "\"management.us-east-1.kiro.dev\",\"prod.us-east-1.auth.desktop.kiro.dev\"",
            ",\"auth_method\":\"social\",\"profile_arn\":\"arn:aws:codewhisperer:us-east-1:123:profile/p\"", true, {quota}},
        {"kiro", "\"management.us-east-1.kiro.dev\",\"oidc.us-east-1.amazonaws.com\"",
            ",\"auth_method\":\"idc\",\"profile_arn\":\"arn:aws:codewhisperer:us-east-1:123:profile/p\","
            "\"client_secret\":\"fixture\",\"idc_region\":\"us-east-1\"", true, {quota}},
        {"codebuddy", "\"www.codebuddy.ai\"", "", true, {resource}},
        {"codebuddy-cn", "\"www.codebuddy.cn\"", "", true, {resource}},
        {"workbuddy", "\"copilot.tencent.com\"", "", true, {"{}", work_resource, work_resource}},
        {"zcode", "\"zcode.z.ai\"", ",\"auth_method\":\"zcode-jwt\",\"app_version\":\"1.0\"", false,
            {"{\"code\":0,\"data\":{\"balances\":[{\"total_units\":100,\"used_units\":12}]}}"}},
        {"trae", "\"grow-normal.trae.ai\"", ",\"routing_region\":\"NORMAL\"", false, {"{}", pack}},
        {"trae-solo", "\"grow-normal.trae.ai\"", ",\"routing_region\":\"NORMAL\"", false, {"{}", pack}},
        {"trae-cn", "\"api.trae.cn\"", ",\"routing_region\":\"CN\"", false, {"{}", pack, "{}"}},
        {"trae-solo-cn", "\"api.trae.cn\"", ",\"routing_region\":\"CN\"", false, {"{}", pack, "{}"}}
    };
    net_state = NET_CONNECTED;
    simulated_clock = true;
    simulated_wall_time = 1800000000;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        unsigned id = register_test_account(cases[i].provider);
        char command[1024];
        int written = snprintf(command, sizeof(command), "{\"op\":\"record.put\"," TEST_TARGET
            "\"kind\":\"candidate\",\"revision\":0,\"value\":{\"runtime_abi\":2,\"interval_seconds\":60,"
            "\"hosts\":[%s],\"script\":\"return function(c) c.fail('NOT_PINNED') end\"}}", cases[i].hosts);
        assert(written > 0 && (size_t)written < sizeof(command));
        cJSON *reply = command_ok(command);
        cJSON_Delete(reply);
        const char *transfer = cases[i].rotate ? "transfer" : "copy_static";
        const char *auth = cases[i].rotate ? ",\"expires_at\":1,\"refresh_token\":\"fixture\",\"client_id\":\"test\"" : ",\"expires_at\":1800000100";
        written = snprintf(command, sizeof(command), "{\"op\":\"credential.%s\"," TEST_TARGET
            "\"transfer_id\":\"fixture\",\"revision\":0,\"value\":{\"provider\":\"%s\","
            "\"access_token\":\"fixture\"%s%s}}", transfer, cases[i].provider, cases[i].extra, auth);
        assert(written > 0 && (size_t)written < sizeof(command));
        reply = command_ok(command);
        cJSON_Delete(reply);
        activate_fixture(id, 1, NULL);
        void *cleared = memset(&http_fixture, 0, sizeof(http_fixture));
        assert(cleared == &http_fixture);
        http_fixture.enabled = true;
        unsigned step = 0;
        if (cases[i].rotate)
        {
            http_fixture.responses[step++] = renewal;
        }
        for (unsigned j = 0; j < 3 && cases[i].responses[j]; j++)
        {
            http_fixture.responses[step++] = cases[i].responses[j];
        }
        run_automatic_query(id);
        const card_compact_t *card = &s_slots[id].card;
        if (!card->data.valid || !card->data.metric_count || http_fixture.requests != step)
        {
            int logged = fprintf(stderr, "Provider replay failed: %s (%s), %u of %u requests\n",
                                 cases[i].provider, card->data.caption, http_fixture.requests, step);
            (void)logged;
        }
        assert(card->data.valid && card->data.metric_count && http_fixture.requests == step);
        int work = strcmp(cases[i].provider, "workbuddy");
        if (work == 0)
        {
            int amount = strcmp(card->metrics[0].value, "75");
            assert(amount == 0 && card->data.metric_count == 1);
        }
        simulate_reboot();
        assert(s_slots[id].card.data.valid);
        uint32_t revision = 0;
        cJSON *credentials = management_record(id, MANAGEMENT_RECORD_CREDENTIALS, &revision);
        assert(credentials && revision == (cases[i].rotate ? 2U : 1U));
        cJSON_Delete(credentials);
        int grok = strcmp(cases[i].provider, "grok");
        if (grok == 0)
        {
            grok_handoff_after_reboot(id);
        }
        if (!cases[i].rotate)
        {
            exercise_access_expiry(id, cases[i].provider, cases[i].extra);
        }
        delete_test_account(id);
    }
    void *cleared = memset(&http_fixture, 0, sizeof(http_fixture));
    assert(cleared == &http_fixture);
    simulated_clock = false;
    int expiry_log = puts("PASS Copilot, ZCode and four Trae variants stop polling on expiry and resume on replacement");
    (void)expiry_log;
    int logged = puts("PASS 11 extended providers, six renewal paths including Kiro social/IdC, pinned scripts and reboot");
    (void)logged;
}
#undef TEST_TARGET
