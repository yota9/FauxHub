#pragma once
// The station's own settings in NVS
#include "esp_err.h"

typedef struct { int step, bright, f; } cfg_t;

esp_err_t cfg_nvs(void);                // prepare NVS, safe to call more than once
cfg_t cfg_load(void);
void  cfg_save(cfg_t c);
