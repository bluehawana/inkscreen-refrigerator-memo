// Reads the open story aloud: one task downloads mu-law sound, the main task plays it meanwhile.
static constexpr int kSpeechRate = 16000, kSpeechCap = 5 * 1024 * 1024;  // about 5 minutes
static uint8_t* sound;
static std::atomic<int> sound_len;
static std::atomic<bool> sound_done, sound_stop;
static int sound_parts;
static char sound_id[12];

static esp_err_t OnSpeechHttp(esp_http_client_event_t* e) {
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "x-parts")) sound_parts = atoi(e->header_value);
    return ESP_OK;
}

static void SpeechTask(void*) {
    if (Connect()) {
        esp_http_client_handle_t h = NewClient(OnSpeechHttp);
        sound_parts = 1;
        for (int part = 0; part < sound_parts && !sound_stop; ++part) {
            char url[200];
            snprintf(url, sizeof url, "%s/speech?id=%s&part=%d", SERVICE_URL, sound_id, part);
            esp_http_client_set_url(h, url);
            bool ok = esp_http_client_open(h, 0) == ESP_OK && esp_http_client_fetch_headers(h) >= 0 && esp_http_client_get_status_code(h) == 200;
            ESP_LOGI(TAG, "speech part %d of %d: http=%d", part + 1, sound_parts, esp_http_client_get_status_code(h));
            while (ok && !sound_stop && sound_len < kSpeechCap) {
                const int n = esp_http_client_read(h, reinterpret_cast<char*>(sound + sound_len), std::min(4096, kSpeechCap - sound_len.load()));
                if (n < 0) ok = false;
                if (n <= 0) break;
                sound_len += n;
            }
            esp_http_client_close(h);
            if (!ok) break;
        }
        esp_http_client_cleanup(h);
    }
    Disconnect();
    sound_done = true;
    vTaskDelete(nullptr);
}

static int16_t MuLaw(uint8_t u) {
    u = ~u;
    const int t = (((u & 0x0f) << 3) + 0x84) << ((u & 0x70) >> 4);
    return static_cast<int16_t>(u & 0x80 ? 0x84 - t : t - 0x84);
}

struct Speaker {
    i2c_master_bus_handle_t bus = nullptr;
    i2s_chan_handle_t tx = nullptr;
    const audio_codec_data_if_t* data = nullptr;
    const audio_codec_ctrl_if_t* ctrl = nullptr;
    const audio_codec_gpio_if_t* gpio = nullptr;
    const audio_codec_if_t* codec = nullptr;
    esp_codec_dev_handle_t dev = nullptr;
    bool enabled = false;

