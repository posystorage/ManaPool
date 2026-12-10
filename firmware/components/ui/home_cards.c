#include "home_cards.h"
#include "card_layout.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

typedef struct
{
    card_compact_t card;
    uint8_t *layout;
    size_t layout_size;
    aqm_home_card_version_t version;
} home_card_record_t;

typedef struct
{
    home_card_record_t *record;
    bool data_unavailable;
} home_card_slot_t;

struct aqm_home_cards
{
    unsigned limit;
    unsigned preview_slot;
    uint32_t revision;
    card_data_t scratch_data;
    card_layout_t scratch_layout;
    home_card_record_t *preview;
    home_card_slot_t slots[];
};

static void *home_allocate(size_t size)
{
#ifdef ESP_PLATFORM
    void *memory = heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    void *memory = calloc(1, size);
#endif
    return memory;
}

aqm_home_cards_t *aqm_home_cards_create(unsigned limit)
{
    aqm_home_cards_t *cards = home_allocate(sizeof(*cards) + limit * sizeof(cards->slots[0]));
    if (cards)
    {
        cards->limit = limit;
        cards->preview_slot = limit;
    }
    return cards;
}

static void free_record(home_card_record_t *record)
{
    if (record)
    {
        card_compact_clear(&record->card);
        free(record->layout);
        free(record);
    }
}

void aqm_home_cards_destroy(aqm_home_cards_t *cards)
{
    if (!cards)
    {
        return;
    }
    for (unsigned slot = 0; slot < cards->limit; slot++)
    {
        free_record(cards->slots[slot].record);
    }
    free_record(cards->preview);
    free(cards);
}

card_layout_t *aqm_home_cards_layout_scratch(aqm_home_cards_t *cards)
{
    return &cards->scratch_layout;
}

card_data_t *aqm_home_cards_data_scratch(aqm_home_cards_t *cards)
{
    return &cards->scratch_data;
}

static const home_card_record_t *find_record(const aqm_home_cards_t *cards, unsigned slot, bool preview)
{
    if (!cards || slot >= cards->limit)
    {
        return NULL;
    }
    const home_card_record_t *record = cards->slots[slot].record;
    if (preview)
    {
        record = slot == cards->preview_slot ? cards->preview : NULL;
    }
    return record;
}

static home_card_record_t *ensure_record(aqm_home_cards_t *cards, unsigned slot, bool preview)
{
    if (!cards || slot >= cards->limit)
    {
        return NULL;
    }
    home_card_record_t **record = &cards->slots[slot].record;
    if (preview)
    {
        if (cards->preview_slot != slot)
        {
            free_record(cards->preview);
            cards->preview = NULL;
            cards->preview_slot = slot;
        }
        record = &cards->preview;
    }
    if (!*record)
    {
        *record = home_allocate(sizeof(**record));
        if (*record)
        {
            (*record)->card.data.remaining_percent = -1;
            (*record)->version.structure = ++cards->revision;
        }
    }
    return *record;
}

const card_data_header_t *aqm_home_cards_header(const aqm_home_cards_t *cards, unsigned slot, bool preview)
{
    const home_card_record_t *record = find_record(cards, slot, preview);
    return record ? &record->card.data : NULL;
}

static bool data_changed(const card_data_header_t *before, const card_data_header_t *after,
                         const card_metric_t *metrics)
{
    const size_t phase = offsetof(card_data_header_t, status_phase);
    const size_t remaining = offsetof(card_data_header_t, remaining_percent);
    const size_t clock = offsetof(card_data_header_t, now);
    int header = memcmp(before, after, phase);
    int fields = memcmp((const uint8_t *)before + remaining,
                        (const uint8_t *)after + remaining, clock - remaining);
    if (header || fields)
    {
        return true;
    }
    if (before->now == after->now)
    {
        return false;
    }
    for (unsigned i = 0; i < after->metric_count; i++)
    {
        const char *reset = metrics[i].reset_at;
        if (reset[0])
        {
            char old_label[32], new_label[32];
            card_reset_in_zh(reset, before->now, old_label, sizeof(old_label));
            card_reset_in_zh(reset, after->now, new_label, sizeof(new_label));
            int diff = strcmp(old_label, new_label);
            if (diff)
            {
                return true;
            }
        }
    }
    return false;
}

