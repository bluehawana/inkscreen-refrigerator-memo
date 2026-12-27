// Wi-Fi setup: the display opens its own password-protected network with a one-page form.
extern const uint8_t setup_png[] asm("_binary_setup_bin_start");
static char options[4096], notice[400];
static volatile bool saved = false;

static void AddEscaped(char* out, size_t cap, const char* s) {
    size_t n = strlen(out);
    for (; *s && n + 7 < cap; ++s) {
        if (strchr("<>&\"'", *s)) n += snprintf(out + n, cap - n, "&#%d;", *s);
        else { out[n++] = *s; out[n] = 0; }
    }
}

static esp_err_t GetForm(httpd_req_t* r) {
    ESP_LOGI(TAG, "setup page opened");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(r, "<!doctype html><meta name=viewport content='width=device-width'><title>Fridge display</title>"
        "<style>body{font:18px system-ui;max-width:26em;margin:2em auto;padding:0 1em}input,select,button{font:inherit;width:100%;padding:.6em;margin:.3em 0 1.2em;box-sizing:border-box}</style>"
        "<h2>Fridge display Wi-Fi</h2>");
    if (notice[0]) httpd_resp_sendstr_chunk(r, notice);
    httpd_resp_sendstr_chunk(r, "<form method=post action=/save><label>Your home Wi-Fi<select name=s onchange=\"h.hidden=this.value!='?hidden'\">");
    if (options[0]) httpd_resp_sendstr_chunk(r, options);
    httpd_resp_sendstr_chunk(r, "<option value='?hidden'>Hidden network...</option></select></label>"
        "<label id=h hidden>Exact network name<input name=t maxlength=32 autocapitalize=none autocorrect=off></label>"
        "<label>Wi-Fi password<input name=p type=password maxlength=63></label><button>Connect</button></form>");
    return httpd_resp_sendstr_chunk(r, nullptr);
}

static void Field(const char* body, char key, char* out, size_t cap) {
    const char* p = body;
    out[0] = 0;
    while (p && !(p[0] == key && p[1] == '=')) { p = strchr(p, '&'); if (p) ++p; }
    if (!p) return;
    size_t n = 0;
    for (p += 2; *p && *p != '&' && n + 1 < cap; ++p) {
        if (*p == '+') out[n++] = ' ';
        else if (*p == '%' && p[1] && p[2]) { const char h[3] = {p[1], p[2], 0}; out[n++] = static_cast<char>(strtol(h, nullptr, 16)); p += 2; }
        else out[n++] = *p;
    }
    out[n] = 0;
}

