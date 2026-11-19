#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "lwip/inet.h"
#include "lwip/ip4_addr.h"

#define TAG "PMBUS_OLED"
#define PMBUS_SDA GPIO_NUM_5
#define PMBUS_SCL GPIO_NUM_4
#define OLED_SDA GPIO_NUM_7
#define OLED_SCL GPIO_NUM_6
#define PMBUS_ADDR 0x5B
#define OLED_ADDR_7BIT 0x3C /* The module label 0x78 is the 8-bit write address. */
#define I2C_SPEED_HZ 100000
#define OLED_W 128
#define OLED_PAGES 8
#include "project_config.h"
#define WEB_PAGE_SIZE 2400

static uint8_t fb[OLED_W * OLED_PAGES];
static i2c_master_dev_handle_t pmbus_dev;
static i2c_master_dev_handle_t oled_dev;
static SemaphoreHandle_t telemetry_mutex;
static httpd_handle_t web_server;

typedef struct {
    float vin, iin, vout, iout, temp, pin, pout, efficiency;
    uint16_t fan;
    bool valid;
} telemetry_t;

static telemetry_t telemetry;

static const uint8_t *glyph(char c)
{
    static const uint8_t sp[5] = {0,0,0,0,0};
    static const uint8_t dot[5] = {0,0,0,0,0x40};
    static const uint8_t dash[5] = {0x08,0x08,0x08,0x08,0x08};
    static const uint8_t n0[5] = {0x3E,0x51,0x49,0x45,0x3E};
    static const uint8_t n1[5] = {0x00,0x42,0x7F,0x40,0x00};
    static const uint8_t n2[5] = {0x42,0x61,0x51,0x49,0x46};
    static const uint8_t n3[5] = {0x21,0x41,0x45,0x4B,0x31};
    static const uint8_t n4[5] = {0x18,0x14,0x12,0x7F,0x10};
    static const uint8_t n5[5] = {0x27,0x45,0x45,0x45,0x39};
    static const uint8_t n6[5] = {0x3C,0x4A,0x49,0x49,0x30};
    static const uint8_t n7[5] = {0x01,0x71,0x09,0x05,0x03};
    static const uint8_t n8[5] = {0x36,0x49,0x49,0x49,0x36};
    static const uint8_t n9[5] = {0x06,0x49,0x49,0x29,0x1E};
    static const uint8_t A[5] = {0x7E,0x11,0x11,0x11,0x7E};
    static const uint8_t B[5] = {0x7F,0x49,0x49,0x49,0x36};
    static const uint8_t C[5] = {0x3E,0x41,0x41,0x41,0x22};
    static const uint8_t D[5] = {0x7F,0x41,0x41,0x22,0x1C};
    static const uint8_t E[5] = {0x7F,0x49,0x49,0x49,0x41};
    static const uint8_t F[5] = {0x7F,0x09,0x09,0x09,0x01};
    static const uint8_t H[5] = {0x7F,0x08,0x08,0x08,0x7F};
    static const uint8_t I[5] = {0x00,0x41,0x7F,0x41,0x00};
    static const uint8_t K[5] = {0x7F,0x08,0x14,0x22,0x41};
    static const uint8_t M[5] = {0x7F,0x02,0x0C,0x02,0x7F};
    static const uint8_t N[5] = {0x7F,0x06,0x18,0x60,0x7F};
    static const uint8_t O[5] = {0x3E,0x41,0x41,0x41,0x3E};
    static const uint8_t P[5] = {0x7F,0x09,0x09,0x09,0x06};
    static const uint8_t R[5] = {0x7F,0x09,0x19,0x29,0x46};
    static const uint8_t S[5] = {0x46,0x49,0x49,0x49,0x31};
    static const uint8_t T[5] = {0x01,0x01,0x7F,0x01,0x01};
    static const uint8_t U[5] = {0x3F,0x40,0x40,0x40,0x3F};
    static const uint8_t V[5] = {0x1F,0x20,0x40,0x20,0x1F};
    static const uint8_t X[5] = {0x63,0x14,0x08,0x14,0x63};
    switch (c) {
        case '0': return n0; case '1': return n1; case '2': return n2; case '3': return n3; case '4': return n4;
        case '5': return n5; case '6': return n6; case '7': return n7; case '8': return n8; case '9': return n9;
        case 'A': return A; case 'B': return B; case 'C': return C; case 'D': return D; case 'E': return E; case 'F': return F;
        case 'H': return H; case 'I': return I; case 'K': return K; case 'M': return M; case 'N': return N; case 'O': return O;
        case 'P': return P; case 'R': return R; case 'S': return S; case 'T': return T; case 'X': return X;
        case 'U': return U; case 'V': return V; case '.': return dot; case '-': return dash; default: return sp;
    }
}

