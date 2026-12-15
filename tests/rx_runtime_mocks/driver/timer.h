#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_check.h"
typedef int timer_group_t;
typedef int timer_idx_t;
enum { TIMER_COUNT_UP };
typedef struct { int divider, counter_dir; bool counter_en, alarm_en, auto_reload; } timer_config_t;
esp_err_t timer_init(timer_group_t, timer_idx_t, const timer_config_t *);
esp_err_t timer_isr_callback_add(timer_group_t, timer_idx_t, bool (*)(void *), void *, int);
esp_err_t timer_isr_callback_remove(timer_group_t, timer_idx_t);
esp_err_t timer_deinit(timer_group_t, timer_idx_t);
void timer_group_set_counter_enable_in_isr(timer_group_t, timer_idx_t, int);
esp_err_t timer_set_counter_value(timer_group_t, timer_idx_t, uint64_t);
void timer_group_set_alarm_value_in_isr(timer_group_t, timer_idx_t, uint64_t);
esp_err_t timer_start(timer_group_t, timer_idx_t);
int64_t esp_timer_get_time(void);
