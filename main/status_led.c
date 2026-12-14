#include "status_led.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"

/* ESP32-C3 SuperMini, blue LED, GPIO8 (active LOW).
 * On ESP32-C3 DevKitM-1 GPIO8 may instead drive an addressable RGB LED.
 * In that case use an LED-strip/RMT driver rather than gpio_set_level().
 */
#define STATUS_LED_GPIO GPIO_NUM_8
#define STATUS_LED_ACTIVE_LEVEL 0
#define STATUS_LED_OFF_LEVEL 1
#define STATUS_LED_HALF_PERIOD_US 500000LL

static bool s_output_on;

static void drive_led(bool on)
{
    if (s_output_on == on) {
        return; /* Avoid redundant writes on the 50-Hz controller path. */
    }
    s_output_on = on;
    ESP_ERROR_CHECK(gpio_set_level(
        STATUS_LED_GPIO, on ? STATUS_LED_ACTIVE_LEVEL : STATUS_LED_OFF_LEVEL));
}

void status_led_init(void)
{
    /* Preload OFF (HIGH) before enabling GPIO8 output. */
    ESP_ERROR_CHECK(gpio_set_level(STATUS_LED_GPIO, STATUS_LED_OFF_LEVEL));
    gpio_config_t config = {
        .pin_bit_mask = (1ULL << STATUS_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&config));
    s_output_on = false;
    ESP_LOGI("STATUS_LED", "GPIO8 active-low; WAIT blink 1Hz; BLE connected solid ON");
}

void status_led_tick(bool ble_connected, int64_t now_us)
{
    /* Nonblocking LED pattern; consumes no task and no delay.
     * Phasing is uptime based so it automatically re-enters blinking
     * when the BLE link disconnects.
     */
    const bool want_on = ble_connected ||
        ((now_us / STATUS_LED_HALF_PERIOD_US) % 2 == 0);
    drive_led(want_on);
}