static void draw_text(int page, const char *s)
{
    int x = 0;
    while (*s && x < OLED_W - 5) {
        const uint8_t *g = glyph(*s++);
        for (int i = 0; i < 5 && x + i < OLED_W; i++) fb[page * OLED_W + x + i] = g[i];
        x += 6;
    }
}

static esp_err_t oled_cmd(uint8_t c)
{
    uint8_t b[2] = {0x00, c};
    return i2c_master_transmit(oled_dev, b, sizeof(b), 100);
}

static esp_err_t oled_cmds(const uint8_t *cmds, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        esp_err_t e = oled_cmd(cmds[i]);
        if (e != ESP_OK) return e;
    }
    return ESP_OK;
}

static esp_err_t oled_init(void)
{
    static const uint8_t init[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA, 0x12,
        0x81, 0x8F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
    };
    return oled_cmds(init, sizeof(init));
}

static esp_err_t oled_flush(void)
{
    uint8_t tx[17];
    for (int page = 0; page < OLED_PAGES; ++page) {
        uint8_t pos[] = {0x00, (uint8_t)(0xB0 | page), 0x00, 0x10};
        esp_err_t e = i2c_master_transmit(oled_dev, pos, sizeof(pos), 100);
        if (e != ESP_OK) return e;
        for (int x = 0; x < OLED_W; x += 16) {
            tx[0] = 0x40;
            memcpy(&tx[1], &fb[page * OLED_W + x], 16);
            e = i2c_master_transmit(oled_dev, tx, sizeof(tx), 100);
            if (e != ESP_OK) return e;
        }
    }
    return ESP_OK;
}

static float linear11(uint16_t raw)
{
    int exp = (raw >> 11) & 0x1F;
    if (exp & 0x10) exp -= 32;
    int mant = raw & 0x7FF;
    if (mant & 0x400) mant -= 2048;
    return (float)mant * powf(2.0f, (float)exp);
}

static esp_err_t pmbus_read(uint8_t command, uint16_t *raw, uint8_t *pec)
{
    uint8_t w = command, r[3] = {0};
    esp_err_t e = i2c_master_transmit_receive(pmbus_dev, &w, 1, r, sizeof(r), 100);
    if (e == ESP_OK) {
        *raw = (uint16_t)r[0] | ((uint16_t)r[1] << 8);
        *pec = r[2];
    }
    return e;
}

