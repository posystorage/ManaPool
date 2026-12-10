#pragma once

#define ESP_LOG_ATTR_TAG(name, text) static const char name[] = text
#define ESP_LOGI(tag, ...) (void)(tag)
#define ESP_LOGW(tag, ...) (void)(tag)
