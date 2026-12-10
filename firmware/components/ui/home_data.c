#include "home_data.h"
#include "card_layout.h"
#include "esp_timer.h"
#include "query_service.h"
#include <stdio.h>
#include <string.h>

int64_t aqm_home_display_now(int64_t wall_time)
{
    /* The query worker uses the same minimum to recognize a usable wall clock. */
    if (wall_time < INT64_C(1700000000) || wall_time > INT64_C(253402300799))
    {
        return 0;
    }
    return wall_time / 60 * 60;
}

static void set_identity(card_data_header_t *card, const management_account_t *account)
{
    const char *display_name = management_account_display_name(account);
    const char *display_remark = management_account_display_remark(account);
    snprintf(card->name, sizeof(card->name), "%s", display_name);
    snprintf(card->id, sizeof(card->id), "%s", account->id);
    snprintf(card->provider, sizeof(card->provider), "%s", account->provider);
    snprintf(card->provider_name, sizeof(card->provider_name), "%s", account->provider);
    snprintf(card->account_name, sizeof(card->account_name), "%s", display_name);
    snprintf(card->remark, sizeof(card->remark), "%s", display_remark);
}

static void retain_card(aqm_home_cards_t *cards, unsigned slot, const management_account_t *account,
                        const card_data_header_t *previous, int64_t display_now)
{
    card_data_header_t header = {.remaining_percent = -1};
    if (previous)
    {
        header = *previous;
    }
    header.now = display_now;
    header.status_icon = CARD_STATUS_ICON_LEFT;
    set_identity(&header, account);
    bool updated = aqm_home_cards_set_header(cards, slot, false, &header);
    (void)updated;
}

bool aqm_home_collect(aqm_snapshot_t *snapshot,
                      management_account_t *accounts,
                      management_home_order_t *order, bool stacked,
                      int64_t wall_time, uint32_t timeout_ms)
{
    int64_t deadline = 0;
    if (timeout_ms)
    {
        int64_t started = esp_timer_get_time();
        deadline = started + (int64_t)timeout_ms * 1000;
    }
    bool collected = management_home_snapshot(accounts, order, timeout_ms);
    snapshot->card_preview_active = false;
    snapshot->card_preview_slot = 0;
    snapshot->account_count = order->count;
    memcpy(snapshot->account_slots, order->slots, sizeof(order->slots));
    int64_t display_now = aqm_home_display_now(wall_time);
    aqm_home_cards_t *cards = snapshot->home_cards;
    bool displayed[AQM_ACCOUNT_MAX] = {0};
    card_data_t *incoming = aqm_home_cards_data_scratch(cards);
    for (unsigned index = 0; index < order->count; index++)
    {
        unsigned slot = order->slots[index];
        displayed[slot] = true;
        const management_account_t *account = &accounts[slot];
        const card_data_header_t *previous = aqm_home_cards_header(cards, slot, false);
        if (previous)
        {
            int identity_changed = strcmp(previous->id, account->id);
            if (identity_changed)
            {
                aqm_home_cards_clear(cards, slot, false);
                previous = NULL;
            }
        }
        uint32_t query_timeout_ms = 0;
        if (timeout_ms)
        {
            int64_t now = esp_timer_get_time();
            if (deadline > now)
            {
                query_timeout_ms = (uint32_t)((deadline - now) / 1000);
            }
        }
        bool read = query_card_for_account(slot, account->id, incoming, query_timeout_ms);
        bool updated = false;
        if (read)
        {
            incoming->now = display_now;
            incoming->status_icon = CARD_STATUS_ICON_LEFT;
            set_identity(&incoming->data, account);
            updated = aqm_home_cards_set_data(cards, slot, false, incoming);
        }
        if (!updated)
        {
            retain_card(cards, slot, account, previous, display_now);
        }
    }
    unsigned limit = management_account_limit();
    for (unsigned slot = 0; slot < limit; slot++)
    {
        if (!displayed[slot])
        {
            aqm_home_cards_clear(cards, slot, false);
        }
    }
    aqm_home_collect_layouts(snapshot, stacked);
    return collected;
}

void aqm_home_collect_layouts(aqm_snapshot_t *snapshot, bool stacked)
{
    aqm_home_cards_t *cards = snapshot->home_cards;
    card_layout_t *layout = aqm_home_cards_layout_scratch(cards);
    for (unsigned index = 0; index < snapshot->account_count; index++)
    {
        unsigned slot = snapshot->account_slots[index];
        bool read = management_card_layout_read(slot, stacked, layout);
        if (read)
        {
            bool updated = aqm_home_cards_set_layout(cards, slot, false, layout);
            (void)updated;
        }
    }
}

bool aqm_home_collect_preview(aqm_snapshot_t *snapshot, const management_account_t *account,
                              unsigned slot, bool stacked, int64_t wall_time,
                              card_status_icon_t status_icon, const cJSON *preview)
{
    aqm_home_cards_t *cards = snapshot->home_cards;
    card_data_t *card = aqm_home_cards_data_scratch(cards);
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(preview, "data");
    card_data_parse(data, card);
    card->now = aqm_home_display_now(wall_time);
    card->status_icon = status_icon;
    set_identity(&card->data, account);
    bool saved_card = aqm_home_cards_set_data(cards, slot, true, card);
    if (!saved_card)
    {
        return false;
    }

    const cJSON *preview_layout = cJSON_GetObjectItemCaseSensitive(preview, "layout");
    card_layout_t *layout = aqm_home_cards_layout_scratch(cards);
    bool valid_layout = card_layout_parse_device(preview_layout, stacked, layout);
    const cJSON *revision = cJSON_GetObjectItemCaseSensitive(preview, "bundle_revision");
    bool revision_number = cJSON_IsNumber(revision);
    if (valid_layout && revision_number)
    {
        layout->revision = (uint32_t)revision->valuedouble | 0x80000000U;
    }
    bool saved_layout = aqm_home_cards_set_layout(cards, slot, true, layout);
    if (!saved_layout)
    {
        aqm_home_cards_clear(cards, slot, true);
        return false;
    }

    /* Scheduled queries exclude disabled accounts. A candidate can show one. */
    if (!account->enabled && snapshot->account_count < AQM_ACCOUNT_MAX)
    {
        snapshot->account_slots[snapshot->account_count++] = slot;
    }
    snapshot->card_preview_active = true;
    snapshot->card_preview_slot = slot;
    return true;
}
