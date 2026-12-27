#include "cfg.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

esp_err_t cfg_nvs(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        e = nvs_flash_erase();
        if (e == ESP_OK) e = nvs_flash_init();
    }
    return e;
}

cfg_t cfg_load(void)
{
    int32_t step = 5, bright = 1, f = 0;
    nvs_handle_t h;
    if (cfg_nvs() == ESP_OK && nvs_open("station", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "step", &step);
        nvs_get_i32(h, "bright", &bright);
        nvs_get_i32(h, "fahrenheit", &f);
        nvs_close(h);
    }
    return (cfg_t){ step, bright, f == 1 };
}

void cfg_save(cfg_t c)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open("station", NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_i32(h, "step", c.step);
        if (e == ESP_OK) e = nvs_set_i32(h, "bright", c.bright);
        if (e == ESP_OK) e = nvs_set_i32(h, "fahrenheit", c.f);
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK) ESP_LOGE("cfg", "settings not saved: %s", esp_err_to_name(e));
}
