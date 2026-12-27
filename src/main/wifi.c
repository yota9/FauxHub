// Own network while no home network is chosen or reachable. After that, work in the home network.
#include "cfg.h"
#include "net.h"
#include "net_util.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "bootloader_random.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "nvs.h"

#define JOIN_MS      20000              // how long to wait for the connection and an address
#define RETRY_MS     2000
#define RETRY_AP_MS  30000              // with the own network on, try less often: scanning disturbs it
#define AP_AFTER     4                  // after this many failures, turn the own network on
#define AP_TAIL_MS   60000              // how long the own network stays after joining the home network

static const char *TAG = "wifi";
#define NOW_MS() (esp_timer_get_time() / 1000)

typedef struct { char ssid[33]; char pass[65]; } creds_t;
typedef struct { enum { EV_DISC, EV_IP, EV_JOIN, EV_FORGET } type; int reason; char ip[16]; creds_t c; } ev_t;

static QueueHandle_t q;
static SemaphoreHandle_t mtx;           // view
static SemaphoreHandle_t radio;         // scanning and connecting must not overlap
static net_view_t view;
static esp_netif_t *if_ap, *if_sta;

// only wifi_task changes the state below
static creds_t saved, cand;
static bool ap_on, trial, online;
static volatile bool connecting;
static int fails;
static int64_t t_join, t_next, t_online;
static char last_err[40], home_ip[16];

// ---------- storage ----------
static void nvs_get(nvs_handle_t h, const char *key, char *out, size_t cap)
{
    if (nvs_get_str(h, key, out, &cap) != ESP_OK) out[0] = 0;
}

static void store_load(char code[9])
{
    nvs_handle_t h;
    ESP_ERROR_CHECK(nvs_open("station", NVS_READWRITE, &h));
    nvs_get(h, "ssid", saved.ssid, sizeof saved.ssid);
    nvs_get(h, "pass", saved.pass, sizeof saved.pass);
    nvs_get(h, "code", code, 9);
    if (strlen(code) != 8) {
        bootloader_random_enable();                        // the radio is still off, so another noise source is needed
        snprintf(code, 9, "%08u", (unsigned)(esp_random() % 100000000u));
        bootloader_random_disable();
        nvs_set_str(h, "code", code);
        nvs_commit(h);
    }
    nvs_close(h);
}

static void store_save(const creds_t *c)
{
    nvs_handle_t h;
    if (nvs_open("station", NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t e = nvs_set_str(h, "ssid", c->ssid);
    if (e == ESP_OK) e = nvs_set_str(h, "pass", c->pass);
    if (e == ESP_OK) e = nvs_commit(h);
    if (e != ESP_OK) ESP_LOGE(TAG, "settings not saved: %s", esp_err_to_name(e));
    nvs_close(h);
}

// ---------- driver events ----------
static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id != WIFI_EVENT_STA_DISCONNECTED) return;
    ev_t e = { .type = EV_DISC, .reason = ((wifi_event_sta_disconnected_t *)data)->reason };
    xQueueSend(q, &e, 0);
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ev_t e = { .type = EV_IP };
    esp_ip4addr_ntoa(&((ip_event_got_ip_t *)data)->ip_info.ip, e.ip, sizeof e.ip);
    xQueueSend(q, &e, 0);
}

// ---------- actions ----------
static void publish(void)
{
    xSemaphoreTake(mtx, portMAX_DELAY);
    view.ap = ap_on;
    view.state = online ? NET_HOME : trial ? NET_JOIN : ap_on ? NET_AP : NET_JOIN;
    strlcpy(view.ssid, trial ? cand.ssid : saved.ssid, sizeof view.ssid);
    strlcpy(view.ip, online ? home_ip : ap_on ? "192.168.4.1" : "", sizeof view.ip);
    strlcpy(view.err, last_err, sizeof view.err);
    xSemaphoreGive(mtx);
}

