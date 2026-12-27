// Station for the iFixit FixHub soldering iron on an ESP32-S3 Super Mini.
// The iron turns the heat on and regulates it by itself. The station only changes its
// working temperature (settings set activetemp) and shows its state.
#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "led_strip.h"
#include "u8g2.h"
#include "usb/cdc_acm_host.h"
#include "usb/usb_host.h"
#include "cfg.h"
#include "iron_parse.h"
#include "net.h"
#include "screen.h"
#include "setpoint.h"
#include "ui.h"

// ---------- wiring ----------
#define PIN_SDA   8
#define PIN_SCL   9
#define PIN_KEY  10
#define PIN_S2   11
#define PIN_S1   12
#define PIN_LED  48                     // WS2812 on the Super Mini

// ---------- iron: iFixit/FixHub, contributions/ifixit-iron-offline.html ----------
#define IRON_VID     13420              // 0x346C
#define IRON_PID     7937               // 0x1F01
#define IRON_PROMPT  "ifixitiron:~$"
#define IRON_BAUD    115200
#define CMD_TIMEOUT_MS 3000

#define HOLD_MS   800                   // long press

static const char *TAG = "station";
#define NOW_MS() (esp_timer_get_time() / 1000)

// ---------- shared state, guarded by st_mtx ----------
static iron_view_t st;
static setpoint_t sp;
static menu_t menu;
static screen_t screen;
static SemaphoreHandle_t st_mtx;
#define LOCK()   xSemaphoreTake(st_mtx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(st_mtx)

static volatile int page;               // PAGE_... from ui.h, switched by pressing the knob

// ---------- LED ----------
static led_strip_handle_t led;
static void led_init(void)
{
    led_strip_config_t c = { .strip_gpio_num = PIN_LED, .max_leds = 1, .led_model = LED_MODEL_WS2812 };
    led_strip_rmt_config_t r = { .resolution_hz = 10 * 1000 * 1000 };
    if (led_strip_new_rmt_device(&c, &r, &led) != ESP_OK) led = NULL;
}
static void led_set(int r, int g, int b)
{
    if (!led) return;
    led_strip_set_pixel(led, 0, r, g, b);
    led_strip_refresh(led);
}

// ---------- OLED ----------
static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t oled;
static u8g2_t u8g2;
static volatile esp_err_t oled_err;

static uint8_t u8x8_byte_idf(u8x8_t *u, uint8_t msg, uint8_t n, void *p)
{
    static uint8_t buf[160]; static size_t len;
    switch (msg) {
    case U8X8_MSG_BYTE_START_TRANSFER: len = 0; break;
    case U8X8_MSG_BYTE_SEND:
        if (len + n > sizeof buf) return 0;
        memcpy(buf + len, p, n); len += n; break;
    case U8X8_MSG_BYTE_END_TRANSFER: {
        esp_err_t e = i2c_master_transmit(oled, buf, len, 100);
        if (e != ESP_OK) oled_err = e;
        return e == ESP_OK;
    }
    default: break;                     // INIT and SET_DC are not needed for I2C
    }
    return 1;
}

static uint8_t u8x8_delay_idf(u8x8_t *u, uint8_t msg, uint8_t n, void *p)
{
    if (msg == U8X8_MSG_DELAY_MILLI) vTaskDelay(pdMS_TO_TICKS(n) + 1);
    else if (msg == U8X8_MSG_DELAY_10MICRO) esp_rom_delay_us(10 * n);
    return 1;
}

// Looks for the display on the bus. Returns its address or 0 and logs the reason.
static uint8_t oled_find(void)
{
    static const uint8_t want[] = { 0x3C, 0x3D };
    esp_err_t e = ESP_FAIL;
    for (int i = 0; i < 2; i++) {
        e = i2c_master_probe(i2c_bus, want[i], 20);
        if (e == ESP_OK) { ESP_LOGI(TAG, "OLED answers at address 0x%02X", want[i]); return want[i]; }
    }
    if (e != ESP_ERR_NOT_FOUND) {                          // not a NACK but a timeout: a line is held low
        ESP_LOGE(TAG, "I2C bus does not work (%s), levels SDA=%d SCL=%d, both should be 1",
                 esp_err_to_name(e), gpio_get_level(PIN_SDA), gpio_get_level(PIN_SCL));
        return 0;
    }
    ESP_LOGE(TAG, "OLED does not answer at 0x3C or 0x3D, looking for other devices");
    for (int a = 0x08; a < 0x78; a++)
        if (i2c_master_probe(i2c_bus, a, 20) == ESP_OK) ESP_LOGW(TAG, "found a device at 0x%02X", a);
    return 0;
}