    bool Open() {
        Hold(kAudio, 1);
        vTaskDelay(pdMS_TO_TICKS(50));
        gpio_hold_dis(GPIO_NUM_46);
        i2c_master_bus_config_t bc = {};
        bc.i2c_port = I2C_NUM_0;
        bc.sda_io_num = GPIO_NUM_47;
        bc.scl_io_num = GPIO_NUM_48;
        bc.clk_source = I2C_CLK_SRC_DEFAULT;
        bc.glitch_ignore_cnt = 7;
        bc.flags.enable_internal_pullup = 1;
        if (i2c_new_master_bus(&bc, &bus) != ESP_OK) return false;
        i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
        cc.auto_clear_after_cb = true;
        if (i2s_new_channel(&cc, &tx, nullptr) != ESP_OK) return false;
        i2s_std_config_t sc = {};
        sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSpeechRate);
        sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
        sc.gpio_cfg.mclk = GPIO_NUM_14;
        sc.gpio_cfg.bclk = GPIO_NUM_15;
        sc.gpio_cfg.ws = GPIO_NUM_38;
        sc.gpio_cfg.dout = GPIO_NUM_45;
        sc.gpio_cfg.din = GPIO_NUM_NC;
        if (i2s_channel_init_std_mode(tx, &sc) != ESP_OK || i2s_channel_enable(tx) != ESP_OK) return false;
        enabled = true;
        audio_codec_i2s_cfg_t dc = {};
        dc.port = I2S_NUM_0;
        dc.tx_handle = tx;
        data = audio_codec_new_i2s_data(&dc);
        audio_codec_i2c_cfg_t ic = {};
        ic.port = I2C_NUM_0;
        ic.addr = ES8311_CODEC_DEFAULT_ADDR;
        ic.bus_handle = bus;
        ctrl = audio_codec_new_i2c_ctrl(&ic);
        gpio = audio_codec_new_gpio();
        if (!data || !ctrl || !gpio) return false;
        es8311_codec_cfg_t ec = {};
        ec.ctrl_if = ctrl;
        ec.gpio_if = gpio;
        ec.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
        ec.pa_pin = GPIO_NUM_46;
        ec.use_mclk = true;
        ec.hw_gain.pa_voltage = 5.0;
        ec.hw_gain.codec_dac_voltage = 3.3;
        codec = es8311_codec_new(&ec);
        if (!codec) return false;
        esp_codec_dev_cfg_t vc = {};
        vc.dev_type = ESP_CODEC_DEV_TYPE_OUT;
        vc.codec_if = codec;
        vc.data_if = data;
        dev = esp_codec_dev_new(&vc);
        esp_codec_dev_sample_info_t fs = {};
        fs.bits_per_sample = 16;
        fs.channel = 1;
        fs.sample_rate = kSpeechRate;
        return dev && esp_codec_dev_open(dev, &fs) == ESP_CODEC_DEV_OK && esp_codec_dev_set_out_vol(dev, 75) == ESP_CODEC_DEV_OK;
    }
    void Close() {
        if (dev) { esp_codec_dev_close(dev); esp_codec_dev_delete(dev); }
        if (codec) audio_codec_delete_codec_if(codec);
        if (ctrl) audio_codec_delete_ctrl_if(ctrl);
        if (gpio) audio_codec_delete_gpio_if(gpio);
        if (data) audio_codec_delete_data_if(data);
        if (tx) { if (enabled) i2s_channel_disable(tx); i2s_del_channel(tx); }
        if (bus) i2c_del_master_bus(bus);
        Hold(GPIO_NUM_46, 0);  // amplifier off
        Hold(kAudio, 0);
    }
};

// True if any sound was played. Any button stops it.
static bool Speak(const char* id) {
    if (!sound) sound = static_cast<uint8_t*>(heap_caps_malloc(kSpeechCap, MALLOC_CAP_SPIRAM));
    if (!sound) { ESP_LOGE(TAG, "no memory for speech"); return false; }
    strlcpy(sound_id, id, sizeof sound_id);
    sound_len = 0;
    sound_done = sound_stop = false;
    if (xTaskCreate(SpeechTask, "speech", 8192, nullptr, 5, nullptr) != pdPASS) return false;
    Speaker spk;
    const bool open = spk.Open();
    ESP_LOGI(TAG, "speaker ready=%d", open);
    int at = 0;
    bool playing = false, stopped = false;
    static int16_t pcm[320];
    while (open) {
        Event e;
        if (xQueuePeek(queue, &e, 0) == pdTRUE) {
            if (e != kRoundHeld) xQueueReceive(queue, &e, 0);
            stopped = true;
            break;
        }
        const int have = sound_len - at;
        if (!playing && (have > kSpeechRate / 2 || (sound_done && have > 0))) { playing = true; ESP_LOGI(TAG, "speaking"); }
        if (!have && sound_done) break;
        if (!playing || !have) { playing = false; vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        const int n = std::min(have, 320);
        for (int i = 0; i < 320; ++i) pcm[i] = i < n ? MuLaw(sound[at + i]) : 0;
        if (esp_codec_dev_write(spk.dev, pcm, sizeof pcm) != ESP_CODEC_DEV_OK) { ESP_LOGE(TAG, "speaker write failed"); break; }
        at += n;
    }
    if (!stopped && at) vTaskDelay(pdMS_TO_TICKS(150));
    spk.Close();
    sound_stop = true;
    while (!sound_done) vTaskDelay(pdMS_TO_TICKS(20));
    ESP_LOGI(TAG, "speech end: %d s played, stopped=%d", at / kSpeechRate, stopped);
    return at > 0 || stopped;
}
