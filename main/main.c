/*
 * TLA PS2 Wired Controller -> BLE HID Gamepad, ESP32-C3 / ESP-IDF.
 * Pin mapping and PS2 electrical timings retained from C3_v11.ino.
 * HID transport uses Espressif ESP-IDF esp_hid example (Unlicense/CC0).
 */
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "status_led.h"
#include "esp_hid_gap.h"
#include "esp_hidd.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

#define PS2_PIN_DAT GPIO_NUM_4
#define PS2_PIN_CMD GPIO_NUM_5
#define PS2_PIN_ATT GPIO_NUM_6
#define PS2_PIN_CLK GPIO_NUM_7

#define PS2_POLL_MS 20U
#define PS2_STALE_MS 100U
#define PS2_RECONFIG_MS 1000U
#define HID_REPORT_ID 1U
#define HID_PAYLOAD_LEN 9U
#define AXIS_CENTER 128U
#define AXIS_DEADZONE 9

static const char *TAG = "TLA_PS2_BLE";
static const char *DEVICE_NAME = "TLA PS2 Gamepad";
static esp_hidd_dev_t *s_hid;
static atomic_bool s_ble_connected;

/* Report 1: 16 buttons, hat (D-Pad), X/Y/Z/Rz, Brake/Accelerator; 9 bytes. */
static const uint8_t s_hid_report_map[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, /* Generic Desktop / Game Pad / Application */
    0x85, HID_REPORT_ID,                  /* Report ID 1 */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, /* Button 1 .. 16; Android-friendly usages */
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
    0x95, 0x10, 0x81, 0x02,             /* 16 1-bit buttons */
    0x05, 0x01, 0x09, 0x39,             /* Hat Switch */
    0x15, 0x00, 0x25, 0x07,             /* 0..7; 8 = neutral (null state) */
    0x35, 0x00, 0x46, 0x3B, 0x01,      /* Physical 0..315 degrees */
    0x65, 0x14, 0x75, 0x04, 0x95, 0x01,
    0x81, 0x42,                         /* Input(Data,Var,Abs,Null State) */
    0x65, 0x00, 0x75, 0x04, 0x95, 0x01,
    0x81, 0x03,                         /* Hat byte upper-nibble padding */
    0x05, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, /* X Y Z Rz (Android 2 sticks) */
    0x15, 0x00, 0x26, 0xFF, 0x00,      /* Logical 0..255 */
    0x75, 0x08, 0x95, 0x04, 0x81, 0x02,
    0x05, 0x02, 0x09, 0xC5, 0x09, 0xC4, /* Simulation Controls: Brake, Accelerator */
    0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x02, 0x81, 0x02, /* L2/R2 digital -> axes 0 or 255 */
    0xC0
};

static esp_hid_raw_report_map_t s_report_maps[] = {
    {.data = s_hid_report_map, .len = sizeof(s_hid_report_map)}
};

static esp_hid_device_config_t s_hid_config = {
    .vendor_id = 0x303A,
    .product_id = 0xC301,
    .version = 0x0101,
    .device_name = "TLA PS2 Gamepad",
    .manufacturer_name = "TLA Automation",
    .serial_number = "PS2-C3-001",
    .report_maps = s_report_maps,
    .report_maps_len = 1
};

typedef struct {
    uint16_t pressed;    /* PS2 pressed mask, already inverted from active-low */
    uint8_t lx, ly, rx, ry;
    uint8_t l2, r2;     /* resolved trigger value 0..255 */
    uint8_t mode;       /* 0x73 normal analog, 0x79 pressure */
    int64_t last_good_us;
    uint32_t good_frames;
    uint32_t bad_frames;
} ps2_state_t;

static ps2_state_t s_ps2 = {.lx = 128, .ly = 128, .rx = 128, .ry = 128};
static uint8_t s_last_ps2_raw[9];
static bool s_have_ps2_raw = false;
static uint8_t s_last_pressure_bytes[12];
static bool s_have_pressure_bytes = false;
static int64_t s_last_pressure_log_us = 0;

typedef struct __attribute__((packed)) {
    uint16_t buttons; /* HID Button 1..16, little-endian */
    uint8_t hat;      /* low 4 bits 0..7; 8 = neutral */
    uint8_t x, y, z, rz;
    uint8_t brake, accelerator;
} hid_payload_t;
_Static_assert(sizeof(hid_payload_t) == HID_PAYLOAD_LEN, "HID size mismatch");

