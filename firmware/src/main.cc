// Fridge display: fetch ready-made pages from our own service, show them in turn, sleep in between.
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include "secrets.h"
#include "zectrix_epd.h"

static const char* TAG = "fridge";
static constexpr gpio_num_t kOk = GPIO_NUM_0, kUp = GPIO_NUM_39, kDown = GPIO_NUM_18, kLatch = GPIO_NUM_17,
                            kLed = GPIO_NUM_3, kNfc = GPIO_NUM_21, kAudio = GPIO_NUM_42, kCharging = GPIO_NUM_2;
static constexpr gpio_num_t kButtons[] = {kOk, kUp, kDown};
static constexpr int kMaxPages = 6;
static uint8_t frame[ZECTRIX_EPD_1BPP_FRAME_BYTES];  // the page being received or drawn
static uint8_t* pages[kMaxPages];                    // last good copy of every page
static int frame_len, screens = 3, sleep_s = 900, page = 0;
static int presses[3], timer_wakes, battery = -1;
static bool charging;
static wifi_config_t sta_cfg;
static EventGroupHandle_t events;
static volatile bool in_setup = false;
static bool wifi_ready = false;
static char wanted[33];

static void Hold(gpio_num_t pin, int level) {
    gpio_hold_dis(pin);
    gpio_set_level(pin, level);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, level);
    gpio_hold_en(pin);
}

static void OnWifi(void*, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START && !in_setup) esp_wifi_connect();
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "wifi disconnected, reason %d", static_cast<wifi_event_sta_disconnected_t*>(data)->reason);
        xEventGroupClearBits(events, 1);
        vTaskDelay(pdMS_TO_TICKS(500));
        if (!in_setup) esp_wifi_connect();
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) xEventGroupSetBits(events, 1);
}

static void InitWifi() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = 0;
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, OnWifi, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, OnWifi, nullptr);
    wifi_ready = true;
}

static bool ReadWifi(const char* space, char* ssid, size_t a, char* pass, size_t b) {
    nvs_handle_t h;
    if (nvs_open(space, NVS_READONLY, &h) != ESP_OK) return false;
    const bool ok = nvs_get_str(h, "ssid", ssid, &a) == ESP_OK && nvs_get_str(h, "password", pass, &b) == ESP_OK && ssid[0];
    nvs_close(h);
    return ok;
}

// Details from our setup page first, then those left by the factory firmware. Never logged.
static bool StartWifi() {
    wifi_config_t& cfg = sta_cfg;
    char pass[65] = {};
    if (!ReadWifi("fridge", wanted, sizeof wanted, pass, sizeof pass) &&
        !ReadWifi("wifi", wanted, sizeof wanted, pass, sizeof pass)) { ESP_LOGE(TAG, "no stored wifi"); return false; }
    memcpy(cfg.sta.ssid, wanted, sizeof cfg.sta.ssid);
    memcpy(cfg.sta.password, pass, sizeof cfg.sta.password);
    cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    InitWifi();
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    return true;
}

static esp_err_t OnHttp(esp_http_client_event_t* e) {
    if (e->event_id == HTTP_EVENT_ON_HEADER) {
        if (!strcasecmp(e->header_key, "x-sleep")) sleep_s = atoi(e->header_value);
        if (!strcasecmp(e->header_key, "x-screens")) screens = atoi(e->header_value);
    } else if (e->event_id == HTTP_EVENT_ON_DATA) {
        if (frame_len + e->data_len <= static_cast<int>(sizeof frame)) memcpy(frame + frame_len, e->data, e->data_len);
        frame_len += e->data_len;
    }
    return ESP_OK;
}

static bool Fetch(esp_http_client_handle_t h, int n) {
    char url[240];
    snprintf(url, sizeof url, "%s/frame?n=%d&bat=%d&chg=%d&ok=%d&up=%d&down=%d&timer=%d", SERVICE_URL, n, battery, charging,
             presses[0], presses[1], presses[2], timer_wakes);
    frame_len = 0;
    esp_http_client_set_url(h, url);
    const esp_err_t err = esp_http_client_perform(h);
    const int status = esp_http_client_get_status_code(h);
    ESP_LOGI(TAG, "page %d: %s http=%d bytes=%d", n, esp_err_to_name(err), status, frame_len);
    if (err != ESP_OK || status != 200 || frame_len != static_cast<int>(sizeof frame)) return false;
    if (!pages[n]) pages[n] = static_cast<uint8_t*>(malloc(sizeof frame));
    if (!pages[n]) return false;
    memcpy(pages[n], frame, sizeof frame);
    return true;
}