static esp_err_t PostSave(httpd_req_t* r) {
    char body[600] = {}, ssid[33], typed[33], pass[65];
    if (r->content_len >= sizeof body) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Too long");
    for (size_t got = 0; got < r->content_len;) {
        const int n = httpd_req_recv(r, body + got, r->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    Field(body, 's', ssid, sizeof ssid); Field(body, 't', typed, sizeof typed); Field(body, 'p', pass, sizeof pass);
    const char* name = strcmp(ssid, "?hidden") ? ssid : typed;
    nvs_handle_t h;
    esp_err_t err = name[0] ? nvs_open("fridge", NVS_READWRITE, &h) : ESP_ERR_INVALID_ARG;
    if (err == ESP_OK) {
        err = nvs_set_str(h, "ssid", name);
        if (err == ESP_OK) err = nvs_set_str(h, "password", pass);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "wifi details saved: %s", esp_err_to_name(err));
    if (err != ESP_OK) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Could not save. Go back and try again.");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_sendstr(r, "<meta name=viewport content='width=device-width'><body style='font:18px system-ui;margin:2em'><h2>Saved</h2>The display is connecting. If the setup picture comes back, check the password and try again.");
    saved = true;
    return ESP_OK;
}

// Answers every name lookup with our own address, so phones open the setup page by themselves.
static void DnsTask(void*) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in me = {}, from;
    me.sin_family = AF_INET;
    me.sin_port = htons(53);
    if (s < 0 || bind(s, reinterpret_cast<sockaddr*>(&me), sizeof me) != 0) { ESP_LOGE(TAG, "dns failed"); vTaskDelete(nullptr); }
    static uint8_t b[300];
    while (true) {
        socklen_t fl = sizeof from;
        const int n = recvfrom(s, b, 256, 0, reinterpret_cast<sockaddr*>(&from), &fl);
        if (n < 17 || (b[2] & 0x80) || b[4] || b[5] != 1) continue;
        int q = 12;
        while (q < n && b[q]) q += b[q] + 1;
        q += 5;
        if (q > n) continue;
        const bool a = b[q - 4] == 0 && b[q - 3] == 1;
        b[2] = 0x84; b[3] = 0;
        b[6] = 0; b[7] = a;
        memset(b + 8, 0, 4);
        int len = q;
        if (a) {
            static const uint8_t ans[] = {0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 5, 0, 4, 192, 168, 4, 1};
            memcpy(b + q, ans, sizeof ans);
            len += sizeof ans;
        }
        sendto(s, b, len, 0, reinterpret_cast<sockaddr*>(&from), fl);
    }
}

// Returns only when nobody finished setup in time.
static void Setup() {
    in_setup = true;
    esp_wifi_disconnect();
    if (!wifi_ready) InitWifi();
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    esp_netif_create_default_wifi_ap();
    wifi_config_t ap = {};
    strcpy(reinterpret_cast<char*>(ap.ap.ssid), "Fridge-Setup");
    strcpy(reinterpret_cast<char*>(ap.ap.password), SETUP_PASS);
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    esp_wifi_start();
    vTaskDelay(pdMS_TO_TICKS(500));
    const esp_err_t scan = esp_wifi_scan_start(nullptr, true);
    uint16_t n = 20;
    static wifi_ap_record_t found[20];
    if (esp_wifi_scan_get_ap_records(&n, found) != ESP_OK) n = 0;
    bool seen = false;
    for (int i = 0; i < n; ++i) {
        const char* s = reinterpret_cast<const char*>(found[i].ssid);
        if (wanted[0] && !strcmp(s, wanted)) seen = true;
        bool dup = !s[0];
        for (int j = 0; j < i; ++j) dup |= !strcmp(s, reinterpret_cast<const char*>(found[j].ssid));
        if (dup || strlen(options) > sizeof options - 300) continue;
        strcat(options, strcmp(s, HOME_SSID) ? "<option>" : "<option selected>"); AddEscaped(options, sizeof options - 12, s); strcat(options, "</option>");
    }
    if (wanted[0]) {
        strcpy(notice, "<p><b>Could not connect to &ldquo;"); AddEscaped(notice, sizeof notice - 90, wanted);
        strcat(notice, seen ? "&rdquo;. Check the password.</b>" : "&rdquo;. No 2.4 GHz network with that name is in range.</b>");
    }
    ESP_LOGI(TAG, "scan %s: %d networks, stored network visible: %d", esp_err_to_name(scan), n, seen);
    httpd_handle_t srv = nullptr;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.stack_size = 8192;
    hc.uri_match_fn = httpd_uri_match_wildcard;
    hc.lru_purge_enable = true;
    ESP_ERROR_CHECK(httpd_start(&srv, &hc));
    httpd_uri_t form = {}, save = {};
    form.uri = "/*"; form.method = HTTP_GET; form.handler = GetForm;
    save.uri = "/save"; save.method = HTTP_POST; save.handler = PostSave;
    httpd_register_uri_handler(srv, &form);
    httpd_register_uri_handler(srv, &save);
    xTaskCreate(DnsTask, "dns", 4096, nullptr, 5, nullptr);
    memcpy(frame, setup_png, sizeof frame);
    ESP_LOGI(TAG, "setup screen: %s", esp_err_to_name(Show()));
    for (int s = 0; !saved && (s < 900 || usb_serial_jtag_is_connected()); ++s) vTaskDelay(pdMS_TO_TICKS(1000));
    if (saved) { vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart(); }
    httpd_stop(srv);
}
