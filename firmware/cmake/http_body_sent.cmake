# IDF 6.1 reports HEADERS_SENT before writing the POST body. The first
# transport read can block inside perform(), even for an async connection.
# Add one notification to a build-local copy at successful body completion.
# Leave the transport, deadlines, retry paths and the installed IDF untouched.
idf_component_get_property(mp_http_dir esp_http_client COMPONENT_DIR)
idf_component_get_property(mp_http_lib esp_http_client COMPONENT_LIB)
set(mp_http_original "${mp_http_dir}/esp_http_client.c")
get_target_property(mp_http_sources ${mp_http_lib} SOURCES)
if(NOT mp_http_original IN_LIST mp_http_sources)
    message(FATAL_ERROR "Unexpected ESP HTTP client component sources")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mp_http_original}")
file(READ "${mp_http_original}" mp_http_code)
set(mp_http_anchor [=[success:
    client->state = HTTP_STATE_REQ_COMPLETE_DATA;
    return ESP_OK;]=])
string(FIND "${mp_http_code}" "${mp_http_anchor}" mp_first)
string(FIND "${mp_http_code}" "${mp_http_anchor}" mp_last REVERSE)
if(mp_first EQUAL -1 OR NOT mp_first EQUAL mp_last)
    message(FATAL_ERROR "Review esp_http_client_send_post_data for this IDF version")
endif()
set(mp_http_replacement [=[success:
    client->state = HTTP_STATE_REQ_COMPLETE_DATA;
    if (client->post_len > 0)
    {
        extern void manapool_http_body_sent(http_event_handle_cb handler, void *user_data);
        manapool_http_body_sent(client->event_handler, client->user_data);
    }
    return ESP_OK;]=])
string(REPLACE "${mp_http_anchor}" "${mp_http_replacement}" mp_http_code "${mp_http_code}")
set(mp_http_copy "${CMAKE_BINARY_DIR}/manapool_http_client.c")
file(CONFIGURE OUTPUT "${mp_http_copy}" CONTENT "${mp_http_code}" @ONLY)
list(REMOVE_ITEM mp_http_sources "${mp_http_original}")
list(APPEND mp_http_sources "${mp_http_copy}")
set_property(TARGET ${mp_http_lib} PROPERTY SOURCES "${mp_http_sources}")
