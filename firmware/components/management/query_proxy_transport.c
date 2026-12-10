#include "query_proxy_transport.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_tls_errors.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "mbedtls/base64.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/ssl.h"

#ifndef MBEDTLS_HAVE_TIME_DATE
#error "Device HTTPS queries require X.509 certificate validity-date checks"
#endif

#define PROXY_BUFFER_CAPACITY 4096
#define SOCKS_NO_AUTH 0x00
#define SOCKS_PASSWORD 0x02

/* The async connect callback returns -1/0/1 for failure/pending/connected. */
typedef enum
{
  PROXY_FAILED = -1,
  PROXY_PENDING = 0,
  PROXY_READY = 1
} proxy_result_t;

typedef enum
{
  PROXY_INIT,
  PROXY_DNS,
  PROXY_TCP,
  PROXY_HTTP_SEND,
  PROXY_HTTP_REPLY,
  PROXY_SOCKS_HELLO,
  PROXY_SOCKS_METHOD,
  PROXY_SOCKS_AUTH,
  PROXY_SOCKS_AUTH_REPLY,
  PROXY_SOCKS_CONNECT,
  PROXY_SOCKS_REPLY,
  PROXY_TLS,
  PROXY_CONNECTED
} proxy_state_t;

typedef struct
{
  /* The DNS callback owns a reference independently of the transport. */
  atomic_uint refs;
  atomic_bool finished;
  bool resolved;
  ip_addr_t address;
  char host[sizeof(((device_proxy_config_t *)0)->host)];
} proxy_dns_t;

typedef struct
{
  const device_proxy_config_t *config;
  int64_t deadline;
  bool async_read;
  int socket_fd;
  proxy_state_t state;
  proxy_dns_t *dns;
  query_proxy_error_t error;
  mbedtls_ssl_context tls;
  mbedtls_ssl_config tls_config;
  unsigned char buffer[PROXY_BUFFER_CAPACITY];
  size_t size;
  size_t cursor;
} proxy_transport_t;

static void release_dns(proxy_dns_t *dns)
{
  unsigned previous = atomic_fetch_sub_explicit(&dns->refs, 1, memory_order_acq_rel);
  if (previous == 1)
  {
    free(dns);
  }
}

static void dns_finished(const char *name, const ip_addr_t *address, void *arg)
{
  (void)name;
  proxy_dns_t *dns = arg;
  if (address)
  {
    dns->address = *address;
    dns->resolved = true;
  }
  atomic_store_explicit(&dns->finished, true, memory_order_release);
  release_dns(dns);
}

static void resolve_dns(void *arg)
{
  proxy_dns_t *dns = arg;
  ip_addr_t address;
  err_t result = dns_gethostbyname_addrtype(dns->host, &address, dns_finished, dns,
                                            LWIP_DNS_ADDRTYPE_DEFAULT);
  if (result != ERR_INPROGRESS)
  {
    dns_finished(dns->host, result == ERR_OK ? &address : NULL, dns);
  }
}

static bool begin_dns(proxy_transport_t *proxy)
{
  proxy_dns_t *dns = calloc(1, sizeof(*dns));
  if (!dns)
  {
    errno = ENOMEM;
    return false;
  }
  memcpy(dns->host, proxy->config->host, sizeof(dns->host));
  atomic_init(&dns->refs, 2);
  atomic_init(&dns->finished, false);
  err_t result = tcpip_try_callback(resolve_dns, dns);
  if (result != ERR_OK)
  {
    free(dns);
    errno = ENOMEM;
    return false;
  }
  proxy->dns = dns;
  return true;
}

static const char *proxy_stage(proxy_state_t state)
{
  switch (state)
  {
  case PROXY_INIT:
  case PROXY_DNS:
    return "proxy_dns";
  case PROXY_TCP:
    return "proxy_tcp";
  case PROXY_SOCKS_HELLO:
  case PROXY_SOCKS_METHOD:
    return "proxy_negotiation";
  case PROXY_SOCKS_AUTH:
  case PROXY_SOCKS_AUTH_REPLY:
    return "proxy_auth";
  case PROXY_TLS:
    return "tls";
  case PROXY_CONNECTED:
    return "http_io";
  default:
    return "proxy_tunnel";
  }
}

