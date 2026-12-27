// The station's page and firmware updates from a browser.
// Everything that changes something needs the code from the screen in the X-Code header.
#include "net.h"
#include "net_util.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_flash.h"
#include "esp_flash_partitions.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"

#define TRIAL_MS 180000                 // how long to wait for the new firmware to be confirmed

static const char *TAG = "web";
extern const char page_start[] asm("_binary_index_html_start");
extern const char page_end[]   asm("_binary_index_html_end");

static httpd_handle_t srv;
static volatile int progress = -1;
static uint32_t boot_id;

int web_progress(void) { return progress; }

static esp_err_t send_json(httpd_req_t *r, const char *status, cJSON *j)
{
    char *s = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!s) return httpd_resp_send_500(r);
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_sendstr(r, s);
    free(s);
    return e;
}

static esp_err_t reply(httpd_req_t *r, const char *status, const char *err)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", !err);
    if (err) cJSON_AddStringToObject(j, "error", err);
    return send_json(r, status, j);
}
#define OK(r)            reply(r, "200 OK", NULL)
#define BAD(r, st, text) reply(r, st, text)

static bool allowed(httpd_req_t *r)
{
    char got[16] = "";
    net_view_t v;
    wifi_get(&v);
    if (httpd_req_get_hdr_value_str(r, "X-Code", got, sizeof got) == ESP_OK && net_code_ok(v.code, got)) return true;
    vTaskDelay(pdMS_TO_TICKS(1000));                       // guessing 8 digits would take years
    BAD(r, "403 Forbidden", "Wrong code. It is on the station's Wi-Fi screen.");
    return false;
}

static esp_err_t get_page(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    return httpd_resp_send(r, page_start, page_end - page_start - 1);   // EMBED_TXTFILES adds a zero byte
}

// As in the ESP-IDF example captive_portal: iOS needs a non-empty reply, a redirect alone is not enough
static esp_err_t to_page(httpd_req_t *r, httpd_err_code_t e)
{
    httpd_resp_set_status(r, "303 See Other");
    httpd_resp_set_hdr(r, "Location", "/");
    return httpd_resp_send(r, "Redirect to the station page", HTTPD_RESP_USE_STRLEN);
}

static size_t app_offset(void)                          // address of the first app slot, which is also where the app sits in the combined file
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    return p ? p->address : 0;
}

static esp_err_t get_status(httpd_req_t *r)
{
    static const char *const names[] = { "off", "ap", "joining", "home" };
    const esp_app_desc_t *d = esp_app_get_description();
    net_view_t v;
    wifi_get(&v);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "state", names[v.state]);
    cJSON_AddBoolToObject(j, "ap", v.ap);
    cJSON_AddStringToObject(j, "ssid", v.ssid);
    cJSON_AddStringToObject(j, "ip", v.ip);
    cJSON_AddStringToObject(j, "error", v.err);
    cJSON_AddStringToObject(j, "version", d->version);
    cJSON_AddStringToObject(j, "date", d->date);
    cJSON_AddStringToObject(j, "time", d->time);
    cJSON_AddStringToObject(j, "slot", esp_ota_get_running_partition()->label);
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    cJSON_AddNumberToObject(j, "max", next ? next->size + app_offset() : 0);
    cJSON_AddNumberToObject(j, "trial", trial_left());     // -1: confirmed
    cJSON_AddNumberToObject(j, "boot", boot_id);           // changes at every start
    return send_json(r, "200 OK", j);
}

