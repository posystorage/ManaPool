#pragma once
#include <stdbool.h>
#include "cJSON.h"
/* Explicit opt-in, provider-field projection. Never a dump of arbitrary responses. */
cJSON *query_evidence_body(const cJSON *value,bool model_map);
cJSON *query_evidence_credentials(const cJSON *value);
