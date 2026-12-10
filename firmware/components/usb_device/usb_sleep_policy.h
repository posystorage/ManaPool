#pragma once
#include <stdbool.h>
#include <stdint.h>

/* A powered hub may bring its host online after VBUS is already present. */
#define USB_ENUMERATION_WINDOW_US INT64_C(5000000)
#define USB_HOST_RETRY_US INT64_C(60000000)

typedef struct
{
    bool powered;
    bool parked;
    int64_t next_change_us;
} usb_sleep_policy_t;

static inline void usb_sleep_policy_update(usb_sleep_policy_t *policy, bool powered,
                                           bool standby, bool host_seen, int64_t now)
{
    if (!powered)
    {
        *policy = (usb_sleep_policy_t){0};
        return;
    }
    if (!policy->powered || (!standby && policy->parked) ||
        (policy->parked && now >= policy->next_change_us))
    {
        policy->parked = false;
        policy->next_change_us = now + USB_ENUMERATION_WINDOW_US;
    }
    policy->powered = true;
    if (!policy->parked && !host_seen && standby && now >= policy->next_change_us)
    {
        policy->parked = true;
        policy->next_change_us = now + USB_HOST_RETRY_US;
    }
}
