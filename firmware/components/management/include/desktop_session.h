#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
    DESKTOP_SESSION_OK,
    DESKTOP_SESSION_INVALID,
    DESKTOP_SESSION_MISSING,
} desktop_session_result_t;

typedef struct
{
    bool usb;
    bool lan;
} desktop_session_snapshot_t;

desktop_session_result_t desktop_session_connect(bool usb, uint32_t generation, const char *session_id);
desktop_session_result_t desktop_session_disconnect(bool usb, uint32_t generation, const char *session_id);
desktop_session_result_t desktop_session_heartbeat(bool usb, uint32_t generation, const char *session_id);

/* A NULL ID permits activity from a request already validated for this transport. */
void desktop_session_activity(bool usb, uint32_t generation, const char *session_id);

desktop_session_snapshot_t desktop_session_snapshot(bool usb_connected, uint32_t usb_generation,
                                                    bool lan_usable, bool usb_ota_active,
                                                    bool lan_ota_active);

uint32_t desktop_session_lan_generation(void);
/* Returns whether the caller should notify the UI after releasing its locks. */
bool desktop_session_invalidate_lan(void);