static inline void pin_write(gpio_num_t gpio, int level) { gpio_set_level(gpio, level); }
static inline int pin_read(gpio_num_t gpio) { return gpio_get_level(gpio); }

static void ps2_gpio_init(void)
{
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << PS2_PIN_CMD) | (1ULL << PS2_PIN_ATT) | (1ULL << PS2_PIN_CLK),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&out));
    gpio_config_t in = {
        .pin_bit_mask = (1ULL << PS2_PIN_DAT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&in));
    pin_write(PS2_PIN_CMD, 1);
    pin_write(PS2_PIN_ATT, 1);
    pin_write(PS2_PIN_CLK, 1);
}

/* PS2 serial: same LSB-first bit-bang sequence and timings as C3_v11.ino. */
static uint8_t ps2_transfer(uint8_t tx)
{
    uint8_t rx = 0;
    for (int bit = 0; bit < 8; ++bit) {
        pin_write(PS2_PIN_CMD, !!(tx & (1U << bit)));
        esp_rom_delay_us(3);
        pin_write(PS2_PIN_CLK, 0);
        esp_rom_delay_us(15);
        if (pin_read(PS2_PIN_DAT)) rx |= (1U << bit);
        pin_write(PS2_PIN_CLK, 1);
        esp_rom_delay_us(15);
    }
    pin_write(PS2_PIN_CMD, 1);
    esp_rom_delay_us(60);
    return rx;
}

static void ps2_begin(void)
{
    pin_write(PS2_PIN_CLK, 1);
    pin_write(PS2_PIN_CMD, 1);
    pin_write(PS2_PIN_ATT, 1);
    esp_rom_delay_us(100);
    pin_write(PS2_PIN_ATT, 0);
    esp_rom_delay_us(100);
}

static void ps2_end(void)
{
    pin_write(PS2_PIN_ATT, 1);
    pin_write(PS2_PIN_CLK, 1);
    pin_write(PS2_PIN_CMD, 1);
    esp_rom_delay_us(200);
}

static void ps2_exchange(const uint8_t tx[9], uint8_t rx[9])
{
    ps2_begin();
    for (unsigned i = 0; i < 9; ++i) rx[i] = ps2_transfer(tx[i]);
    ps2_end();
}

