#include "desktop_session.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "ui_events.h"
#include <stddef.h>
#include <string.h>

enum
{
    SESSION_ID_LENGTH = 32,
    SESSION_TIMEOUT_US = 12000000,
};

typedef struct
{
    char id[SESSION_ID_LENGTH + 1];
    uint32_t generation;
    int64_t expires_at;
    esp_timer_handle_t expiry_timer;
} session_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static session_t s_usb;
static session_t s_lan;
static uint32_t s_lan_generation;

static void start_expiry_timer(esp_timer_handle_t timer, int64_t deadline)
{
    int64_t now = esp_timer_get_time();
    uint64_t remaining = deadline > now ? (uint64_t)(deadline - now) : 1;
    /* When a deadline is already armed it is earlier than the renewed lease. */
    esp_err_t started = esp_timer_start_once(timer, remaining);
    (void)started;
}

static void expire_session(void *arg)
{
    session_t *session = arg;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    int64_t deadline = session->expires_at;
    bool expired = deadline != 0 && deadline <= now;
    if (expired)
    {
        session->expires_at = 0;
    }
    esp_timer_handle_t timer = session->expiry_timer;
    portEXIT_CRITICAL(&s_lock);
    if (expired)
    {
        ui_events_post(UI_EVENT_DATA);
    }
    else if (deadline > now)
    {
        start_expiry_timer(timer, deadline);
    }
}

static void schedule_session_expiry(session_t *session)
{
    portENTER_CRITICAL(&s_lock);
    esp_timer_handle_t timer = session->expiry_timer;
    portEXIT_CRITICAL(&s_lock);
    if (!timer)
    {
        esp_timer_handle_t created = NULL;
        const esp_timer_create_args_t args = {
            .callback = expire_session, .arg = session, .dispatch_method = ESP_TIMER_TASK,
            .name = "desktop_lease"
        };
        esp_err_t result = esp_timer_create(&args, &created);
        if (result != ESP_OK)
        {
            return;
        }
        portENTER_CRITICAL(&s_lock);
        if (!session->expiry_timer)
        {
            session->expiry_timer = created;
            created = NULL;
        }
        timer = session->expiry_timer;
        portEXIT_CRITICAL(&s_lock);
        if (created)
        {
            esp_err_t deleted = esp_timer_delete(created);
            (void)deleted;
        }
    }
    portENTER_CRITICAL(&s_lock);
    int64_t deadline = session->expires_at;
    portEXIT_CRITICAL(&s_lock);
    if (deadline)
    {
        start_expiry_timer(timer, deadline);
    }
}

static bool valid_id(const char *id)
{
    if (!id)
    {
        return false;
    }
    for (size_t index = 0; index < SESSION_ID_LENGTH; ++index)
    {
        char digit = id[index];
        bool decimal = digit >= '0' && digit <= '9';
        bool hex = digit >= 'a' && digit <= 'f';
        if (!decimal && !hex)
        {
            return false;
        }
    }
    return id[SESSION_ID_LENGTH] == '\0';
}

static bool matching(const session_t *session, uint32_t generation, const char *id,
                     int64_t now)
{
    if (session->expires_at <= now || generation != session->generation)
    {
        return false;
    }
    if (!id)
    {
        return true;
    }
    int difference = memcmp(session->id, id, sizeof(session->id));
    return difference == 0;
}

desktop_session_result_t desktop_session_connect(bool usb, uint32_t generation, const char *session_id)
{
    bool valid = valid_id(session_id);
    if (!valid)
    {
        return DESKTOP_SESSION_INVALID;
    }

    session_t *session = usb ? &s_usb : &s_lan;
    desktop_session_result_t result = DESKTOP_SESSION_MISSING;
    bool changed = false;
    portENTER_CRITICAL(&s_lock);
    if (usb || generation == s_lan_generation)
    {
        int64_t now = esp_timer_get_time();
        changed = !matching(session, generation, NULL, now);
        for (size_t index = 0; index < sizeof(session->id); ++index)
        {
            session->id[index] = session_id[index];
        }
        session->generation = generation;
        session->expires_at = now + SESSION_TIMEOUT_US;
        result = DESKTOP_SESSION_OK;
    }
    portEXIT_CRITICAL(&s_lock);
    if (result == DESKTOP_SESSION_OK)
    {
        schedule_session_expiry(session);
    }
    if (changed)
    {
        ui_events_post(UI_EVENT_DATA);
    }
    return result;
}