static void record_error(proxy_transport_t *proxy, const char *stage,
                         esp_err_t esp_tls_error, int tls_error, int socket_error)
{
  proxy->error.stage = stage;
  proxy->error.esp_tls_error = esp_tls_error;
  proxy->error.tls_error = tls_error;
  proxy->error.socket_error = socket_error;
  errno = socket_error;
}

static bool would_block(int error)
{
  return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
}

static int64_t remaining_time(const proxy_transport_t *proxy)
{
  int64_t now = esp_timer_get_time();
  int64_t remaining = proxy->deadline - now;
  return remaining;
}

static int poll_socket(const proxy_transport_t *proxy, bool write, int64_t timeout)
{
  if (proxy->socket_fd < 0 || proxy->socket_fd >= LWIP_SELECT_MAXNFDS)
  {
    errno = EBADF;
    return -1;
  }
  fd_set ready;
  FD_ZERO(&ready);
  FD_SET(proxy->socket_fd, &ready);
  struct timeval wait = {.tv_sec = (long)(timeout / 1000000),
                         .tv_usec = (long)(timeout % 1000000)};
  int result = select(proxy->socket_fd + 1, write ? NULL : &ready,
                      write ? &ready : NULL, NULL, &wait);
  return result;
}

static proxy_result_t begin_tcp(proxy_transport_t *proxy, const ip_addr_t *address)
{
  union
  {
    struct sockaddr_in ipv4;
#if LWIP_IPV6
    struct sockaddr_in6 ipv6;
#endif
  } remote = {0};
  uint16_t port = htons(proxy->config->port);
  int family = AF_INET;
  socklen_t length;
#if LWIP_IPV6
  bool ipv6 = IP_IS_V6(address);
  if (ipv6)
  {
    const ip6_addr_t *ip = ip_2_ip6(address);
    family = AF_INET6;
    remote.ipv6.sin6_family = AF_INET6;
    remote.ipv6.sin6_port = port;
    inet6_addr_from_ip6addr(&remote.ipv6.sin6_addr, ip);
    remote.ipv6.sin6_scope_id = ip6_addr_zone(ip);
    length = sizeof(remote.ipv6);
  }
  else
#endif
  {
    const ip4_addr_t *ip = ip_2_ip4(address);
    remote.ipv4.sin_family = AF_INET;
    remote.ipv4.sin_port = port;
    inet_addr_from_ip4addr(&remote.ipv4.sin_addr, ip);
    length = sizeof(remote.ipv4);
  }
  proxy->socket_fd = socket(family, SOCK_STREAM, IPPROTO_TCP);
  if (proxy->socket_fd < 0)
  {
    return PROXY_FAILED;
  }
  int nonblocking = fcntl(proxy->socket_fd, F_SETFL, O_NONBLOCK);
  if (nonblocking < 0)
  {
    return PROXY_FAILED;
  }
  int connected = connect(proxy->socket_fd, (const struct sockaddr *)&remote, length);
  if (connected == 0)
  {
    return PROXY_READY;
  }
  if (errno == EINPROGRESS || errno == EALREADY)
  {
    return PROXY_PENDING;
  }
  return PROXY_FAILED;
}

static proxy_result_t finish_tcp(proxy_transport_t *proxy)
{
  int ready = poll_socket(proxy, true, 0);
  if (ready == 0 || (ready < 0 && errno == EINTR))
  {
    return PROXY_PENDING;
  }
  if (ready < 0)
  {
    return PROXY_FAILED;
  }
  int error = 0;
  socklen_t length = sizeof(error);
  int result = getsockopt(proxy->socket_fd, SOL_SOCKET, SO_ERROR, &error, &length);
  if (result < 0)
  {
    return PROXY_FAILED;
  }
  if (error != 0)
  {
    errno = error;
    return PROXY_FAILED;
  }
  return PROXY_READY;
}