static esp_err_t get_live(httpd_req_t *r)
{
    live_t l;
    iron_live(&l);
    cJSON *j = cJSON_CreateObject();
    if (l.ok) {
        cJSON_AddNumberToObject(j, "temp", l.temp);
        if (l.known) cJSON_AddNumberToObject(j, "set", l.set);
        cJSON_AddStringToObject(j, "unit", l.f ? "F" : "C");
        cJSON_AddNumberToObject(j, "watts", l.watts);
        if (l.have_volts) cJSON_AddNumberToObject(j, "mv", l.mv);
        cJSON_AddStringToObject(j, "state", l.state);
        cJSON_AddBoolToObject(j, "pending", l.pending);
        cJSON_AddBoolToObject(j, "reject", l.reject);
    } else {
        cJSON_AddStringToObject(j, "title", l.title);
        cJSON_AddStringToObject(j, "line", l.line);
    }
    return send_json(r, "200 OK", j);
}

static esp_err_t get_iron(httpd_req_t *r)
{
    static char b[2048];                                   // the server is single-threaded
    iron_raw(b, sizeof b);
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, b);
}

static esp_err_t get_scan(httpd_req_t *r)
{
    static net_scan_t n[24];
    int c = wifi_scan(n, 24);
    if (c < 0) return BAD(r, "409 Conflict", "The radio is busy. Try again in a few seconds.");
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < c; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", n[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", n[i].rssi);
        cJSON_AddBoolToObject(o, "open", n[i].open);
        cJSON_AddItemToArray(a, o);
    }
    return send_json(r, "200 OK", a);
}

static esp_err_t post_auth(httpd_req_t *r) { return allowed(r) ? OK(r) : ESP_OK; }

static esp_err_t post_forget(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_OK;
    esp_err_t e = OK(r);
    wifi_forget();
    return e;
}

static esp_err_t post_wifi(httpd_req_t *r)
{
    char b[512];
    if (!allowed(r)) return ESP_FAIL;                      // the body was not read, close the connection
    if (r->content_len == 0 || r->content_len >= sizeof b) { BAD(r, "400 Bad Request", "Bad request"); return ESP_FAIL; }
    size_t n = 0;
    while (n < r->content_len) {
        int k = httpd_req_recv(r, b + n, r->content_len - n);
        if (k <= 0) return ESP_FAIL;
        n += k;
    }
    b[n] = 0;
    cJSON *j = cJSON_Parse(b);
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(j, "ssid"));
    const char *p = cJSON_GetStringValue(cJSON_GetObjectItem(j, "pass"));
    esp_err_t e;
    if (!s || !p || !net_creds_ok(s, p)) e = BAD(r, "400 Bad Request", "Enter a network name and a password of 8 to 63 characters, or none for an open network.");
    else { e = OK(r); wifi_join(s, p); }
    cJSON_Delete(j);
    return e;
}

// ---------- update ----------
static void reboot_task(void *arg) { vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart(); }

static int recv_full(httpd_req_t *r, char *b, size_t want)
{
    size_t n = 0; int waits = 0;
    while (n < want) {
        int k = httpd_req_recv(r, b + n, want - n);
        if (k == HTTPD_SOCK_ERR_TIMEOUT && ++waits < 6) continue;   // each wait is 5 s
        if (k <= 0) return -1;
        waits = 0; n += k;
    }
    return n;
}

static const char *const NOT_FW = "This is not a firmware file. Choose build/fauxhub-firmware.bin.";

static bool is_app(const char *b)                       // an app and not a bootloader: it has a description
{
    esp_app_desc_t d;
    memcpy(&d, b + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof d);
    return d.magic_word == ESP_APP_DESC_MAGIC_WORD;
}

static const char *header_problem(const char *b)
{
    esp_image_header_t h;
    memcpy(&h, b, sizeof h);
    if (h.magic != ESP_IMAGE_HEADER_MAGIC) return NOT_FW;
    return h.chip_id == CONFIG_IDF_FIRMWARE_CHIP_ID ? NULL : "This firmware is for another chip.";
}

static const char *app_problem(const char *b)
{
    const char *e = header_problem(b);
    if (e) return e;
    if (!is_app(b)) return NOT_FW;
    esp_app_desc_t d;
    memcpy(&d, b + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof d);
    return strncmp(d.project_name, esp_app_get_description()->project_name, sizeof d.project_name) ? "This firmware is not for the station." : NULL;
}