static void ap_set(bool on)
{
    if (on == ap_on) return;
    esp_err_t e = esp_wifi_set_mode(on ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    if (on && e == ESP_OK) {
        wifi_config_t c = { .ap = { .ssid = NET_AP_SSID, .ssid_len = strlen(NET_AP_SSID), .channel = 1,
                                    .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK } };
        strlcpy((char *)c.ap.password, view.code, sizeof c.ap.password);
        e = esp_wifi_set_config(WIFI_IF_AP, &c);
    }
    if (e != ESP_OK) { ESP_LOGE(TAG, "own network: %s", esp_err_to_name(e)); return; }
    ap_on = on;
    ESP_LOGI(TAG, "own network %s", on ? "on" : "off");
}

static int ap_clients(void)
{
    wifi_sta_list_t l;
    return ap_on && esp_wifi_ap_get_sta_list(&l) == ESP_OK ? l.num : 0;
}

static void sta_drop(void)
{
    online = connecting = false;                           // a late disconnect event will be skipped
    esp_wifi_disconnect();
    t_next = NOW_MS() + 500;
}

static void join_try(const creds_t *c)
{
    if (xSemaphoreTake(radio, 0) != pdTRUE) { t_next = NOW_MS() + 500; return; }   // a network scan is running
    wifi_config_t w = { .sta = { .scan_method = WIFI_ALL_CHANNEL_SCAN, .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
                                 .sae_pwe_h2e = WPA3_SAE_PWE_BOTH } };
    memcpy(w.sta.ssid, c->ssid, strnlen(c->ssid, sizeof w.sta.ssid));
    memcpy(w.sta.password, c->pass, strnlen(c->pass, sizeof w.sta.password));
    // with a password, do not join an open network of the same name
    w.sta.threshold.authmode = c->pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &w);
    if (e == ESP_OK) e = esp_wifi_connect();
    connecting = e == ESP_OK;
    xSemaphoreGive(radio);
    t_join = NOW_MS();
    if (!connecting) { ESP_LOGW(TAG, "connection not started: %s", esp_err_to_name(e)); t_next = NOW_MS() + RETRY_MS; }
}

static const char *reason_text(int r)
{
    switch (r) {
    case -1:                                             return "No IP address from the router";
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:                          return "Wrong password or weak signal";
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:  return "Network not found";
    default:                                             return "Could not connect";
    }
}

static void join_failed(int reason)
{
    online = connecting = false;
    fails++;
    ESP_LOGW(TAG, "no connection, reason %d, attempt %d", reason, fails);
    if (trial && fails >= 3) {                             // the new network did not work, keep the old one
        strlcpy(last_err, reason_text(reason), sizeof last_err);
        trial = false;
        fails = 0;
        ap_set(true);
    }
    t_next = NOW_MS() + (!trial && ap_on ? RETRY_AP_MS : RETRY_MS);
}

static void tick(void)
{
    int64_t now = NOW_MS();
    if (connecting && now - t_join > JOIN_MS) { sta_drop(); join_failed(-1); }
    if (!online && !trial && !ap_on && fails >= AP_AFTER) ap_set(true);
    if (!online && !connecting && now >= t_next) {
        if (trial) join_try(&cand);
        else if (saved.ssid[0]) {
            if (ap_clients()) t_next = now + RETRY_AP_MS;  // someone has the page open, do not disturb
            else join_try(&saved);
        }
    }
    if (online && ap_on && now - t_online > (ap_clients() ? 3 * AP_TAIL_MS : AP_TAIL_MS)) ap_set(false);
}

static void handle(const ev_t *e)
{
    switch (e->type) {
    case EV_DISC:
        if (online || connecting) join_failed(e->reason);
        break;
    case EV_IP:
        if (!online && !connecting) break;                 // an address from a network that was already dropped
        online = true; connecting = false; fails = 0;
        strlcpy(home_ip, e->ip, sizeof home_ip);
        t_online = NOW_MS();
        ESP_LOGI(TAG, "address %s", home_ip);
        if (trial) { saved = cand; trial = false; store_save(&saved); }
        break;
    case EV_JOIN:
        cand = e->c; trial = true; fails = 0; last_err[0] = 0;
        sta_drop();
        break;
    case EV_FORGET:
        memset(&saved, 0, sizeof saved);
        store_save(&saved);
        trial = false; fails = 0; last_err[0] = 0;
        sta_drop();
        ap_set(true);
        break;
    }
}

static void wifi_task(void *arg)
{
    web_start();
    if (!saved.ssid[0]) ap_set(true);
    while (1) {
        ev_t e;
        if (xQueueReceive(q, &e, pdMS_TO_TICKS(250)) == pdTRUE) handle(&e);
        tick();
        publish();
    }
}

