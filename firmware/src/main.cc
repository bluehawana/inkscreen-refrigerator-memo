// Fridge display: wake, fetch one ready-made picture from our own service, show it, sleep.
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/usb_serial_jtag.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include "secrets.h"
#include "zectrix_epd.h"

static const char* TAG = "fridge";
static constexpr gpio_num_t kOk = GPIO_NUM_0, kDown = GPIO_NUM_18, kLatch = GPIO_NUM_17,
                            kLed = GPIO_NUM_3, kNfc = GPIO_NUM_21, kAudio = GPIO_NUM_42;
RTC_DATA_ATTR static int screen_index = 0;
RTC_DATA_ATTR static int failures = 0;
static uint8_t frame[ZECTRIX_EPD_1BPP_FRAME_BYTES];
static int frame_len, screens = 3, sleep_s = 900;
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
    wifi_config_t cfg = {};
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
    ESP_ERROR_CHECK(esp_wifi_start());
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

static bool Fetch(int n) {
    char url[200];
    snprintf(url, sizeof url, "%s/frame?n=%d", SERVICE_URL, n);
    frame_len = 0;
    esp_http_client_config_t c = {};
    c.url = url;
    c.timeout_ms = 15000;
    c.crt_bundle_attach = esp_crt_bundle_attach;
    c.event_handler = OnHttp;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    esp_http_client_set_header(h, "Authorization", "Bearer " API_KEY);
    const esp_err_t err = esp_http_client_perform(h);
    const int status = esp_http_client_get_status_code(h);
    esp_http_client_cleanup(h);
    ESP_LOGI(TAG, "screen %d: %s http=%d bytes=%d", n, esp_err_to_name(err), status, frame_len);
    return err == ESP_OK && status == 200 && frame_len == static_cast<int>(sizeof frame);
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

static bool Update() {
    const bool online = xEventGroupWaitBits(events, 1, pdFALSE, pdTRUE, pdMS_TO_TICKS(20000)) & 1;
    if (online && (Fetch(screen_index) || Fetch(screen_index))) {
        const esp_err_t err = Show();
        ESP_LOGI(TAG, "display: %s", esp_err_to_name(err));
        failures = 0;
    } else {
        ESP_LOGE(TAG, "update failed (online=%d); keeping the old picture", online);
        failures++;
        sleep_s = failures < 4 ? 300 : 3600;
    }
    if (screens < 1 || screens > 20) screens = 3;
    if (sleep_s < 60 || sleep_s > 86400) sleep_s = 900;
    return online;
}

static void Step(int by) { screen_index = ((screen_index + by) % screens + screens) % screens; }

extern "C" void app_main() {
    gpio_deep_sleep_hold_dis();
    Hold(kLatch, 1);  // keeps the battery connected
    Hold(kLed, 1);    // off
    Hold(kNfc, 0);
    Hold(kAudio, 0);
    for (gpio_num_t b : {kOk, kDown}) {
        rtc_gpio_hold_dis(b);
        rtc_gpio_deinit(b);
        gpio_set_direction(b, GPIO_MODE_INPUT);
        gpio_set_pull_mode(b, GPIO_PULLUP_ONLY);
    }
    const auto cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_TIMER && failures == 0) Step(1);
    if (cause == ESP_SLEEP_WAKEUP_EXT1) Step(esp_sleep_get_ext1_wakeup_status() & (1ULL << kDown) ? -1 : 1);
    ESP_LOGI(TAG, "wake cause %d, screen %d", cause, screen_index);

    events = xEventGroupCreate();
    const esp_err_t nvs = nvs_flash_init();  // never erase: it holds the wifi details
    if (nvs != ESP_OK) ESP_LOGE(TAG, "nvs: %s", esp_err_to_name(nvs));
    const bool online = nvs == ESP_OK && StartWifi() && Update();
    // Only when someone is there (power-on or button), so a router outage never replaces the picture.
    if (!online && nvs == ESP_OK && cause != ESP_SLEEP_WAKEUP_TIMER) { Setup(); sleep_s = 3600; }

    // On a computer's USB port stay awake, so the device can be reflashed and logged.
    vTaskDelay(pdMS_TO_TICKS(200));
    int waited = 0;
    while (usb_serial_jtag_is_connected()) {
        vTaskDelay(pdMS_TO_TICKS(50));
        waited += 50;
        const int by = !gpio_get_level(kOk) ? 1 : !gpio_get_level(kDown) ? -1 : 0;
        if (by || waited >= sleep_s * 1000) {
            Step(by ? by : failures ? 0 : 1);
            Update();
            waited = 0;
        }
    }

    esp_wifi_stop();
    for (gpio_num_t b : {kOk, kDown}) {
        while (!gpio_get_level(b)) vTaskDelay(pdMS_TO_TICKS(20));
        rtc_gpio_init(b);
        rtc_gpio_set_direction(b, RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_en(b);
        rtc_gpio_pulldown_dis(b);
    }
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    esp_sleep_enable_ext1_wakeup((1ULL << kOk) | (1ULL << kDown), ESP_EXT1_WAKEUP_ANY_LOW);
    esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(sleep_s) * 1000000ULL);
    gpio_deep_sleep_hold_en();
    ESP_LOGI(TAG, "sleeping %d s", sleep_s);
    esp_deep_sleep_start();
}
