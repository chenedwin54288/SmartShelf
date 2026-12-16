#pragma once
enum WakeCause { ESP_SLEEP_WAKEUP_UNDEFINED, ESP_SLEEP_WAKEUP_ULP, ESP_SLEEP_WAKEUP_EXT1 };
WakeCause esp_sleep_get_wakeup_cause();
