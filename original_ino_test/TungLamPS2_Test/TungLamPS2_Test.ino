#include <Arduino.h>
#include <TungLam_PS2.h>

// ESP32-C3 SuperMini: CLK=GPIO7 CMD=GPIO5 ATT=GPIO6 DAT=GPIO4.
static TungLamPS2 pad;
static uint16_t previousRaw = 0xFFFF;
static uint32_t previousLog = 0;

void setup() {
  Serial.begin(115200);
  delay(100);
  const bool ok = pad.beginBitBang(7, 5, 6, 4);
  pad.setPollRate(PS2PollRate::Hz50);
  Serial.printf("DRIVER=TungLam_PS2 BITBANG INIT=%d\n", ok);
}

void loop() {
  pad.update();
  const bool connected = pad.connected();
  const uint16_t raw = connected ? static_cast<uint16_t>(~pad.buttons()) : 0xFFFF;

  if (raw != previousRaw && Serial.availableForWrite() >= 20) {
    Serial.printf("BTN=%04X\n", raw);
    previousRaw = raw;
  }

  const uint32_t now = millis();
  if (now - previousLog >= 150 && Serial.availableForWrite() >= 78) {
    previousLog = now;
    Serial.printf("PS2=%u RF=0 J=128,128,128,128 B=%04X\n", connected, raw);
    Serial.printf("ACK=0/0 GOOD=%lu BAD=%lu\n",
                  static_cast<unsigned long>(pad.packetCount()),
                  static_cast<unsigned long>(pad.errorCount()));
  }
  delay(1);
}