// The new app expects the flash layout from its own file. The layout cannot be changed from a browser.
static const char *layout_problem(const char *b)
{
    static char mine[ESP_PARTITION_TABLE_MAX_LEN];
    if (esp_flash_read(NULL, mine, CONFIG_PARTITION_TABLE_OFFSET, sizeof mine) != ESP_OK) return "Could not read the flash layout.";
    return memcmp(mine, b, sizeof mine) ? "This firmware changes the flash layout. Flash it over USB." : NULL;
}

// Accepts the combined file for USB (bootloader, layout, app) as well as the app alone.
// Only the app is taken from the combined file: it sits there at the same address as ota_0 in flash.
static esp_err_t post_update(httpd_req_t *r)
{
    static char b[4096];                                   // the layout and the app start on a 4 KB boundary
    const size_t head = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t);
    if (!allowed(r)) return ESP_FAIL;
    if (progress == 101) { BAD(r, "409 Conflict", "The station is restarting."); return ESP_FAIL; }

    const esp_partition_t *p = esp_ota_get_next_update_partition(NULL);
    const size_t total = r->content_len, app_at = app_offset();
    if (!p || !app_at) { BAD(r, "500 Internal Server Error", "No space for an update."); return ESP_FAIL; }
    if (total < head) { BAD(r, "400 Bad Request", "The file is too small."); return ESP_FAIL; }
    if (total > app_at + p->size) { BAD(r, "413 Content Too Large", "The file is too large."); return ESP_FAIL; }

    const char *err = NULL;
    esp_ota_handle_t o = 0;
    size_t got = 0, start = 0;                             // bytes received; where the app starts in the file
    progress = 0;
    while (got < total && !err) {
        const size_t at = got, n = total - got < sizeof b ? total - got : sizeof b;
        if (recv_full(r, b, n) < 0) { err = "The connection was lost."; got = total; break; }
        got += n;
        if (at == 0) {
            err = header_problem(b);
            if (!err && !is_app(b)) {
                start = app_at;
                if (total < app_at + head) err = NOT_FW;
            }
            if (!err && total - start > p->size) err = "The file is too large.";
            if (!err) ESP_LOGI(TAG, "update: %u bytes from %#x to %s", (unsigned)(total - start), (unsigned)start, p->label);
        }
        if (!err && start && at == CONFIG_PARTITION_TABLE_OFFSET) err = layout_problem(b);
        if (!err && at == start) {
            err = app_problem(b);
            if (!err) {
                esp_err_t e = esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &o);
                if (e == ESP_ERR_OTA_ROLLBACK_INVALID_STATE) err = "Confirm the last update first.";
                else if (e != ESP_OK) err = "Could not start writing.";
                if (err) o = 0;
            }
        }
        if (!err && at >= start && esp_ota_write(o, b, n) != ESP_OK) err = "Could not write to flash.";
        progress = (int)((uint64_t)got * 100 / total);
    }
    if (err) { if (o) esp_ota_abort(o); }
    else if (esp_ota_end(o) != ESP_OK) err = "The file is damaged. The old firmware stays.";
    else if (esp_ota_set_boot_partition(p) != ESP_OK) err = "Could not switch to the new firmware.";

    if (err) {
        ESP_LOGE(TAG, "update failed: %s", err);
        progress = -1;
        while (got < total) {                              // read the file to the end, otherwise the browser does not show the reason
            size_t n = total - got < sizeof b ? total - got : sizeof b;
            if (recv_full(r, b, n) < 0) return ESP_FAIL;
            got += n;
        }
        return BAD(r, "400 Bad Request", err);
    }
    progress = 101;
    ESP_LOGI(TAG, "written, restarting");
    esp_err_t e = OK(r);
    xTaskCreate(reboot_task, "reboot", 3072, NULL, 5, NULL);
    return e;
}