static esp_err_t Show() {
    zectrix_epd_config_t cfg;
    zectrix_epd_get_default_config(&cfg);
    zectrix_epd_handle_t epd = nullptr;
    esp_err_t err = zectrix_epd_new(&cfg, &epd);
    if (err != ESP_OK) return err;
    err = zectrix_epd_power_on(epd);
    if (err == ESP_OK) err = zectrix_epd_refresh_full_1bpp(epd, frame, sizeof frame);
    zectrix_epd_power_off(epd);
    zectrix_epd_del(epd);
    return err;
}

#include "setup.inc"

static void ReadBattery() {
    adc_oneshot_unit_handle_t adc = nullptr;
    adc_cali_handle_t cali = nullptr;
    adc_oneshot_unit_init_cfg_t unit = {};
    unit.unit_id = ADC_UNIT_1;
    adc_oneshot_chan_cfg_t chan = {};
    chan.atten = ADC_ATTEN_DB_12;
    chan.bitwidth = ADC_BITWIDTH_12;
    adc_cali_curve_fitting_config_t cc = {};
    cc.unit_id = ADC_UNIT_1;
    cc.atten = ADC_ATTEN_DB_12;
    cc.bitwidth = ADC_BITWIDTH_12;
    battery = -1;
    if (adc_oneshot_new_unit(&unit, &adc) != ESP_OK) return;
    int sum = 0, good = 0;
    if (adc_oneshot_config_channel(adc, ADC_CHANNEL_3, &chan) == ESP_OK && adc_cali_create_scheme_curve_fitting(&cc, &cali) == ESP_OK) {
        for (int i = 0, raw, mv; i < 16; ++i)
            if (adc_oneshot_read(adc, ADC_CHANNEL_3, &raw) == ESP_OK && adc_cali_raw_to_voltage(cali, raw, &mv) == ESP_OK) { sum += mv * 2; ++good; }
        adc_cali_delete_scheme_curve_fitting(cali);
    }
    adc_oneshot_del_unit(adc);
    charging = !gpio_get_level(kCharging);
    const int v = good ? sum / good : 0;
    if (v > 2500) {  // curve from the maker's reference code, which bends back above 4.5 V
        const int pct = v >= 4200 ? 100 : (-v * v + 9016 * v - 19189000) / 10000;
        battery = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    }
    ESP_LOGI(TAG, "battery %d mV = %d%%, charging=%d", v, battery, charging);
}

// Connects, fetches every page, disconnects. False if it could not get online or miss a page.
static bool Refresh(bool* online = nullptr) {
    ReadBattery();
    const int64_t t0 = esp_timer_get_time();
    xEventGroupClearBits(events, 1);
    esp_wifi_start();
    const bool up = xEventGroupWaitBits(events, 1, pdFALSE, pdTRUE, pdMS_TO_TICKS(20000)) & 1;
    if (online) *online = up;
    bool ok = up;
    if (up) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) { sta_cfg.sta.channel = ap.primary; sta_cfg.sta.scan_method = WIFI_FAST_SCAN; }
        esp_http_client_config_t c = {};
        c.url = SERVICE_URL;
        c.timeout_ms = 15000;
        c.crt_bundle_attach = esp_crt_bundle_attach;
        c.event_handler = OnHttp;
        c.keep_alive_enable = true;
        esp_http_client_handle_t h = esp_http_client_init(&c);
        esp_http_client_set_header(h, "Authorization", "Bearer " API_KEY);
        for (int n = 0; n < screens && ok; ++n) {
            ok = Fetch(h, n) || Fetch(h, n);
            if (screens < 1 || screens > kMaxPages) screens = 3;
        }
        esp_http_client_cleanup(h);
    } else {
        sta_cfg.sta.channel = 0;
        sta_cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    }
    if (!in_setup) {
        esp_wifi_stop();
        esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    }
    static int failures = 0;
    failures = ok ? 0 : failures + 1;
    if (!ok) sleep_s = failures < 4 ? 300 : 3600;
    if (sleep_s < 60 || sleep_s > 86400) sleep_s = 900;
    ESP_LOGI(TAG, "refresh ok=%d online=%d in %d ms", ok, up, static_cast<int>((esp_timer_get_time() - t0) / 1000));
    return ok;
}

static void Draw() {
    if (!pages[page]) return;
    memcpy(frame, pages[page], sizeof frame);
    ESP_LOGI(TAG, "display: %s page %d", esp_err_to_name(Show()), page);
}