static void ps2_configure(void)
{
    static const uint8_t commands[4][9] = {
        {0x01, 0x43, 0, 1, 0, 0, 0, 0, 0}, /* enter config */
        {0x01, 0x44, 0, 1, 3, 0, 0, 0, 0}, /* analog + lock */
        {0x01, 0x4F, 0, 0xFF, 0xFF, 0x03, 0, 0, 0}, /* DS2 pressure bytes */
        {0x01, 0x43, 0, 0, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A}, /* exit */
    };
    uint8_t response[9];
    for (unsigned i = 0; i < 4; ++i) {
        ps2_exchange(commands[i], response);
        if (i == 2) {
            ESP_LOGI(TAG, "PS2 pressure request: mode=%02X ack=%02X tail=%02X",
                     response[1], response[2], response[8]);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* Returns true only for a normal analog-mode PS2 reply. */
static bool ps2_poll(void)
{
    static const uint8_t cmd[9] = {0x01, 0x42, 0, 0, 0, 0, 0, 0, 0};
    uint8_t rx[21] = {0};
    ps2_begin();
    for (unsigned i = 0; i < 9; ++i) rx[i] = ps2_transfer(cmd[i]);
    /* Only 0x79 needs another 12 bytes: compatible with 0x73 clone pads. */
    if (rx[1] == 0x79 && rx[2] == 0x5A) {
        for (unsigned i = 9; i < 21; ++i) rx[i] = ps2_transfer(0);
    }
    ps2_end();
    if (rx[2] != 0x5A || (rx[1] != 0x73 && rx[1] != 0x79)) {
        ++s_ps2.bad_frames;
        return false;
    }
    /*
     * Diagnostic capture: complete 21-byte DS2 packet, not an inferred L2/R2.
     * Log baseline once, then only pressure-byte changes (at most 10 Hz).
     * This cannot fabricate physical inputs; it isolates PS2 vs HID issues.
     */
    if (rx[1] == 0x79) {
        const int64_t now = esp_timer_get_time();
        const bool changed = !s_have_pressure_bytes ||
            memcmp(rx + 9, s_last_pressure_bytes, 12) != 0;
        if (changed && (!s_have_pressure_bytes ||
            now - s_last_pressure_log_us >= 100000)) {
            ESP_LOGI(TAG,
                     "PS2_21B %02X %02X %02X %02X %02X %02X %02X %02X %02X"
                     " %02X %02X %02X %02X %02X %02X %02X %02X %02X"
                     " %02X %02X %02X",
                     rx[0], rx[1], rx[2], rx[3], rx[4], rx[5], rx[6],
                     rx[7], rx[8], rx[9], rx[10], rx[11], rx[12], rx[13],
                     rx[14], rx[15], rx[16], rx[17], rx[18], rx[19], rx[20]);
            s_last_pressure_log_us = now;
        }
        memcpy(s_last_pressure_bytes, rx + 9, 12);
        s_have_pressure_bytes = true;
    } else {
        s_have_pressure_bytes = false;
    }
    const uint16_t active_low = (uint16_t)rx[3] | ((uint16_t)rx[4] << 8);
    const uint16_t digital = (uint16_t)~active_low;
    /* PS2 pressure bytes #20/#21 = 0-based [19]/[20]. */
    const uint8_t pressure_l2 = rx[1] == 0x79 ? rx[19] : 0;
    const uint8_t pressure_r2 = rx[1] == 0x79 ? rx[20] : 0;
    const uint8_t l2 = pressure_l2 ? pressure_l2 : ((digital & (1U << 8)) ? 255 : 0);
    const uint8_t r2 = pressure_r2 ? pressure_r2 : ((digital & (1U << 9)) ? 255 : 0);
    /* Event-based tracing avoids missing short clicks in the 1-Hz log. */
    if (!s_have_ps2_raw || rx[1] != s_last_ps2_raw[1] ||
        rx[3] != s_last_ps2_raw[3] || rx[4] != s_last_ps2_raw[4] ||
        l2 != s_ps2.l2 || r2 != s_ps2.r2) {
        ESP_LOGI(TAG, "PS2_EDGE mode=%02X digital=%04X L2=%u R2=%u (%s)",
                 rx[1], digital, l2, r2,
                 rx[1] == 0x79 ? "digital+pressure" : "digital-only");
        memcpy(s_last_ps2_raw, rx, 9);
        s_have_ps2_raw = true;
    }
    s_ps2.pressed = digital;
    s_ps2.mode = rx[1];
    s_ps2.l2 = l2;
    s_ps2.r2 = r2;
    /* PS2 standard poll positions: right X/Y at 5/6, left X/Y at 7/8. */
    s_ps2.rx = rx[5];
    s_ps2.ry = rx[6];
    s_ps2.lx = rx[7];
    s_ps2.ly = rx[8];
    s_ps2.last_good_us = esp_timer_get_time();
    ++s_ps2.good_frames;
    return true;
}

static inline bool ps2_down(uint16_t ps2_mask, unsigned ps2_bit)
{
    return ((ps2_mask >> ps2_bit) & 1U) != 0;
}

static uint8_t ps2_hat(uint16_t pressed)
{
    bool u = ps2_down(pressed, 4), r = ps2_down(pressed, 5);
    bool d = ps2_down(pressed, 6), l = ps2_down(pressed, 7);
    if ((u && d) || (l && r)) return 8;
    if (u) return r ? 1 : (l ? 7 : 0);
    if (d) return r ? 3 : (l ? 5 : 4);
    if (r) return 2;
    if (l) return 6;
    return 8;
}

static uint8_t axis_deadzone(uint8_t value)
{
    if (abs((int)value - (int)AXIS_CENTER) <= AXIS_DEADZONE) return AXIS_CENTER;
    return value;
}

static void build_hid_payload(hid_payload_t *out)
{
    *out = (hid_payload_t){.buttons = 0, .hat = 8,
                           .x = 128, .y = 128, .z = 128, .rz = 128,
                           .brake = 0, .accelerator = 0};
    const int64_t age_us = esp_timer_get_time() - s_ps2.last_good_us;
    if (!s_ps2.last_good_us || age_us >= (int64_t)PS2_STALE_MS * 1000) return;

    /* Android-standard HID Button usages, 1-based:
     * 1 Cross(A), 2 Circle(B), 4 Square(X), 5 Triangle(Y),
     * 7 L1, 8 R1, 9 L2, 10 R2, 11 Select, 12 Start,
     * 14 L3, 15 R3. 13 (Mode/Home) is not emitted by normal PS2 frames.
     */
    static const int8_t ps2_for_usage[16] = {
        14, 13, -1, 15, 12, -1, 10, 11,
        8, 9, 0, 3, -1, 1, 2, -1
    };
    for (unsigned i = 0; i < 16; ++i) {
        bool down = false;
        if (i == 8) down = s_ps2.l2 > 0;
        else if (i == 9) down = s_ps2.r2 > 0;
        else if (ps2_for_usage[i] >= 0) down = ps2_down(s_ps2.pressed, ps2_for_usage[i]);
        if (down) out->buttons |= (1U << i);
    }
    out->hat = ps2_hat(s_ps2.pressed);
    out->x = axis_deadzone(s_ps2.lx);
    out->y = axis_deadzone(s_ps2.ly);
    out->z = axis_deadzone(s_ps2.rx);
    out->rz = axis_deadzone(s_ps2.ry);
    out->brake = s_ps2.l2;
    out->accelerator = s_ps2.r2;
}

static void ble_event_cb(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    (void)arg; (void)base; (void)data;
    switch ((esp_hidd_event_t)event_id) {
    case ESP_HIDD_START_EVENT:
        ESP_LOGI(TAG, "BLE HID ready; advertising '%s'", DEVICE_NAME);
        ESP_ERROR_CHECK(esp_hid_ble_gap_adv_start());
        break;
    case ESP_HIDD_CONNECT_EVENT:
        atomic_store_explicit(&s_ble_connected, true, memory_order_relaxed);
        ESP_LOGI(TAG, "BLE connected");
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        atomic_store_explicit(&s_ble_connected, false, memory_order_relaxed);
        ESP_LOGI(TAG, "BLE disconnected; restart advertising");
        esp_hid_ble_gap_adv_start();
        break;
    default:
        break;
    }
}

/* The vendor GAP helper expects this hook after pairing; input task is persistent. */
void ble_hid_task_start_up(void) { }
void ble_store_config_init(void);

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void controller_task(void *arg)
{
    (void)arg;
    ps2_gpio_init();
    ps2_configure();
    int64_t last_config_us = esp_timer_get_time();
    int64_t last_log_us = 0;
    int64_t last_send_us = 0;
    hid_payload_t previous = {0};
    bool previous_valid = false;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        const int64_t now_us = esp_timer_get_time();
        if (!ps2_poll() && now_us - last_config_us > (int64_t)PS2_RECONFIG_MS * 1000) {
            ESP_LOGW(TAG, "PS2 invalid: retry analog-mode configuration");
            ps2_configure();
            last_config_us = esp_timer_get_time();
        }
        hid_payload_t report;
        build_hid_payload(&report);
        const bool ble_connected = atomic_load_explicit(&s_ble_connected, memory_order_relaxed);
        status_led_tick(ble_connected, now_us);
        if (ble_connected) {
            if (!previous_valid || memcmp(&report, &previous, sizeof(report)) ||
                now_us - last_send_us >= 500000) {
                esp_err_t err = esp_hidd_dev_input_set(s_hid, 0, HID_REPORT_ID,
                                                      (uint8_t *)&report, sizeof(report));
                if (err == ESP_OK) {
                    previous = report;
                    previous_valid = true;
                    last_send_us = now_us;
                }
            }
        } else {
            previous_valid = false;
        }

        if (now_us - last_log_us >= 1000000) {
            const bool fresh = s_ps2.last_good_us &&
                (now_us - s_ps2.last_good_us < (int64_t)PS2_STALE_MS * 1000);
            ESP_LOGI(TAG, "PS2=%d BLE=%d good=%" PRIu32 " bad=%" PRIu32
                     " mode=%02X btn=%04X hid=%04X hat=%u axes=%u,%u,%u,%u L2=%u R2=%u",
                     fresh, ble_connected, s_ps2.good_frames, s_ps2.bad_frames,
                     s_ps2.mode, s_ps2.pressed, report.buttons, report.hat, report.x, report.y,
                     report.z, report.rz, report.brake, report.accelerator);
            last_log_us = now_us;
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(PS2_POLL_MS));
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    status_led_init();
    ESP_ERROR_CHECK(esp_hid_gap_init(HIDD_BLE_MODE));
    ESP_ERROR_CHECK(esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_GAMEPAD, DEVICE_NAME));
    ESP_ERROR_CHECK(esp_hidd_dev_init(&s_hid_config, ESP_HID_TRANSPORT_BLE,
                                     ble_event_cb, &s_hid));
    ble_store_config_init();
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ESP_ERROR_CHECK(esp_nimble_enable(nimble_host_task));
    BaseType_t ok = xTaskCreate(controller_task, "ps2_controller", 4096,
                                NULL, 5, NULL);
    if (ok != pdPASS) ESP_LOGE(TAG, "Failed to create controller task");
}
