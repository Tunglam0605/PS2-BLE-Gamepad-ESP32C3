#pragma once
#include <stdbool.h>
#include <stdint.h>

/*
 * ESP32-C3 SuperMini: the blue onboard status LED is GPIO8, active LOW.
 * GPIO8 is a boot strapping pin: firmware must not actively drive it LOW
 * until after the boot process has finished.
 */
void status_led_init(void);

/* Call regularly from the controller loop (20 ms cadence).
 * disconnected: 500 ms ON / 500 ms OFF; connected: solid ON.
 * This API performs no blocking waits and does not modify PS2 pins.
 */
void status_led_tick(bool ble_connected, int64_t now_us);