enum Event : uint8_t { kTimer, kRound, kRoundHeld, kPrev, kNext };
static QueueHandle_t queue;

static bool AnyButtonDown() {
    for (gpio_num_t b : kButtons) if (!gpio_get_level(b)) return true;
    return false;
}

// Runs all the time while awake, so presses during an update are remembered.
static void ButtonTask(void*) {
    int low[3] = {};
    bool held = false;
    while (true) {
        for (int i = 0; i < 3; ++i) {
            const bool down = !gpio_get_level(kButtons[i]);
            Event e = kTimer;
            if (down) {
                if (low[i] < 1000) ++low[i];
                if (low[i] == 2) { ++presses[i]; ESP_LOGI(TAG, "button %s", i == 0 ? "round" : i == 1 ? "upper edge" : "lower edge"); if (i) e = i == 1 ? kPrev : kNext; }
                if (i == 0 && low[i] == 500) { e = kRoundHeld; held = true; }
            } else {
                if (i == 0 && low[i] >= 2 && !held) e = kRound;
                if (i == 0) held = false;
                low[i] = 0;
            }
            if (e != kTimer) xQueueSend(queue, &e, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static Event WaitEvent() {
    const int64_t due = esp_timer_get_time() + sleep_s * 1000000LL;
    Event e;
    while (true) {
        if (xQueueReceive(queue, &e, pdMS_TO_TICKS(300)) == pdTRUE) return e;
        const int64_t left = due - esp_timer_get_time();
        if (left <= 0) { ++timer_wakes; return kTimer; }
        // Stay awake on a computer's USB port, so the device can be logged and reflashed.
        if (AnyButtonDown() || usb_serial_jtag_is_connected()) continue;
        // Light sleep, because the upper edge button cannot wake the chip from deep sleep.
        for (gpio_num_t b : kButtons) gpio_wakeup_enable(b, GPIO_INTR_LOW_LEVEL);
        esp_sleep_enable_gpio_wakeup();
        esp_sleep_enable_timer_wakeup(left);
        esp_light_sleep_start();
        for (gpio_num_t b : kButtons) gpio_wakeup_disable(b);
    }
}

extern "C" void app_main() {
    gpio_deep_sleep_hold_dis();
    Hold(kLatch, 1);  // keeps the battery connected
    Hold(kLed, 1);    // off
    Hold(kNfc, 0);
    Hold(kAudio, 0);
    gpio_config_t in = {};
    in.pin_bit_mask = (1ULL << kOk) | (1ULL << kUp) | (1ULL << kDown) | (1ULL << kCharging);
    in.mode = GPIO_MODE_INPUT;
    in.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&in);
    for (gpio_num_t b : kButtons) gpio_sleep_sel_dis(b);  // keep the pull-ups on while asleep
    queue = xQueueCreate(16, sizeof(Event));
    xTaskCreate(ButtonTask, "buttons", 3072, nullptr, 10, nullptr);
    events = xEventGroupCreate();
    ESP_LOGI(TAG, "started, reset reason %d", esp_reset_reason());

    const esp_err_t nvs = nvs_flash_init();  // never erase: it holds the wifi details
    if (nvs != ESP_OK) ESP_LOGE(TAG, "nvs: %s", esp_err_to_name(nvs));
    bool online = false;
    if (StartWifi()) Refresh(&online);
    bool setup = !online;  // only at power-on or on request, so a router outage never replaces the picture
    Draw();

    while (true) {
        if (setup) {
            Setup();
            esp_wifi_stop();
            sleep_s = 3600;
            xQueueReset(queue);
            WaitEvent();
            esp_restart();
        }
        Event e = WaitEvent();
        if (e != kTimer) Hold(kLed, 0);  // light on: the press was noticed
        int step = 0;
        bool fetch = false;
        do {
            if (e == kRoundHeld) setup = true;
            if (e == kRound) { page = 0; step = 0; fetch = true; }
            if (e == kPrev) --step;
            if (e == kNext) ++step;
            if (e == kTimer) { fetch = true; ++step; }
        } while (xQueueReceive(queue, &e, pdMS_TO_TICKS(150)) == pdTRUE);  // several quick presses, one redraw
        if (!setup) {
            const bool ok = !fetch || Refresh();
            if (ok || step == 0 || e != kTimer) page = ((page + step) % screens + screens) % screens;
            if (ok || e != kTimer) Draw();
        }
        Hold(kLed, 1);
    }
}
