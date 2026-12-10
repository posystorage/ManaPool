#pragma once
#include <stddef.h>
typedef struct aqm_json_selector aqm_json_selector;
/* keep is an array of paths of UTF8 string segments. '*' matches an object key
 * or array element; decimal segments match array indices. Arrays compact their
 * selected elements. No fields are implicitly kept. Parent structure is kept.
 * Limits: 16 paths, 8 segments/path, 256 decoded bytes/key, depth 16,
 * output <=60000 bytes, download <=1048576 bytes. create failure => OPTIONS.
 * feed/finish: 0 success, -1 error. Output is available only after finish succeeds.
 * error: NULL or HTTP_SELECT_JSON/OUTPUT_LIMIT/DOWNLOAD_LIMIT/MEMORY.
 * The HTTP_SELECT_ prefix applies to every code above. */
aqm_json_selector *aqm_select_create(const char *options_json);
int aqm_select_feed(aqm_json_selector *selector,const char *bytes,size_t length);
int aqm_select_finish(aqm_json_selector *selector);
const char *aqm_select_output(const aqm_json_selector *selector);
size_t aqm_select_output_size(const aqm_json_selector *selector);
const char *aqm_select_error(const aqm_json_selector *selector);
size_t aqm_select_received(const aqm_json_selector *selector);
void aqm_select_destroy(aqm_json_selector *selector);