static bool begin_http(proxy_transport_t *proxy, const char *host, int port)
{
  char *request = (char *)proxy->buffer;
  const size_t capacity = sizeof(proxy->buffer);
  int length = snprintf(request, capacity, "CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n",
                        host, port, host, port);
  if (length < 0 || (size_t)length >= capacity)
  {
    return false;
  }
  size_t used = (size_t)length;
  if (proxy->config->username[0])
  {
    static const char auth_header[] = "Proxy-Authorization: Basic ";
    if (capacity - used < sizeof(auth_header) + 4)
    {
      return false;
    }
    unsigned char raw[sizeof(proxy->config->username) + sizeof(proxy->config->password)];
    size_t user_length = strlen(proxy->config->username);
    size_t password_length = strlen(proxy->config->password);
    memcpy(raw, proxy->config->username, user_length);
    raw[user_length] = ':';
    memcpy(raw + user_length + 1, proxy->config->password, password_length);
    memcpy(request + used, auth_header, sizeof(auth_header) - 1);
    used += sizeof(auth_header) - 1;
    size_t base64_length;
    int encoded = mbedtls_base64_encode(proxy->buffer + used, capacity - used - 4,
                                       &base64_length, raw, user_length + 1 + password_length);
    mbedtls_platform_zeroize(raw, sizeof(raw));
    if (encoded != 0)
    {
      return false;
    }
    used += base64_length;
    memcpy(request + used, "\r\n", 2);
    used += 2;
  }
  if (capacity - used < 2)
  {
    return false;
  }
  memcpy(request + used, "\r\n", 2);
  proxy->size = used + 2;
  proxy->state = PROXY_HTTP_SEND;
  return true;
}

static void begin_socks(proxy_transport_t *proxy)
{
  proxy->buffer[0] = 5;
  proxy->buffer[1] = 1;
  proxy->buffer[2] = proxy->config->username[0] ? SOCKS_PASSWORD : SOCKS_NO_AUTH;
  proxy->size = 3;
  proxy->state = PROXY_SOCKS_HELLO;
}

static void begin_socks_auth(proxy_transport_t *proxy)
{
  size_t user_length = strlen(proxy->config->username);
  size_t password_length = strlen(proxy->config->password);
  proxy->buffer[0] = 1;
  proxy->buffer[1] = (unsigned char)user_length;
  memcpy(proxy->buffer + 2, proxy->config->username, user_length);
  proxy->buffer[user_length + 2] = (unsigned char)password_length;
  memcpy(proxy->buffer + user_length + 3, proxy->config->password, password_length);
  proxy->size = user_length + password_length + 3;
  proxy->state = PROXY_SOCKS_AUTH;
}

static void begin_socks_connect(proxy_transport_t *proxy, const char *host, int port)
{
  size_t length = strlen(host);
  proxy->buffer[0] = 5;
  proxy->buffer[1] = 1; /* CONNECT */
  proxy->buffer[2] = 0;
  proxy->buffer[3] = 3; /* Resolve the target hostname at the proxy. */
  proxy->buffer[4] = (unsigned char)length;
  memcpy(proxy->buffer + 5, host, length);
  proxy->buffer[length + 5] = (unsigned char)(port >> 8);
  proxy->buffer[length + 6] = (unsigned char)port;
  proxy->size = length + 7;
  proxy->state = PROXY_SOCKS_CONNECT;
}

static proxy_result_t send_proxy_message(proxy_transport_t *proxy)
{
  ssize_t sent = send(proxy->socket_fd, proxy->buffer + proxy->cursor,
                      proxy->size - proxy->cursor, 0);
  bool retry = would_block(errno);
  if (sent < 0 && retry)
  {
    return PROXY_PENDING;
  }
  if (sent <= 0)
  {
    if (sent == 0)
    {
      errno = EPIPE;
    }
    return PROXY_FAILED;
  }
  proxy->cursor += (size_t)sent;
  if (proxy->cursor != proxy->size)
  {
    return PROXY_PENDING;
  }
  mbedtls_platform_zeroize(proxy->buffer, proxy->size);
  proxy->size = 0;
  proxy->cursor = 0;
  return PROXY_READY;
}