static bool update_card(aqm_home_cards_t *cards, home_card_record_t *record,
                        const card_data_header_t *header, const card_metric_t *metrics)
{
    const card_data_header_t *old = &record->card.data;
    unsigned count = header->metric_count;
    bool metrics_changed = count != old->metric_count;
    if (!metrics_changed && count && metrics != record->card.metrics)
    {
        size_t size = count * sizeof(metrics[0]);
        int difference = memcmp(record->card.metrics, metrics, size);
        metrics_changed = difference != 0;
    }
    int name_changed = strcmp(old->name, header->name);
    int identity_changed = strcmp(old->id, header->id);
    bool changed = metrics_changed || data_changed(old, header, metrics);
    if (metrics_changed)
    {
        bool saved = card_compact_store(&record->card, header, metrics);
        if (!saved)
        {
            return false;
        }
    }
    else
    {
        record->card.data = *header;
    }
    if (name_changed || identity_changed)
    {
        record->version.structure = ++cards->revision;
    }
    if (changed)
    {
        record->version.data = ++cards->revision;
    }
    return true;
}

bool aqm_home_cards_set_data(aqm_home_cards_t *cards, unsigned slot, bool preview, const card_data_t *data)
{
    if (data->metric_count > CARD_MAX_METRICS)
    {
        return false;
    }
    home_card_record_t *record = ensure_record(cards, slot, preview);
    bool updated = false;
    if (record)
    {
        updated = update_card(cards, record, &data->data, data->metrics);
    }
    if (!preview && cards && slot < cards->limit)
    {
        cards->slots[slot].data_unavailable = !updated;
    }
    return updated;
}

bool aqm_home_cards_set_header(aqm_home_cards_t *cards, unsigned slot, bool preview,
                               const card_data_header_t *header)
{
    home_card_record_t *record = ensure_record(cards, slot, preview);
    if (!record || header->metric_count != record->card.data.metric_count)
    {
        return false;
    }
    bool updated = update_card(cards, record, header, record->card.metrics);
    return updated;
}

bool aqm_home_cards_set_layout(aqm_home_cards_t *cards, unsigned slot, bool preview, const card_layout_t *layout)
{
    home_card_record_t *record = ensure_record(cards, slot, preview);
    if (!record)
    {
        return false;
    }
    unsigned count = layout->count <= CARD_MAX_WIDGETS ? layout->count : CARD_MAX_WIDGETS;
    size_t size = offsetof(card_layout_t, widgets) + count * sizeof(layout->widgets[0]);
    if (record->layout_size == size)
    {
        int difference = memcmp(record->layout, layout, size);
        if (!difference)
        {
            return true;
        }
    }
    else
    {
        uint8_t *copy = home_allocate(size);
        if (!copy)
        {
            return false;
        }
        free(record->layout);
        record->layout = copy;
        record->layout_size = size;
    }
    memcpy(record->layout, layout, size);
    record->version.structure = ++cards->revision;
    return true;
}

void aqm_home_cards_clear(aqm_home_cards_t *cards, unsigned slot, bool preview)
{
    if (slot >= cards->limit)
    {
        return;
    }
    if (preview)
    {
        if (slot == cards->preview_slot)
        {
            free_record(cards->preview);
            cards->preview = NULL;
            cards->preview_slot = cards->limit;
        }
        return;
    }
    free_record(cards->slots[slot].record);
    cards->slots[slot] = (home_card_slot_t){0};
}

aqm_home_card_version_t aqm_home_cards_version(const aqm_home_cards_t *cards, unsigned slot, bool preview)
{
    const home_card_record_t *record = find_record(cards, slot, preview);
    aqm_home_card_version_t version = {0};
    if (record)
    {
        version = record->version;
    }
    if (!preview && cards && slot < cards->limit)
    {
        version.data_unavailable = cards->slots[slot].data_unavailable;
    }
    return version;
}

void aqm_home_cards_read(const aqm_home_cards_t *cards, unsigned slot, bool preview,
                         card_data_t *data, card_layout_t *layout)
{
    const home_card_record_t *record = find_record(cards, slot, preview);
    if (data)
    {
        if (record)
        {
            card_compact_expand(&record->card, data);
        }
        else
        {
            memset(data, 0, sizeof(*data));
            data->remaining_percent = -1;
        }
        if (!preview && cards && slot < cards->limit && cards->slots[slot].data_unavailable)
        {
            if (data->valid)
            {
                memcpy(data->caption, "STALE / DISPLAY_NO_MEMORY", sizeof("STALE / DISPLAY_NO_MEMORY"));
            }
            else
            {
                memcpy(data->caption, "DISPLAY_NO_MEMORY", sizeof("DISPLAY_NO_MEMORY"));
            }
        }
    }
    if (layout)
    {
        memset(layout, 0, sizeof(*layout));
        if (record && record->layout_size)
        {
            memcpy(layout, record->layout, record->layout_size);
        }
    }
}