static bool oled_start(void)
{
    uint8_t addr = oled_find();
    if (!addr) return false;
    if (oled) { i2c_master_bus_rm_device(oled); oled = NULL; }
    oled_err = ESP_OK;
    i2c_device_config_t d = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000 };
    if (i2c_master_bus_add_device(i2c_bus, &d, &oled) != ESP_OK) return false;
    u8g2_Setup_ssd1306_i2c_128x32_univision_f(&u8g2, U8G2_R2, u8x8_byte_idf, u8x8_delay_idf);
    u8g2_InitDisplay(&u8g2);
    u8g2_SetPowerSave(&u8g2, 0);
    return oled_err == ESP_OK;
}

// ---------- encoder, polled at 1 kHz ----------
static void input_task(void *arg)
{
    // index: (previous S1S2 << 2) | new. The sign is chosen so that clockwise = plus.
    static const int8_t tab[16] = { 0, -1, 1, 0,  1, 0, 0, -1,  -1, 0, 0, 1,  0, 1, -1, 0 };
    uint8_t prev = gpio_get_level(PIN_S1) << 1 | gpio_get_level(PIN_S2);
    int acc = 0, key = 1, cnt = 0;
    bool held = true;
    int64_t t_down = 0;
    while (1) {
        vTaskDelay(1);
        uint8_t now = gpio_get_level(PIN_S1) << 1 | gpio_get_level(PIN_S2);
        acc += tab[prev << 2 | now];
        if (now == 3 && prev != 3) {                       // click complete, both contacts open
            int step = acc >= 2 ? 1 : acc <= -2 ? -1 : 0;
            acc = 0;
            if (step) {
                LOCK();
                if (!screen_input(&screen, NOW_MS())) step = 0;            // the display was off: only wake it
                else if (menu.state != MS_CLOSED) menu_turn(&menu, step, NOW_MS());
                else if (page == PAGE_MAIN && st.link == LINK_OK && (st.units == 'C' || st.units == 'F')) sp_turn(&sp, step, menu.val[MI_STEP], NOW_MS());
                UNLOCK();
            }
        }
        prev = now;

        int k = gpio_get_level(PIN_KEY);
        cnt = (k != key) ? cnt + 1 : 0;
        bool click = false, hold = false;
        if (cnt >= 20) {
            key = k; cnt = 0;
            if (!key) {
                t_down = NOW_MS();
                LOCK(); held = !screen_input(&screen, t_down); UNLOCK();   // the press that wakes the display does nothing else
            }
            else click = !held;                            // a short press acts on release
        }
        if (!key && !held && NOW_MS() - t_down >= HOLD_MS) held = hold = true;
        if (click || hold) {
            LOCK();
            screen_input(&screen, NOW_MS());
            if (hold) menu_hold(&menu, NOW_MS());
            else if (menu.state != MS_CLOSED) menu_click(&menu, NOW_MS());
            else page = (page + 1) % PAGES;
            UNLOCK();
        }
    }
}

// ---------- USB host ----------
static char rx[4096]; static size_t rx_len;
static SemaphoreHandle_t rx_mtx;
static volatile bool dev_gone;

static bool on_rx(const uint8_t *d, size_t n, void *arg)
{
    xSemaphoreTake(rx_mtx, portMAX_DELAY);
    if (n > sizeof rx - 1 - rx_len) n = sizeof rx - 1 - rx_len;
    memcpy(rx + rx_len, d, n); rx_len += n; rx[rx_len] = 0;
    xSemaphoreGive(rx_mtx);
    return true;
}

static void on_event(const cdc_acm_host_dev_event_data_t *e, void *arg)
{
    if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) dev_gone = true;   // iron_task will close it
    else if (e->type == CDC_ACM_HOST_ERROR) ESP_LOGW(TAG, "CDC error %d", e->data.error);
}

static void on_new_dev(usb_device_handle_t dev)
{
    const usb_device_desc_t *d;
    if (usb_host_get_device_descriptor(dev, &d) != ESP_OK) return;
    ESP_LOGI(TAG, "USB device %04X:%04X", d->idVendor, d->idProduct);
    LOCK();
    st.vid = d->idVendor; st.pid = d->idProduct;
    if (d->idVendor != IRON_VID || d->idProduct != IRON_PID) st.link = LINK_OTHER;
    UNLOCK();
}

