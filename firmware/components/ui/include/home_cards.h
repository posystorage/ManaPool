#pragma once

#include "card_model.h"

typedef struct aqm_home_cards aqm_home_cards_t;

typedef struct
{
    uint32_t data;
    uint32_t structure;
    bool data_unavailable;
} aqm_home_card_version_t;

/* The collector and renderer use this store from the same UI task. */
aqm_home_cards_t *aqm_home_cards_create(unsigned limit);
void aqm_home_cards_destroy(aqm_home_cards_t *cards);
card_data_t *aqm_home_cards_data_scratch(aqm_home_cards_t *cards);
card_layout_t *aqm_home_cards_layout_scratch(aqm_home_cards_t *cards);
const card_data_header_t *aqm_home_cards_header(const aqm_home_cards_t *cards, unsigned slot, bool preview);
bool aqm_home_cards_set_data(aqm_home_cards_t *cards, unsigned slot, bool preview, const card_data_t *data);
bool aqm_home_cards_set_header(aqm_home_cards_t *cards, unsigned slot, bool preview,
                               const card_data_header_t *header);
bool aqm_home_cards_set_layout(aqm_home_cards_t *cards, unsigned slot, bool preview, const card_layout_t *layout);
void aqm_home_cards_clear(aqm_home_cards_t *cards, unsigned slot, bool preview);
aqm_home_card_version_t aqm_home_cards_version(const aqm_home_cards_t *cards, unsigned slot, bool preview);
void aqm_home_cards_read(const aqm_home_cards_t *cards, unsigned slot, bool preview,
                         card_data_t *data, card_layout_t *layout);