static proxy_result_t receive_proxy_message(proxy_transport_t *proxy, size_t limit)
{
  if (proxy->size >= limit)
  {
    return PROXY_READY;
  }
  ssize_t received = recv(proxy->socket_fd, proxy->buffer + proxy->size, limit - proxy->size, 0);
  bool retry = would_block(errno);
  if (received < 0 && retry)
  {
    return PROXY_PENDING;
  }
  if (received <= 0)
  {
    if (received == 0)
    {
      errno = ENOTCONN;
    }
    return PROXY_FAILED;
  }
  proxy->size += (size_t)received;
  return PROXY_READY;
}

static int http_status(const unsigned char *line, size_t length)
{
  if (length < 14)
  {
    return 0;
  }
  int prefix = memcmp(line, "HTTP/1.", 7);
  if (prefix != 0 ||
      (line[7] != '1' && line[7] != '0') || line[8] != ' ' ||
      line[9] < '1' || line[9] > '5' || line[10] < '0' || line[10] > '9' ||
      line[11] < '0' || line[11] > '9' ||
      (line[12] != ' ' && (line[12] != '\r' || line[13] != '\n')))
  {
    return 0;
  }
  int status = 100 * (line[9] - '0') + 10 * (line[10] - '0') + line[11] - '0';
  return status;
}

static proxy_result_t receive_http_reply(proxy_transport_t *proxy)
{
  proxy_result_t received = receive_proxy_message(proxy, sizeof(proxy->buffer));
  if (received != PROXY_READY)
  {
    return received;
  }
  while (proxy->cursor + 4 <= proxy->size)
  {
    int delimiter = memcmp(proxy->buffer + proxy->cursor, "\r\n\r\n", 4);
    if (delimiter != 0)
    {
      proxy->cursor++;
      continue;
    }
    size_t header_end = proxy->cursor + 4;
    int status = http_status(proxy->buffer, header_end);
    if (status >= 200 && status < 300)
    {
      /* Preserve any bytes following the CONNECT response for the TLS BIO. */
      proxy->cursor = header_end;
      return PROXY_READY;
    }
    if (status >= 100 && status < 200 && status != 101)
    {
      proxy->size -= header_end;
      memmove(proxy->buffer, proxy->buffer + header_end, proxy->size);
      proxy->cursor = 0;
      continue;
    }
    const char *stage = status == 407 ? "proxy_auth" : "proxy_tunnel";
    int error = status == 407 ? EACCES : EPROTO;
    record_error(proxy, stage, ESP_OK, 0, error);
    return PROXY_FAILED;
  }
  if (proxy->size == sizeof(proxy->buffer))
  {
    errno = EMSGSIZE;
    return PROXY_FAILED;
  }
  return PROXY_PENDING;
}

static proxy_result_t receive_socks_reply(proxy_transport_t *proxy)
{
  proxy_result_t received = receive_proxy_message(proxy, 4);
  if (received != PROXY_READY)
  {
    return received;
  }
  if (proxy->size < 4)
  {
    return PROXY_PENDING;
  }
  if (proxy->buffer[0] != 5 || proxy->buffer[1] != 0 || proxy->buffer[2] != 0)
  {
    errno = EPROTO;
    return PROXY_FAILED;
  }
  size_t length;
  switch (proxy->buffer[3])
  {
  case 1:
    length = 4 + 4 + 2;
    break;
  case 3:
    received = receive_proxy_message(proxy, 5);
    if (received != PROXY_READY)
    {
      return received;
    }
    if (proxy->buffer[4] == 0)
    {
      errno = EPROTO;
      return PROXY_FAILED;
    }
    length = 5 + proxy->buffer[4] + 2;
    break;
  case 4:
    length = 4 + 16 + 2;
    break;
  default:
    errno = EPROTO;
    return PROXY_FAILED;
  }
  received = receive_proxy_message(proxy, length);
  if (received != PROXY_READY)
  {
    return received;
  }
  if (proxy->size != length)
  {
    return PROXY_PENDING;
  }
  proxy->cursor = length;
  return PROXY_READY;
}