static void usb_lib_task(void *arg)
{
    while (1) {
        uint32_t f;
        usb_host_lib_handle_events(portMAX_DELAY, &f);
        if (f & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
    }
}

// command() from the offline configurator: clear the buffer, send cmd + "\r\n", wait for the prompt
static bool iron_cmd(cdc_acm_dev_hdl_t dev, const char *cmd, char *out, size_t cap)
{
    char tx[48];
    int n = snprintf(tx, sizeof tx, "%s\r\n", cmd);
    xSemaphoreTake(rx_mtx, portMAX_DELAY); rx_len = 0; rx[0] = 0; xSemaphoreGive(rx_mtx);
    if (cdc_acm_host_data_tx_blocking(dev, (const uint8_t *)tx, n, 1000) != ESP_OK) return false;
    int64_t end = esp_timer_get_time() + CMD_TIMEOUT_MS * 1000LL;
    while (esp_timer_get_time() < end && !dev_gone) {
        vTaskDelay(pdMS_TO_TICKS(25));
        xSemaphoreTake(rx_mtx, portMAX_DELAY);
        strlcpy(out, rx, cap);
        xSemaphoreGive(rx_mtx);
        iron_clean(out);
        if (strstr(out, IRON_PROMPT)) return true;
    }
    ESP_LOGW(TAG, "no prompt after '%s', received: %s", cmd, out);
    return false;
}

// Raw replies for the web page: they show what the iron really reports
static char raw_heater[1280], raw_vbus[160], raw_set[256];   // guarded by st_mtx
void iron_raw(char *out, size_t cap)
{
    LOCK();
    snprintf(out, cap, "%s\n\n%s\n\n%s", raw_heater[0] ? raw_heater : "No data from the iron yet.", raw_vbus, raw_set);
    UNLOCK();
}

void iron_live(live_t *l)
{
    memset(l, 0, sizeof *l);
    LOCK();
    const char *t = ui_message(&st, l->line, sizeof l->line);
    if (!t && !strncmp(st.h.tip, "No", 2)) { t = "NO TIP"; strlcpy(l->line, "Insert a tip", sizeof l->line); }
    if (t) strlcpy(l->title, t, sizeof l->title);
    else {
        l->ok = true;
        l->f = sp.f;
        l->temp = deg_show(ui_temp(&st.h), sp.f);
        l->known = sp.known; l->set = sp.target; l->pending = sp.pending;
        l->reject = NOW_MS() - sp.t_reject < REJECT_MS;
        l->watts = st.h.watts;
        l->have_volts = st.have_vbus; l->mv = st.mv;
        strlcpy(l->state, st.h.state, sizeof l->state);
    }
    UNLOCK();
}

static void set_link(link_t l) { LOCK(); st.link = l; UNLOCK(); }

// First non-empty line of the reply without echo and prompt: command() + firstValue() from the configurator
static void first_value(const char *txt, const char *cmd, char *out, size_t cap)
{
    out[0] = 0;
    while (*txt) {
        size_t n = strcspn(txt, "\r\n");
        char l[64];
        snprintf(l, sizeof l, "%.*s", (int)n, txt);
        char *a = l; while (*a == ' ') a++;
        for (char *e = a + strlen(a); e > a && e[-1] == ' '; ) *--e = 0;
        if (*a && !strstr(a, cmd) && !strstr(a, IRON_PROMPT)) { strlcpy(out, a, cap); return; }
        txt += n; txt += strspn(txt, "\r\n");
    }
}

static bool poll_heater(cdc_acm_dev_hdl_t dev, char *out, size_t cap, int sent)
{
    if (!iron_cmd(dev, "heater details", out, cap)) return false;
    heater_info_t h;
    iron_parse_heater(out, &h);
    if (!h.have_temp || !h.have_active) { ESP_LOGW(TAG, "unexpected reply: %s", out); return false; }
    LOCK();
    st.h = h; st.link = LINK_OK;
    strlcpy(raw_heater, out, sizeof raw_heater);
    sp_report(&sp, sent, h.active, NOW_MS());
    UNLOCK();
    return true;
}

// ---------- the iron's own settings ----------
// Names and values: getSetting(), enabledToValue() and the command list from the offline configurator
static bool get_setting(cdc_acm_dev_hdl_t dev, const char *name, char *val, size_t cap)
{
    static char out[512];
    char cmd[48];
    val[0] = 0;
    snprintf(cmd, sizeof cmd, "settings get %s", name);
    if (!iron_cmd(dev, cmd, out, sizeof out)) return false;
    first_value(out, cmd, val, cap);
    size_t n = strlen(raw_set);
    LOCK(); snprintf(raw_set + n, sizeof raw_set - n, "%s: %s\n", name, val); UNLOCK();
    return true;
}

static int get_number(cdc_acm_dev_hdl_t dev, const char *name)
{
    char v[32];
    if (!get_setting(dev, name, v, sizeof v)) return MV_NONE;
    return isdigit((unsigned char)v[0]) || (v[0] == '-' && isdigit((unsigned char)v[1])) ? atoi(v) : MV_NONE;
}

static int get_timer(cdc_acm_dev_hdl_t dev, const char *name, const char *enable)
{
    char v[32];
    int s = get_number(dev, name);
    if (s == MV_NONE || !get_setting(dev, enable, v, sizeof v)) return MV_NONE;
    if (!strcasecmp(v, "disabled") || !strcmp(v, "0")) return 0;
    return !strcasecmp(v, "enabled") || !strcmp(v, "1") ? s : MV_NONE;
}

static bool set_setting(cdc_acm_dev_hdl_t dev, const char *name, int v)
{
    static char out[512];
    char cmd[48];
    snprintf(cmd, sizeof cmd, "settings set %s %d", name, v);
    bool ok = iron_cmd(dev, cmd, out, sizeof out);
    ESP_LOGI(TAG, "%s -> %s", cmd, ok ? out : "no reply");
    return ok;
}

// Write the menu's request, if there is one, and read everything again. Success = the iron returned the same value.
static void iron_settings(cdc_acm_dev_hdl_t dev, char units, char *out, size_t cap)
{
    static const char *const timer[2][2] = { { "idletimer", "idletimerenable" }, { "sleeptimer", "sleeptimerenable" } };
    LOCK();
    int item = menu.iron_req, want = menu.iron_val;
    bool f = menu_f(&menu);
    menu.refresh = false;
    raw_set[0] = 0;
    UNLOCK();

    if (item == MI_IDLE_TEMP) set_setting(dev, "idletemp", deg_iron(want, f, units));
    else if (item == MI_OFFSET) set_setting(dev, "tempcorrection", diff_iron(want, f, units));
    else if (item == MI_IDLE_AFTER || item == MI_SLEEP_AFTER) {
        const char *const *t = timer[item == MI_SLEEP_AFTER];
        if (want) set_setting(dev, t[0], want);
        set_setting(dev, t[1], want ? 1 : 0);
    }

    int v[MI_IRON_N];
    bool polled = poll_heater(dev, out, cap, 0);
    LOCK();
    v[MI_IDLE_TEMP] = polled && st.h.have_idle ? deg_show(st.h.idle, f) : MV_NONE;
    UNLOCK();
    v[MI_IDLE_AFTER] = get_timer(dev, timer[0][0], timer[0][1]);
    v[MI_SLEEP_AFTER] = get_timer(dev, timer[1][0], timer[1][1]);
    v[MI_OFFSET] = get_number(dev, "tempcorrection");
    if (v[MI_OFFSET] != MV_NONE) v[MI_OFFSET] = diff_show(v[MI_OFFSET], f, units);

    LOCK();
    if (f == menu_f(&menu)) memcpy(menu.val, v, sizeof v);     // otherwise the units changed meanwhile, so read again
    else menu.refresh = true;
    if (item >= 0) {
        bool ok = v[item] != MV_NONE && abs(v[item] - want) <= (item == MI_IDLE_TEMP || (item == MI_OFFSET && f != (units == 'F')) ? 1 : 0);
        menu.iron_req = -1;
        menu_result(&menu, ok, NOW_MS());
        ESP_LOGI(TAG, "%s: %s", menu_name(item), ok ? "saved" : "rejected by the iron");
    }
    UNLOCK();
}

static void iron_session(cdc_acm_dev_hdl_t dev)
{
    static char out[sizeof rx];
    char val[32], cmd[40];
    cdc_acm_line_coding_t lc = { .dwDTERate = IRON_BAUD, .bCharFormat = 0, .bParityType = 0, .bDataBits = 8 };
    cdc_acm_host_line_coding_set(dev, &lc);
    cdc_acm_host_set_control_line_state(dev, true, true);

    if (iron_cmd(dev, "version", out, sizeof out)) ESP_LOGI(TAG, "%s", out);
    // Units are needed before the first write: activetemp is given in them. No reply = do not write at all.
    char units = 0;
    for (int i = 0; i < 3 && !units && !dev_gone; i++) {
        if (!iron_cmd(dev, "settings get units", out, sizeof out)) continue;
        first_value(out, "settings get units", val, sizeof val);
        ESP_LOGI(TAG, "units: '%s'", val);
        if (val[0] == 'C' || val[0] == 'c') units = 'C';
        else if (val[0] == 'F' || val[0] == 'f') units = 'F';
    }
    LOCK(); st.units = units ? units : '?'; sp.iron = units; menu.refresh = true; UNLOCK();

    int misses = 0; int64_t t_vbus = -100000;
    while (!dev_gone && misses < 3) {
        if (web_progress() >= 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }   // update in progress, the flash is busy
        LOCK();
        bool due = units && sp_due(&sp, NOW_MS());
        int target = sp.target;
        bool f = sp.f;
        if (due) sp_sent(&sp);
        UNLOCK();
        if (due) {
            snprintf(cmd, sizeof cmd, "settings set activetemp %d", deg_iron(target, f, units));
            bool ok = iron_cmd(dev, cmd, out, sizeof out);
            ESP_LOGI(TAG, "%s -> %s", cmd, ok ? out : "no reply");
        }
        if (poll_heater(dev, out, sizeof out, due ? target : 0)) misses = 0;
        else {
            misses++;
            LOCK(); if (!dev_gone && misses > 1) st.link = LINK_NO_REPLY; UNLOCK();
        }
        if (!dev_gone && !misses && NOW_MS() - t_vbus >= 3000) {
            int mv = 0, ma = 0;
            bool v = iron_cmd(dev, "usbpd vbus", out, sizeof out) && iron_parse_vbus(out, &mv, &ma);
            LOCK(); st.have_vbus = v; st.mv = mv; st.ma = ma; strlcpy(raw_vbus, out, sizeof raw_vbus); UNLOCK();
            t_vbus = NOW_MS();
        }
        LOCK(); bool work = units && (menu.refresh || menu.iron_req >= 0); UNLOCK();
        if (work && !misses && !dev_gone) iron_settings(dev, units, out, sizeof out);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    LOCK(); sp_reset(&sp); menu_iron_lost(&menu, NOW_MS()); UNLOCK();
}

static void iron_task(void *arg)
{
    const usb_host_config_t hc = { .skip_phy_setup = false, .intr_flags = ESP_INTR_FLAG_LEVEL1 };
    ESP_ERROR_CHECK(usb_host_install(&hc));
    xTaskCreate(usb_lib_task, "usb_lib", 4096, NULL, 20, NULL);
    const cdc_acm_host_driver_config_t dc = { .driver_task_stack_size = 4096, .driver_task_priority = 10, .xCoreID = 0, .new_dev_cb = on_new_dev };
    ESP_ERROR_CHECK(cdc_acm_host_install(&dc));
    set_link(LINK_WAIT);

    const cdc_acm_host_device_config_t cfg = {
        .connection_timeout_ms = 1000, .out_buffer_size = 512, .in_buffer_size = 512,
        .event_cb = on_event, .data_cb = on_rx,
    };
    while (1) {
        cdc_acm_dev_hdl_t dev = NULL;
        esp_err_t e = ESP_FAIL;
        dev_gone = false;
        // The documentation does not give the CDC interface number, so try them in turn
        for (int i = 0; i < 4 && !dev; i++) {
            e = cdc_acm_host_open((uint16_t)IRON_VID, (uint16_t)IRON_PID, (uint8_t)i, &cfg, &dev);
            if (e == ESP_OK) ESP_LOGI(TAG, "iron opened, interface %d", i);
            else dev = NULL;
        }
        if (!dev) {
            usb_host_lib_info_t info = { 0 };
            usb_host_lib_info(&info);
            LOCK();
            st.open_err = esp_err_to_name(e);
            if (info.num_devices == 0) st.link = LINK_WAIT;
            else if (st.vid == IRON_VID && st.pid == IRON_PID) st.link = LINK_OPEN_FAIL;
            UNLOCK();
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        iron_session(dev);
        ESP_LOGW(TAG, "session ended (%s)", dev_gone ? "disconnected" : "no reply");
        cdc_acm_host_close(dev);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

// A PC sends SOF packets every millisecond, the iron as a device does not
static bool pc_attached(void)
{
    int seen = 0;
    vTaskDelay(pdMS_TO_TICKS(100));                        // the driver starts with the value true
    for (int i = 0; i < 25; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        seen = usb_serial_jtag_is_connected() ? seen + 1 : 0;
        if (seen >= 3) return true;
    }
    return false;
}

void app_main(void)
{
    trial_start();
    if (trial_left() >= 0) page = PAGE_NET;                // page address and countdown to the rollback
    st_mtx = xSemaphoreCreateMutex();
    rx_mtx = xSemaphoreCreateMutex();
    cfg_t cfg = cfg_load();
    sp.f = cfg.f;
    sp_reset(&sp);
    menu_init(&menu, cfg.step, cfg.bright, cfg.f);
    screen_init(&screen, NOW_MS());

    gpio_config_t in = {
        .pin_bit_mask = 1ULL << PIN_KEY | 1ULL << PIN_S1 | 1ULL << PIN_S2,
        .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&in));
    led_init();
    led_set(0, 0, 0);

    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_0, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bc, &i2c_bus));
    esp_log_level_set("i2c.master", ESP_LOG_NONE);          // oled_find() reports the reason
    vTaskDelay(pdMS_TO_TICKS(100));
    bool disp = oled_start();
    ESP_LOGI(TAG, "display: %s", disp ? "found" : "NOT FOUND");
    static net_view_t net;
    static iron_view_t v;                                  // copies for drawing
    static setpoint_t c;
    static menu_t m;
    ui_t d = { .iron = &v, .sp = &c, .net = &net, .menu = &m, .version = esp_app_get_description()->version, .update = -1, .trial = -1 };
    if (disp) ui_draw(&u8g2, &d);

    xTaskCreatePinnedToCore(input_task, "input", 3072, NULL, 15, NULL, 1);

    if (pc_attached()) {
        ESP_LOGI(TAG, "PC connected: USB stays a console, host not started");
        set_link(LINK_PC);
    } else {
        ESP_LOGI(TAG, "no PC, starting the USB host");
        xTaskCreatePinnedToCore(iron_task, "iron", 8192, NULL, 5, NULL, 0);
    }

    wifi_start();

    static const uint8_t contrast[] = { 0x10, 0x8F, 0xFF };   // 0x8F is what u8g2 itself sets
    int shown = -1;                                        // contrast on the display, -2 = display off
    link_t link = LINK_BOOT;
    for (int ticks = 0; ; ticks++) {
        wifi_get(&net);
        LOCK();
        menu.has_net = net.ssid[0];
        menu_tick(&menu, NOW_MS());
        bool save = menu.save_cfg, forget = menu.forget;
        menu.save_cfg = menu.forget = false;
        sp_units(&sp, menu_f(&menu));
        v = st; c = sp; m = menu;
        d.page = page; d.update = web_progress(); d.trial = trial_left(); d.now = NOW_MS();
        // The documentation lists no state names except Active: every state without heating counts as rest
        bool ok = v.link == LINK_OK;
        bool active = v.link != link || m.state != MS_CLOSED || d.trial >= 0 || d.update >= 0
                   || (ok && (v.h.watts > 0 || !strncasecmp(v.h.state, "Active", 6) || !strncasecmp(v.h.state, "Idle", 4)));
        bool hot = ok && strncmp(v.h.tip, "No", 2) && ui_temp(&v.h) >= HOT_C;
        link = v.link;
        screen_level_t level = screen_tick(&screen, active, hot, d.now);
        UNLOCK();
        if (save) cfg_save((cfg_t){ m.val[MI_STEP], m.val[MI_BRIGHT], menu_f(&m) });
        if (forget) wifi_forget();

        if (disp && level == SCR_OFF) {
            if (shown != -2) { u8g2_SetPowerSave(&u8g2, 1); shown = -2; }
        } else if (disp) {
            bool wake = shown == -2;
            int want = level == SCR_DIM ? 0 : contrast[menu_bright(&m)];
            if (want != shown) u8g2_SetContrast(&u8g2, shown = want);
            ui_draw(&u8g2, &d);
            if (wake) u8g2_SetPowerSave(&u8g2, 0);         // after drawing, so the old picture does not flash
        } else {
            led_set((ticks / 10) % 2 ? 8 : 0, 0, 0);       // blinking = display not found
            if (ticks % 100 == 99 && (disp = oled_start())) { led_set(0, 0, 0); shown = -1; }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