// While the own network is on, any address leads to the station: the phone itself offers to open the page
static void dns_task(void *arg)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) < 0) { ESP_LOGE(TAG, "DNS not started"); vTaskDelete(NULL); }
    static uint8_t in[256], out[272];
    while (1) {
        struct sockaddr_in from; socklen_t fl = sizeof from;
        int n = recvfrom(s, in, sizeof in, 0, (struct sockaddr *)&from, &fl);
        if (n < 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        esp_netif_ip_info_t ip;
        if (esp_netif_get_ip_info(if_ap, &ip) != ESP_OK) continue;
        if ((from.sin_addr.s_addr & ip.netmask.addr) != (ip.ip.addr & ip.netmask.addr)) continue;   // not from the own network
        size_t m = net_dns_reply(in, n, ip.ip.addr, out, sizeof out);
        if (m) sendto(s, out, m, 0, (struct sockaddr *)&from, fl);
    }
}

// ---------- called from outside ----------
void wifi_get(net_view_t *v)
{
    if (!mtx) { memset(v, 0, sizeof *v); return; }
    xSemaphoreTake(mtx, portMAX_DELAY); *v = view; xSemaphoreGive(mtx);
}

void wifi_join(const char *ssid, const char *pass)
{
    ev_t e = { .type = EV_JOIN };
    strlcpy(e.c.ssid, ssid, sizeof e.c.ssid);
    strlcpy(e.c.pass, pass, sizeof e.c.pass);
    xSemaphoreTake(mtx, portMAX_DELAY);                    // the page sees at once that the check has begun
    view.state = NET_JOIN; view.err[0] = 0;
    strlcpy(view.ssid, ssid, sizeof view.ssid);
    xSemaphoreGive(mtx);
    xQueueSend(q, &e, pdMS_TO_TICKS(500));
}

void wifi_forget(void) { ev_t e = { .type = EV_FORGET }; xQueueSend(q, &e, pdMS_TO_TICKS(500)); }

int wifi_scan(net_scan_t *out, int max)
{
    if (xSemaphoreTake(radio, pdMS_TO_TICKS(200)) != pdTRUE) return -1;
    int n = -1;
    if (!connecting && esp_wifi_scan_start(NULL, true) == ESP_OK) {
        uint16_t cnt = 0;
        esp_wifi_scan_get_ap_num(&cnt);
        wifi_ap_record_t *r = calloc(cnt ? cnt : 1, sizeof *r);
        if (r && esp_wifi_scan_get_ap_records(&cnt, r) == ESP_OK) {
            n = 0;
            for (int i = 0; i < cnt && n < max; i++) {     // the driver returns them from strong to weak
                const char *s = (const char *)r[i].ssid;
                bool skip = !s[0] || !strcmp(s, NET_AP_SSID);
                for (int j = 0; j < n && !skip; j++) skip = !strcmp(out[j].ssid, s);
                if (skip) continue;
                strlcpy(out[n].ssid, s, sizeof out[n].ssid);
                out[n].rssi = r[i].rssi;
                out[n++].open = r[i].authmode == WIFI_AUTH_OPEN;
            }
        } else esp_wifi_clear_ap_list();
        free(r);
    }
    xSemaphoreGive(radio);
    return n;
}

static esp_err_t bring_up(void)
{
    ESP_RETURN_ON_ERROR(cfg_nvs(), TAG, "nvs");
    store_load(view.code);
    ESP_LOGI(TAG, "station code %s", view.code);

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "events");
    if_ap = esp_netif_create_default_wifi_ap();
    if_sta = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(if_sta, "fauxhub");
    wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&c), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL), TAG, "handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL), TAG, "handler");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    return esp_wifi_start();
}

void wifi_start(void)
{
    q = xQueueCreate(8, sizeof(ev_t));
    mtx = xSemaphoreCreateMutex();
    radio = xSemaphoreCreateMutex();
    esp_err_t e = bring_up();
    if (e != ESP_OK) { ESP_LOGE(TAG, "Wi-Fi not started: %s", esp_err_to_name(e)); return; }
    xTaskCreate(dns_task, "dns", 3072, NULL, 4, NULL);
    xTaskCreate(wifi_task, "wifi_st", 5120, NULL, 6, NULL);
}