static void make_screen(void)
{
    uint16_t raw;
    uint8_t pec;
    float vin=0, iin=0, vout=0, iout=0, temp=0;
    uint16_t fan=0;
    float pin=0, pout=0, efficiency=0;
    bool ok = true;
    if (pmbus_read(0x88, &raw, &pec) != ESP_OK) ok=false; else vin=linear11(raw);
    if (pmbus_read(0x89, &raw, &pec) != ESP_OK) ok=false; else iin=linear11(raw);
    if (pmbus_read(0x8B, &raw, &pec) != ESP_OK) ok=false; else vout=(float)raw / 512.0f; /* VOUT_MODE = -9 */
    if (pmbus_read(0x8C, &raw, &pec) != ESP_OK) ok=false; else iout=linear11(raw);
    if (pmbus_read(0x8D, &raw, &pec) != ESP_OK) ok=false; else temp=linear11(raw);
    if (pmbus_read(0x90, &raw, &pec) != ESP_OK) ok=false; else fan=raw;
    if (ok) {
        pin = vin * iin;
        pout = vout * iout;
        efficiency = (pin > 0.001f) ? (pout * 100.0f / pin) : 0.0f;
    }

    if (ok) {
        ESP_LOGI(TAG, "VIN=%.2f V IIN=%.4f A Pin=%.2f W VOUT=%.3f V IOUT=%.4f A Pout=%.2f W Eff=%.2f%% T=%.2f C FAN=%u RPM", vin, iin, pin, vout, iout, pout, efficiency, temp, fan);
    } else {
        ESP_LOGW(TAG, "PMBus 0x5B read failed; OLED shows error status");
    }

    if (telemetry_mutex && xSemaphoreTake(telemetry_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        telemetry.vin = vin;
        telemetry.iin = iin;
        telemetry.vout = vout;
        telemetry.iout = iout;
        telemetry.temp = temp;
        telemetry.fan = fan;
        telemetry.pin = pin;
        telemetry.pout = pout;
        telemetry.efficiency = efficiency;
        telemetry.valid = ok;
        xSemaphoreGive(telemetry_mutex);
    }

    memset(fb, 0, sizeof(fb));
    char line[32];
    if (!ok) {
        draw_text(1, "PMBUS ERROR");
        draw_text(3, "CHECK 0X5B");
    } else {
        snprintf(line, sizeof(line), "VIN %.1fV", vin); draw_text(0, line);
        snprintf(line, sizeof(line), "IIN %.3fA", iin); draw_text(1, line);
        snprintf(line, sizeof(line), "PIN %.1fW", pin); draw_text(2, line);
        snprintf(line, sizeof(line), "VOUT %.2fV", vout); draw_text(3, line);
        snprintf(line, sizeof(line), "IOUT %.3fA", iout); draw_text(4, line);
        snprintf(line, sizeof(line), "POUT %.1fW", pout); draw_text(5, line);
        snprintf(line, sizeof(line), "EFF %.1f%%", efficiency); draw_text(6, line);
    }
}

static esp_err_t web_root_handler(httpd_req_t *req)
{
    telemetry_t t = {0};
    if (telemetry_mutex && xSemaphoreTake(telemetry_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        t = telemetry;
        xSemaphoreGive(telemetry_mutex);
    }

    char *page = malloc(WEB_PAGE_SIZE);
    if (!page) {
        httpd_resp_send_500(req);
        return ESP_ERR_NO_MEM;
    }
    int n;
    if (t.valid) {
        n = snprintf(page, WEB_PAGE_SIZE,
            "<!doctype html><html><head><meta charset='utf-8'>"
            "<meta http-equiv='refresh' content='1'><meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>DPS750XB-A PMBus</title><style>body{font-family:Arial;background:#f4f6f8;max-width:560px;margin:30px auto;padding:0 16px;color:#202124}"
            "h1{font-size:24px}table{border-collapse:collapse;width:100%%;background:white;box-shadow:0 1px 5px #bbb}td{padding:12px;border-bottom:1px solid #ddd}td:last-child{text-align:right;font-weight:bold}"
            ".meta{color:#5f6368;font-size:14px}</style></head><body><h1>DPS750XB-A PMBus</h1>"
            "<p class='meta'>ESP32-S3 &middot; static IP %s &middot; refresh 1 s</p><table>"
            "<tr><td>Input voltage</td><td>%.2f V</td></tr>"
            "<tr><td>Input current</td><td>%.4f A</td></tr>"
            "<tr><td>Pin</td><td>%.2f W</td></tr>"
            "<tr><td>Output voltage</td><td>%.3f V</td></tr>"
            "<tr><td>Output current</td><td>%.4f A</td></tr>"
            "<tr><td>Pout</td><td>%.2f W</td></tr>"
            "<tr><td>Efficiency</td><td>%.2f %%</td></tr>"
            "<tr><td>Temperature</td><td>%.2f &deg;C</td></tr>"
            "<tr><td>Fan speed</td><td>%u RPM</td></tr></table></body></html>",
            STATIC_IP, t.vin, t.iin, t.pin, t.vout, t.iout, t.pout, t.efficiency, t.temp, t.fan);
    } else {
        n = snprintf(page, WEB_PAGE_SIZE,
            "<!doctype html><html><head><meta http-equiv='refresh' content='1'><meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>DPS750XB-A PMBus</title></head><body><h1>DPS750XB-A PMBus</h1>"
            "<p>Waiting for PMBus device at 0x5B...</p></body></html>");
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    (void)n;
    esp_err_t err = httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
    free(page);
    return err;
}

static void start_web_server(void)
{
    if (web_server) return;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.lru_purge_enable = true;
    if (httpd_start(&web_server, &config) == ESP_OK) {
        static const httpd_uri_t root = {
            .uri = "/", .method = HTTP_GET, .handler = web_root_handler, .user_ctx = NULL
        };
        httpd_register_uri_handler(web_server, &root);
        ESP_LOGI(TAG, "Web interface: http://%s/", STATIC_IP);
    } else {
        ESP_LOGE(TAG, "HTTP server start failed");
    }
}

static void set_static_ip(esp_netif_t *netif)
{
    esp_err_t err = esp_netif_dhcpc_stop(netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_LOGE(TAG, "DHCP stop failed: %s", esp_err_to_name(err));
        return;
    }
    esp_netif_ip_info_t ip_info = {0};
    ip_info.ip.addr = ipaddr_addr(STATIC_IP);
    ip_info.netmask.addr = ipaddr_addr(STATIC_NETMASK);
    ip_info.gw.addr = ipaddr_addr(STATIC_GATEWAY);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(netif, &ip_info));
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    esp_netif_t *netif = (esp_netif_t *)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
        set_static_ip(netif);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "Wi-Fi disconnected, retrying");
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Wi-Fi connected, IP=" IPSTR, IP2STR(&event->ip_info.ip));
        start_web_server();
    }
}

