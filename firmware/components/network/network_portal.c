#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "network.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static httpd_handle_t s_http;
static int s_dns = -1;
static struct ifreq s_ap_interface;
extern const unsigned char portal_html_start[] asm("_binary_portal_html_start");
extern const unsigned char portal_html_end[] asm("_binary_portal_html_end");
static bool portal_active(void)
{
    network_snapshot_t snapshot = network_snapshot();
    return snapshot.portal_active;
}
static esp_err_t json(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}
static bool authorized(httpd_req_t *req) {
    char token[33];
    bool active = portal_active();
    if (!active)
    {
        return false;
    }
    if (httpd_req_get_hdr_value_len(req, "X-AQM-Token") != 32)
        return false;
    if (httpd_req_get_hdr_value_str(req, "X-AQM-Token", token, sizeof(token)) != ESP_OK)
        return false;
    return network_portal_authorize(token);
}
static void escaped(char *out, size_t cap, const char *text) {
    size_t n = 0;
    static const char hex[] = "0123456789abcdef";
    for (const unsigned char *p = (const unsigned char *)text; *p && n + 7 < cap; p++) {
        unsigned ch = *p;
        if (ch == 34 || ch == 92) {
            out[n++] = 92;
            out[n++] = (char)ch;
        } else if (ch < 32) {
            out[n++] = 92;
            out[n++] = 'u';
            out[n++] = '0';
            out[n++] = '0';
            out[n++] = hex[ch >> 4];
            out[n++] = hex[ch & 15];
        } else
            out[n++] = (char)ch;
    }
    out[n] = 0;
}
static esp_err_t redirect_to_portal(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t result = httpd_resp_send(req, "", 0);
    return result;
}
static esp_err_t index_handler(httpd_req_t *req)
{
    bool active = portal_active();
    if (!active)
    {
        esp_err_t result = json(req, "403 Forbidden", "{\"error\":\"setup interface only\"}");
        return result;
    }
    char host[32];
    size_t host_length = httpd_req_get_hdr_value_len(req, "Host");
    if (host_length > 0)
    {
        esp_err_t result = httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
        if (result != ESP_OK || (strcmp(host, "192.168.4.1") != 0 && strcmp(host, "192.168.4.1:80") != 0))
        {
            result = redirect_to_portal(req);
            return result;
        }
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
                       "connect-src 'self'; frame-ancestors 'none'");
    esp_err_t result = httpd_resp_send(req, (const char *)portal_html_start, portal_html_end - portal_html_start - 1);
    return result;
}
static esp_err_t session_handler(httpd_req_t *req) {
    bool active = portal_active();
    if (!active)
    {
        esp_err_t result = json(req, "403 Forbidden", "{}");
        return result;
    }
    char token[33], body[64];
    network_portal_token(token);
    snprintf(body, sizeof(body), "{\"token\":\"%s\"}", token);
    return json(req, "200 OK", body);
}
static esp_err_t status_handler(httpd_req_t *req) {
    if (!authorized(req))
        return json(req, "403 Forbidden", "{}");
    network_snapshot_t n = network_snapshot();
    char ssid[210], message[780], body[1500];
    escaped(ssid, sizeof(ssid), n.ssid);
    escaped(message, sizeof(message), n.message);
    snprintf(body, sizeof(body),
             "{\"state\":%d,\"saved\":%s,\"ssid\":\"%s\",\"ip\":\"%s\",\"message\":\"%s\","
             "\"scan_busy\":%s,\"connect_pending\":%s}",
             n.state, n.saved ? "true" : "false", ssid, n.ip, message, n.scan_busy ? "true" : "false",
             n.connect_pending ? "true" : "false");
    return json(req, "200 OK", body);
}
static esp_err_t scan_get(httpd_req_t *req) {
    if (!authorized(req))
        return json(req, "403 Forbidden", "{}");
    network_snapshot_t n = network_snapshot();
    char body[4096];
    size_t used =
        (size_t)snprintf(body, sizeof(body), "{\"busy\":%s,\"networks\":[", n.scan_busy ? "true" : "false");
    for (unsigned i = 0; i < n.scan_count; i++) {
        char name[210];
        escaped(name, sizeof(name), n.scan[i].ssid);
        int count =
            snprintf(body + used, sizeof(body) - used, "%s{\"ssid\":\"%s\",\"rssi\":%d,\"secured\":%s}",
                     i ? "," : "", name, n.scan[i].rssi, n.scan[i].secured ? "true" : "false");
        if (count < 0 || (size_t)count >= sizeof(body) - used)
            return json(req, "500 Internal Server Error", "{}");
        used += (size_t)count;
    }
    snprintf(body + used, sizeof(body) - used, "]}");
    return json(req, "200 OK", body);
}
static esp_err_t scan_post(httpd_req_t *req) {
    if (!authorized(req))
        return json(req, "403 Forbidden", "{}");
    esp_err_t ret = network_scan();
    return json(req, ret == ESP_OK ? "202 Accepted" : "409 Conflict",
                ret == ESP_OK ? "{\"accepted\":true}" : "{\"error\":\"设备忙，请稍后重试\"}");
}
static esp_err_t config_post(httpd_req_t *req) {
    if (!authorized(req))
        return json(req, "403 Forbidden", "{}");
    if (req->content_len <= 0 || req->content_len > 384)
        return json(req, "400 Bad Request", "{\"error\":\"请求长度不正确\"}");
    char type[64];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strncmp(type, "application/x-www-form-urlencoded", 33))
        return json(req, "415 Unsupported Media Type", "{}");
    char body[385];
    int used = 0;
    while (used < req->content_len) {
        int count = httpd_req_recv(req, body + used, req->content_len - used);
        if (count <= 0) {
            memset(body, 0, sizeof(body));
            return ESP_FAIL;
        }
        used += count;
    }
    network_credentials_t credentials;
    bool valid = net_parse_credentials(body, (size_t)used, &credentials);
    memset(body, 0, sizeof(body));
    if (!valid) {
        memset(&credentials, 0, sizeof(credentials));
        return json(req, "400 Bad Request",
                    "{\"error\":\"SSID或密码格式不正确；密码为8至63字节，开放网络留空\"}");
    }
    esp_err_t ret = network_submit_credentials(&credentials);
    memset(&credentials, 0, sizeof(credentials));
    return json(req, ret == ESP_OK ? "202 Accepted" : "409 Conflict",
                ret == ESP_OK ? "{\"accepted\":true}" : "{\"error\":\"正在连接，请勿重复提交\"}");
}
static esp_err_t save_post(httpd_req_t *req) {
    if (!authorized(req))
        return json(req, "403 Forbidden", "{}");
    esp_err_t ret = network_retry_save();
    return json(req, ret == ESP_OK ? "202 Accepted" : "409 Conflict", "{}");
}
static esp_err_t not_found(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    bool active = portal_active();
    if (!active)
    {
        esp_err_t result = json(req, "403 Forbidden", "{}");
        return result;
    }
    esp_err_t result = redirect_to_portal(req);
    return result;
}
esp_err_t network_portal_start(void)
{
    if (s_http)
    {
        return ESP_OK;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (ap == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    /* WIFI_EVENT_AP_START brings the netif up asynchronously after APSTA is selected. */
    bool ready = esp_netif_is_netif_up(ap);
    for (unsigned attempt = 0; !ready && attempt < 100; ++attempt)
    {
        vTaskDelay(pdMS_TO_TICKS(20));
        ready = esp_netif_is_netif_up(ap);
    }
    if (!ready)
    {
        return ESP_ERR_TIMEOUT;
    }
    s_ap_interface.ifr_name[0] = '\0';
    esp_err_t ret = esp_netif_get_netif_impl_name(ap, s_ap_interface.ifr_name);
    if (ret != ESP_OK)
    {
        return ret;
    }
    if (s_ap_interface.ifr_name[0] == '\0')
    {
        return ESP_ERR_INVALID_STATE;
    }
    /* Enforce the AP boundary on the listener for both IPv4 and dual-stack sockets. */
    config.if_name = &s_ap_interface;
    /* Captive browsers may include longer User-Agent and client-hint headers. */
    config.max_req_hdr_len = 2048;
    config.stack_size = 10240;
    config.max_uri_handlers = 8;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 3;
    ret = httpd_start(&s_http, &config);
    if (ret != ESP_OK)
    {
        return ret;
    }
    const httpd_uri_t routes[] = {{.uri = "/", .method = HTTP_GET, .handler = index_handler},
                                  {.uri = "/api/session", .method = HTTP_GET, .handler = session_handler},
                                  {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
                                  {.uri = "/api/scan", .method = HTTP_GET, .handler = scan_get},
                                  {.uri = "/api/scan", .method = HTTP_POST, .handler = scan_post},
                                  {.uri = "/api/config", .method = HTTP_POST, .handler = config_post},
                                  {.uri = "/api/save", .method = HTTP_POST, .handler = save_post}};
    for (unsigned i = 0; i < sizeof(routes) / sizeof(routes[0]); i++)
    {
        ret = httpd_register_uri_handler(s_http, &routes[i]);
        if (ret != ESP_OK)
        {
            httpd_stop(s_http);
            s_http = NULL;
            return ret;
        }
    }
    ret = httpd_register_err_handler(s_http, HTTPD_404_NOT_FOUND, not_found);
    if (ret != ESP_OK)
    {
        httpd_stop(s_http);
        s_http = NULL;
        return ret;
    }
    s_dns = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_dns >= 0)
    {
        struct sockaddr_in addr = {
            .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = inet_addr("192.168.4.1")};
        int status = bind(s_dns, (struct sockaddr *)&addr, sizeof(addr));
        if (status == 0)
        {
            status = fcntl(s_dns, F_SETFL, O_NONBLOCK);
        }
        if (status == 0)
        {
            return ESP_OK;
        }
        ESP_LOGE("network_portal", "DNS setup failed (errno %d)", errno);
        close(s_dns);
        s_dns = -1;
    }
    else
    {
        ESP_LOGE("network_portal", "DNS socket failed (errno %d)", errno);
    }
    httpd_stop(s_http);
    s_http = NULL;
    return ESP_FAIL;
}
void network_portal_stop(void) {
    if (s_http) {
        httpd_stop(s_http);
        s_http = NULL;
    }
    if (s_dns >= 0) {
        close(s_dns);
        s_dns = -1;
    }
}
void network_portal_poll_dns(void) {
    if (s_dns < 0)
        return;
    uint8_t packet[512];
    struct sockaddr_in peer;
    socklen_t size = sizeof(peer);
    int count = recvfrom(s_dns, packet, sizeof(packet), 0, (struct sockaddr *)&peer, &size);
    if (count < 17 || packet[4] != 0 || packet[5] != 1 || (packet[2] & 0x80))
        return;
    size_t pos = 12;
    while (pos < (size_t)count && packet[pos]) {
        unsigned len = packet[pos++];
        if (len > 63 || pos + len >= (size_t)count)
            return;
        pos += len;
    }
    if (pos + 5 > (size_t)count || pos + 21 > sizeof(packet))
        return;
    pos++;
    bool a = packet[pos] == 0 && packet[pos + 1] == 1 && packet[pos + 2] == 0 && packet[pos + 3] == 1;
    pos += 4;
    packet[2] = 0x81;
    packet[3] = 0x80;
    packet[6] = 0;
    packet[7] = a ? 1 : 0;
    packet[8] = packet[9] = packet[10] = packet[11] = 0;
    if (a) {
        const uint8_t answer[] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, 192, 168, 4, 1};
        memcpy(packet + pos, answer, sizeof(answer));
        pos += sizeof(answer);
    }
    (void)sendto(s_dns, packet, pos, 0, (struct sockaddr *)&peer, size);
}