desktop_session_result_t desktop_session_disconnect(bool usb, uint32_t generation, const char *session_id)
{
    bool valid = valid_id(session_id);
    if (!valid)
    {
        return DESKTOP_SESSION_INVALID;
    }

    session_t *session = usb ? &s_usb : &s_lan;
    portENTER_CRITICAL(&s_lock);
    int64_t now = esp_timer_get_time();
    bool active = matching(session, generation, session_id, now);
    if (active)
    {
        session->expires_at = 0;
    }
    portEXIT_CRITICAL(&s_lock);
    if (active)
    {
        ui_events_post(UI_EVENT_DATA);
    }
    return DESKTOP_SESSION_OK;
}

static desktop_session_result_t renew(bool usb, uint32_t generation, const char *session_id)
{
    session_t *session = usb ? &s_usb : &s_lan;
    desktop_session_result_t result = DESKTOP_SESSION_MISSING;
    portENTER_CRITICAL(&s_lock);
    int64_t now = esp_timer_get_time();
    bool active = matching(session, generation, session_id, now);
    if (active)
    {
        session->expires_at = now + SESSION_TIMEOUT_US;
        result = DESKTOP_SESSION_OK;
    }
    portEXIT_CRITICAL(&s_lock);
    return result;
}

desktop_session_result_t desktop_session_heartbeat(bool usb, uint32_t generation, const char *session_id)
{
    bool valid = valid_id(session_id);
    if (!valid)
    {
        return DESKTOP_SESSION_INVALID;
    }

    desktop_session_result_t result = renew(usb, generation, session_id);
    return result;
}

void desktop_session_activity(bool usb, uint32_t generation, const char *session_id)
{
    if (session_id)
    {
        bool valid = valid_id(session_id);
        if (!valid)
        {
            return;
        }
    }

    desktop_session_result_t result = renew(usb, generation, session_id);
    (void)result;
}

desktop_session_snapshot_t desktop_session_snapshot(bool usb_connected, uint32_t usb_generation,
                                                    bool lan_usable, bool usb_ota_active,
                                                    bool lan_ota_active)
{
    portENTER_CRITICAL(&s_lock);
    int64_t now = esp_timer_get_time();
    bool usb_current = usb_generation == s_usb.generation;
    if (!usb_connected && usb_current)
    {
        s_usb.expires_at = 0;
    }
    if (!lan_usable)
    {
        s_lan.expires_at = 0;
    }
    desktop_session_snapshot_t links = {
        .usb = usb_connected && usb_current && now < s_usb.expires_at,
        .lan = lan_usable && now < s_lan.expires_at,
    };
    /* OTA can block control requests. Extend only a currently live session. */
    if (links.usb && usb_ota_active)
    {
        s_usb.expires_at = now + SESSION_TIMEOUT_US;
    }
    if (links.lan && lan_ota_active)
    {
        s_lan.expires_at = now + SESSION_TIMEOUT_US;
    }
    portEXIT_CRITICAL(&s_lock);
    return links;
}

uint32_t desktop_session_lan_generation(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t generation = s_lan_generation;
    portEXIT_CRITICAL(&s_lock);
    return generation;
}

bool desktop_session_invalidate_lan(void)
{
    portENTER_CRITICAL(&s_lock);
    ++s_lan_generation;
    bool changed = s_lan.expires_at != 0;
    s_lan.expires_at = 0;
    portEXIT_CRITICAL(&s_lock);
    return changed;
}