static int tls_send(void *context, const unsigned char *buffer, size_t length)
{
  proxy_transport_t *proxy = context;
  int64_t remaining = remaining_time(proxy);
  if (remaining <= 0)
  {
    return MBEDTLS_ERR_SSL_TIMEOUT;
  }
  ssize_t sent = send(proxy->socket_fd, buffer, length, 0);
  if (sent < 0)
  {
    bool retry = would_block(errno);
    if (retry)
    {
      return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    return MBEDTLS_ERR_NET_SEND_FAILED;
  }
  if (sent == 0 && length > 0)
  {
    errno = EPIPE;
    return MBEDTLS_ERR_NET_SEND_FAILED;
  }
  return (int)sent;
}

static int tls_receive(void *context, unsigned char *buffer, size_t length)
{
  proxy_transport_t *proxy = context;
  int64_t remaining = remaining_time(proxy);
  if (remaining <= 0)
  {
    return MBEDTLS_ERR_SSL_TIMEOUT;
  }
  if (proxy->cursor < proxy->size)
  {
    size_t available = proxy->size - proxy->cursor;
    size_t copied = length < available ? length : available;
    memcpy(buffer, proxy->buffer + proxy->cursor, copied);
    proxy->cursor += copied;
    return (int)copied;
  }
  ssize_t received = recv(proxy->socket_fd, buffer, length, 0);
  if (received < 0)
  {
    bool retry = would_block(errno);
    if (retry)
    {
      return MBEDTLS_ERR_SSL_WANT_READ;
    }
    return MBEDTLS_ERR_NET_RECV_FAILED;
  }
  return (int)received;
}

static proxy_result_t begin_tls(proxy_transport_t *proxy, const char *host)
{
  proxy->state = PROXY_TLS;
  int result = mbedtls_ssl_config_defaults(&proxy->tls_config, MBEDTLS_SSL_IS_CLIENT,
                                           MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (result != 0)
  {
    record_error(proxy, "tls", ESP_ERR_MBEDTLS_SSL_CONFIG_DEFAULTS_FAILED, result, 0);
    return PROXY_FAILED;
  }
  esp_err_t attached = esp_crt_bundle_attach(&proxy->tls_config);
  if (attached != ESP_OK)
  {
    record_error(proxy, "tls_certificate", attached, 0, 0);
    return PROXY_FAILED;
  }
  mbedtls_ssl_conf_authmode(&proxy->tls_config, MBEDTLS_SSL_VERIFY_REQUIRED);
  result = mbedtls_ssl_setup(&proxy->tls, &proxy->tls_config);
  if (result == 0)
  {
    result = mbedtls_ssl_set_hostname(&proxy->tls, host);
  }
  if (result != 0)
  {
    record_error(proxy, "tls", ESP_ERR_MBEDTLS_SSL_SETUP_FAILED, result, 0);
    return PROXY_FAILED;
  }
  mbedtls_ssl_set_bio(&proxy->tls, proxy, tls_send, tls_receive, NULL);
  return PROXY_READY;
}

static proxy_result_t advance_proxy(proxy_transport_t *proxy, const char *host, int port)
{
  proxy_result_t result;
  switch (proxy->state)
  {
  case PROXY_INIT:
  {
    size_t host_length = strlen(host);
    if (host_length == 0 || host_length > 253 || port < 1 || port > UINT16_MAX)
    {
      errno = EINVAL;
      return PROXY_FAILED;
    }
    bool queued = begin_dns(proxy);
    if (!queued)
    {
      return PROXY_FAILED;
    }
    proxy->state = PROXY_DNS;
    return PROXY_PENDING;
  }
  case PROXY_DNS:
  {
    bool finished = atomic_load_explicit(&proxy->dns->finished, memory_order_acquire);
    if (!finished)
    {
      return PROXY_PENDING;
    }
    bool resolved = proxy->dns->resolved;
    ip_addr_t address = proxy->dns->address;
    release_dns(proxy->dns);
    proxy->dns = NULL;
    if (!resolved)
    {
      errno = EHOSTUNREACH;
      return PROXY_FAILED;
    }
    proxy->state = PROXY_TCP;
    result = begin_tcp(proxy, &address);
    if (result != PROXY_READY)
    {
      return result;
    }
    break;
  }
  case PROXY_TCP:
    result = finish_tcp(proxy);
    if (result != PROXY_READY)
    {
      return result;
    }
    break;
  case PROXY_HTTP_SEND:
  case PROXY_SOCKS_HELLO:
  case PROXY_SOCKS_AUTH:
  case PROXY_SOCKS_CONNECT:
    result = send_proxy_message(proxy);
    if (result == PROXY_READY)
    {
      /* Each send state is followed by its corresponding receive state. */
      proxy->state++;
    }
    return result;
  case PROXY_HTTP_REPLY:
    result = receive_http_reply(proxy);
    if (result == PROXY_READY)
    {
      result = begin_tls(proxy, host);
    }
    return result;
  case PROXY_SOCKS_REPLY:
    result = receive_socks_reply(proxy);
    if (result == PROXY_READY)
    {
      result = begin_tls(proxy, host);
    }
    return result;
  case PROXY_SOCKS_METHOD:
  case PROXY_SOCKS_AUTH_REPLY:
  {
    result = receive_proxy_message(proxy, 2);
    if (result != PROXY_READY)
    {
      return result;
    }
    if (proxy->size != 2)
    {
      return PROXY_PENDING;
    }
    proxy->size = 0;
    if (proxy->state == PROXY_SOCKS_METHOD)
    {
      bool authenticated = proxy->config->username[0] != 0;
      unsigned char method = authenticated ? SOCKS_PASSWORD : SOCKS_NO_AUTH;
      if (proxy->buffer[0] != 5)
      {
        errno = EPROTO;
        return PROXY_FAILED;
      }
      if (proxy->buffer[1] != method)
      {
        record_error(proxy, "proxy_auth", ESP_OK, 0, EACCES);
        return PROXY_FAILED;
      }
      if (authenticated)
      {
        begin_socks_auth(proxy);
        return PROXY_READY;
      }
    }
    else if (proxy->buffer[0] != 1 || proxy->buffer[1] != 0)
    {
      errno = EACCES;
      return PROXY_FAILED;
    }
    begin_socks_connect(proxy, host, port);
    return PROXY_READY;
  }
  case PROXY_TLS:
  {
    int handshake = mbedtls_ssl_handshake(&proxy->tls);
    if (handshake == MBEDTLS_ERR_SSL_WANT_READ || handshake == MBEDTLS_ERR_SSL_WANT_WRITE)
    {
      return PROXY_PENDING;
    }
    if (handshake != 0)
    {
      uint32_t flags = mbedtls_ssl_get_verify_result(&proxy->tls);
      if (flags == UINT32_MAX)
      {
        flags = 0;
      }
      proxy->error.tls_flags = (int)flags;
      const char *stage = flags != 0 ? "tls_certificate" : "tls";
      int error = 0;
      if (handshake == MBEDTLS_ERR_SSL_TIMEOUT)
      {
        error = ETIMEDOUT;
      }
      else if (handshake == MBEDTLS_ERR_NET_RECV_FAILED || handshake == MBEDTLS_ERR_NET_SEND_FAILED)
      {
        error = errno;
      }
      record_error(proxy, stage, ESP_ERR_MBEDTLS_SSL_HANDSHAKE_FAILED, handshake, error);
      return PROXY_FAILED;
    }
    proxy->state = PROXY_CONNECTED;
    return PROXY_READY;
  }
  case PROXY_CONNECTED:
    return PROXY_READY;
  }

  if (proxy->config->scheme == DEVICE_PROXY_HTTP)
  {
    bool prepared = begin_http(proxy, host, port);
    if (!prepared)
    {
      record_error(proxy, "proxy_tunnel", ESP_OK, 0, EMSGSIZE);
      return PROXY_FAILED;
    }
  }
  else
  {
    begin_socks(proxy);
  }
  return PROXY_READY;
}

static int proxy_connect_async(esp_transport_handle_t transport, const char *host, int port, int timeout_ms)
{
  (void)timeout_ms;
  proxy_transport_t *proxy = esp_transport_get_context_data(transport);
  if (proxy->state == PROXY_INIT)
  {
    proxy->error = (query_proxy_error_t){0};
  }
  while (proxy->state != PROXY_CONNECTED)
  {
    const char *stage = proxy_stage(proxy->state);
    int64_t remaining = remaining_time(proxy);
    if (remaining <= 0)
    {
      record_error(proxy, stage, ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT, 0, ETIMEDOUT);
      return PROXY_FAILED;
    }
    proxy_result_t advance = advance_proxy(proxy, host, port);
    if (advance != PROXY_READY)
    {
      if (advance == PROXY_FAILED && !proxy->error.stage)
      {
        const char *failure_stage = proxy_stage(proxy->state);
        int socket_error = errno;
        record_error(proxy, failure_stage, ESP_OK, 0, socket_error);
      }
      return advance;
    }
  }
  return PROXY_READY;
}

static int proxy_connect(esp_transport_handle_t transport, const char *host, int port, int timeout_ms)
{
  int result;
  do
  {
    result = proxy_connect_async(transport, host, port, timeout_ms);
    if (result == PROXY_PENDING)
    {
      vTaskDelay(1);
    }
  } while (result == PROXY_PENDING);
  return result;
}

static int proxy_io(esp_transport_handle_t transport, bool write, char *read_buffer,
                    const char *write_buffer, int length)
{
  proxy_transport_t *proxy = esp_transport_get_context_data(transport);
  /* IDF's request-header sender closes the client on a nonpositive write.
   * Keep TLS nonblocking and wait inside the write callback up to the request deadline. */
  while (proxy->state == PROXY_CONNECTED)
  {
    int64_t remaining = remaining_time(proxy);
    if (remaining <= 0)
    {
      break;
    }
    errno = 0;
    int result;
    if (write)
    {
      result = mbedtls_ssl_write(&proxy->tls, (const unsigned char *)write_buffer, length);
    }
    else
    {
      result = mbedtls_ssl_read(&proxy->tls, (unsigned char *)read_buffer, length);
    }
    if (result > 0)
    {
      errno = 0;
      return result;
    }
    if (!write && (result == 0 || result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY))
    {
      record_error(proxy, "http_io", ESP_ERR_ESP_TLS_TCP_CLOSED_FIN, 0, ENOTCONN);
      return ERR_TCP_TRANSPORT_CONNECTION_CLOSED_BY_FIN;
    }
    if (result != MBEDTLS_ERR_SSL_WANT_READ && result != MBEDTLS_ERR_SSL_WANT_WRITE)
    {
      if (result == MBEDTLS_ERR_SSL_TIMEOUT)
      {
        break;
      }
      int error = errno != 0 ? errno : EIO;
      esp_err_t esp_error = write ? ESP_ERR_MBEDTLS_SSL_WRITE_FAILED : ESP_ERR_MBEDTLS_SSL_READ_FAILED;
      record_error(proxy, "http_io", esp_error, result, error);
      return ERR_TCP_TRANSPORT_CONNECTION_FAILED;
    }
    if (!write && proxy->async_read)
    {
      errno = EAGAIN;
      return ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT;
    }
    remaining = remaining_time(proxy);
    if (remaining <= 0)
    {
      break;
    }
    int ready = poll_socket(proxy, result == MBEDTLS_ERR_SSL_WANT_WRITE, remaining);
    if (ready < 0 && errno != EINTR)
    {
      int socket_error = errno;
      record_error(proxy, "http_io", ESP_OK, 0, socket_error);
      return ERR_TCP_TRANSPORT_CONNECTION_FAILED;
    }
  }
  record_error(proxy, "http_io", ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT, 0, ETIMEDOUT);
  return ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT;
}

static int proxy_read(esp_transport_handle_t transport, char *buffer, int length, int timeout_ms)
{
  (void)timeout_ms;
  int result = proxy_io(transport, false, buffer, NULL, length);
  return result;
}

static int proxy_write(esp_transport_handle_t transport, const char *buffer, int length, int timeout_ms)
{
  (void)timeout_ms;
  int sent = 0;
  /* esp_http_client_perform() treats a short asynchronous POST body write
   * as a failed request. mbedTLS can write only one TLS record per call. */
  while (sent < length)
  {
    int result = proxy_io(transport, true, NULL, buffer + sent, length - sent);
    if (result <= 0)
    {
      return result;
    }
    sent += result;
  }
  return sent;
}

static int proxy_poll_read(esp_transport_handle_t transport, int timeout_ms)
{
  proxy_transport_t *proxy = esp_transport_get_context_data(transport);
  int64_t remaining = remaining_time(proxy);
  if (remaining <= 0)
  {
    return 0;
  }
  int checked = mbedtls_ssl_check_pending(&proxy->tls);
  if (checked > 0)
  {
    return 1;
  }
  int64_t requested = (int64_t)timeout_ms * 1000;
  int64_t timeout = timeout_ms < 0 || remaining < requested ? remaining : requested;
  int ready = poll_socket(proxy, false, timeout);
  return ready;
}

static int proxy_poll_write(esp_transport_handle_t transport, int timeout_ms)
{
  proxy_transport_t *proxy = esp_transport_get_context_data(transport);
  int64_t remaining = remaining_time(proxy);
  if (remaining <= 0)
  {
    return 0;
  }
  int64_t requested = (int64_t)timeout_ms * 1000;
  int64_t timeout = timeout_ms < 0 || remaining < requested ? remaining : requested;
  int ready = poll_socket(proxy, true, timeout);
  return ready;
}

static int proxy_close(esp_transport_handle_t transport)
{
  proxy_transport_t *proxy = esp_transport_get_context_data(transport);
  int saved_errno = errno;
  int closed = 0;
  if (proxy->dns)
  {
    release_dns(proxy->dns);
    proxy->dns = NULL;
  }
  if (proxy->socket_fd >= 0)
  {
    closed = close(proxy->socket_fd);
    if (closed < 0 && saved_errno == 0)
    {
      saved_errno = errno;
    }
    proxy->socket_fd = -1;
  }
  mbedtls_ssl_free(&proxy->tls);
  mbedtls_ssl_config_free(&proxy->tls_config);
  mbedtls_platform_zeroize(proxy->buffer, sizeof(proxy->buffer));
  proxy->size = 0;
  proxy->cursor = 0;
  proxy->state = PROXY_INIT;
  errno = saved_errno;
  return closed;
}

static int proxy_destroy(esp_transport_handle_t transport)
{
  proxy_transport_t *proxy = esp_transport_get_context_data(transport);
  int closed = 0;
  if (proxy)
  {
    closed = proxy_close(transport);
    free(proxy);
  }
  return closed;
}

esp_transport_handle_t query_proxy_transport_create(const device_proxy_config_t *config,
                                                     int64_t deadline, bool async_read)
{
  if (!config || !config->enabled ||
      (config->scheme != DEVICE_PROXY_HTTP && config->scheme != DEVICE_PROXY_SOCKS5))
  {
    return NULL;
  }
  proxy_transport_t *proxy = calloc(1, sizeof(*proxy));
  if (!proxy)
  {
    return NULL;
  }
  esp_transport_handle_t transport = esp_transport_init();
  if (!transport)
  {
    free(proxy);
    return NULL;
  }
  proxy->config = config;
  proxy->deadline = deadline;
  proxy->async_read = async_read;
  proxy->socket_fd = -1;
  esp_err_t registered = esp_transport_set_context_data(transport, proxy);
  if (registered == ESP_OK)
  {
    registered = esp_transport_set_func(transport, proxy_connect, proxy_read, proxy_write, proxy_close,
                                        proxy_poll_read, proxy_poll_write, proxy_destroy);
  }
  if (registered != ESP_OK)
  {
    free(proxy);
    esp_err_t destroyed = esp_transport_destroy(transport);
    errno = destroyed == ESP_OK ? EINVAL : EIO;
    return NULL;
  }
  mbedtls_ssl_init(&proxy->tls);
  mbedtls_ssl_config_init(&proxy->tls_config);
  registered = esp_transport_set_async_connect_func(transport, proxy_connect_async);
  if (registered != ESP_OK)
  {
    esp_err_t destroyed = esp_transport_destroy(transport);
    errno = destroyed == ESP_OK ? EINVAL : EIO;
    return NULL;
  }
  return transport;
}

query_proxy_error_t query_proxy_transport_error(esp_transport_handle_t transport)
{
  proxy_transport_t *proxy = esp_transport_get_context_data(transport);
  query_proxy_error_t error = proxy->error;
  if (!error.stage)
  {
    error.stage = proxy_stage(proxy->state);
  }
  return error;
}