static void wifi_init_sta(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    assert(netif);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, netif));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, netif));

    wifi_config_t wifi_config = {0};
    strlcpy((char *)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, WIFI_PASSWORD, sizeof(wifi_config.sta.password));
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "Wi-Fi STA starting, SSID=%s static IP=%s gateway=%s", WIFI_SSID, STATIC_IP, STATIC_GATEWAY);
}

void app_main(void)
{
    telemetry_mutex = xSemaphoreCreateMutex();
    configASSERT(telemetry_mutex);
    i2c_master_bus_handle_t pmbus_bus = NULL, oled_bus = NULL;
    i2c_master_bus_config_t pbc = {
        .i2c_port = I2C_NUM_0, .sda_io_num = PMBUS_SDA, .scl_io_num = PMBUS_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_config_t obc = {
        .i2c_port = I2C_NUM_1, .sda_io_num = OLED_SDA, .scl_io_num = OLED_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&pbc, &pmbus_bus));
    ESP_ERROR_CHECK(i2c_new_master_bus(&obc, &oled_bus));
    i2c_device_config_t pdc = {.device_address = PMBUS_ADDR, .scl_speed_hz = I2C_SPEED_HZ};
    i2c_device_config_t odc = {.device_address = OLED_ADDR_7BIT, .scl_speed_hz = I2C_SPEED_HZ};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(pmbus_bus, &pdc, &pmbus_dev));
    ESP_ERROR_CHECK(i2c_master_bus_add_device(oled_bus, &odc, &oled_dev));
    ESP_ERROR_CHECK(oled_init());
    ESP_LOGI(TAG, "PMBus SDA=%d SCL=%d addr=0x%02X; OLED SDA=%d SCL=%d addr=0x%02X (label 0x78)", PMBUS_SDA, PMBUS_SCL, PMBUS_ADDR, OLED_SDA, OLED_SCL, OLED_ADDR_7BIT);
    wifi_init_sta();
    while (1) {
        make_screen();
        esp_err_t e = oled_flush();
        if (e != ESP_OK) ESP_LOGW(TAG, "OLED write failed: %s", esp_err_to_name(e));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
