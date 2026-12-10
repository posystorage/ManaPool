#include "cJSON.h"
#include "card_model.h"
/* nm symbol sizes establish the actual Xtensa ABI, without executing on a board. */
char aqm_cjson_node_size[sizeof(cJSON)];
char aqm_card_data_size[sizeof(card_data_t)];
char aqm_card_layout_size[sizeof(card_layout_t)];