// ---------- trial period of the new firmware ----------
// After an update the firmware runs on trial until someone presses Keep on the page.
// The button proves that the page opens and the next update is possible without opening the case.
// Not pressed within TRIAL_MS, the station hung or lost power: the bootloader starts the previous version.
static atomic_bool trial;                               // whoever changes true to false decides the outcome
static int64_t trial_end;

int trial_left(void)
{
    if (!atomic_load(&trial)) return -1;
    int64_t ms = trial_end - esp_timer_get_time() / 1000;
    return ms > 0 ? (int)((ms + 999) / 1000) : 0;
}

static void roll_back(void)
{
    ESP_LOGW(TAG, "returning to the previous firmware");
    esp_err_t e = esp_ota_mark_app_invalid_rollback_and_reboot();   // does not return on success
    ESP_LOGE(TAG, "rollback failed: %s", esp_err_to_name(e));
}

static void trial_task(void *arg)
{
    while (trial_left() > 0) vTaskDelay(pdMS_TO_TICKS(500));
    if (atomic_exchange(&trial, false)) roll_back();
    vTaskDelete(NULL);
}

void trial_start(void)
{
    esp_ota_img_states_t s;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &s) != ESP_OK || s != ESP_OTA_IMG_PENDING_VERIFY) return;
    ESP_LOGW(TAG, "new firmware on trial");
    trial_end = esp_timer_get_time() / 1000 + TRIAL_MS;
    atomic_store(&trial, true);
    xTaskCreate(trial_task, "trial", 4096, NULL, 7, NULL);
}

static esp_err_t post_keep(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_OK;
    if (!atomic_exchange(&trial, false)) return OK(r);     // already confirmed
    if (esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
        atomic_store(&trial, true);
        return BAD(r, "500 Internal Server Error", "Could not save the choice. Try again.");
    }
    ESP_LOGI(TAG, "new firmware confirmed");
    return OK(r);
}

static void back_task(void *arg) { vTaskDelay(pdMS_TO_TICKS(1000)); roll_back(); vTaskDelete(NULL); }

static esp_err_t post_back(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_OK;
    if (!atomic_exchange(&trial, false)) return BAD(r, "409 Conflict", "This firmware is already confirmed.");
    esp_err_t e = OK(r);
    xTaskCreate(back_task, "back", 4096, NULL, 5, NULL);
    return e;
}

bool web_start(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    boot_id = esp_random();
    c.stack_size = 8192;
    c.max_uri_handlers = 12;
    c.lru_purge_enable = true;
    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);         // phones request a lot of unneeded pages
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);
    if (httpd_start(&srv, &c) != ESP_OK) { ESP_LOGE(TAG, "server not started"); return false; }
    static const httpd_uri_t u[] = {
        { .uri = "/",           .method = HTTP_GET,  .handler = get_page },
        { .uri = "/api/status", .method = HTTP_GET,  .handler = get_status },
        { .uri = "/iron",       .method = HTTP_GET,  .handler = get_iron },
        { .uri = "/api/live",   .method = HTTP_GET,  .handler = get_live },
        { .uri = "/api/scan",   .method = HTTP_GET,  .handler = get_scan },
        { .uri = "/api/auth",   .method = HTTP_POST, .handler = post_auth },
        { .uri = "/api/wifi",   .method = HTTP_POST, .handler = post_wifi },
        { .uri = "/api/forget", .method = HTTP_POST, .handler = post_forget },
        { .uri = "/api/update", .method = HTTP_POST, .handler = post_update },
        { .uri = "/api/keep",   .method = HTTP_POST, .handler = post_keep },
        { .uri = "/api/back",   .method = HTTP_POST, .handler = post_back },
    };
    for (size_t i = 0; i < sizeof u / sizeof *u; i++)
        if (httpd_register_uri_handler(srv, &u[i]) != ESP_OK) return false;
    return httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, to_page) == ESP_OK;
}
