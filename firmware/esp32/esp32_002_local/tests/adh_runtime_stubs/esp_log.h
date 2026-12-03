#pragma once
void adh_test_log(const char *tag, const char *format, ...);
#define ESP_LOGW(...) adh_test_log(__VA_ARGS__)
#define ESP_LOGI(...) adh_test_log(__VA_ARGS__)
