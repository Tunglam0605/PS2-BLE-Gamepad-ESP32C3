// C3 v11: driver PS2/nRF cu 20ms; chi them loc y dinh joystick. Khong TungLam/RTOS task.
#include <Arduino.h>
#include <SPI.h>
#include <RF24.h>
#include <stddef.h>
#include <esp_random.h>
#if !defined(CONFIG_IDF_TARGET_ESP32C3)
#error Select ESP32C3 Dev Module
#endif

// Identical wire format on ESP32-C3 and AVR Mega (22 bytes, little endian).
static const uint16_t PACKET_MAGIC = 0xA65C;
static const uint8_t PACKET_VERSION = 1;
static const uint8_t FLAG_PS2_VALID = 1;
static const uint8_t RADIO_CHANNEL = 76;
static const uint8_t RADIO_ADDRESS[6] = "AV001";
static const uint8_t CENTER = 123;
static const uint16_t PS2_MAX_AGE_MS = 100;

struct __attribute__((packed)) ControlPacket {
  uint16_t magic;
  uint8_t version;
  uint8_t flags;
  uint32_t session;
  uint32_t sequence;
  uint16_t buttons;       // PS2 active LOW: 0 = pressed.
  uint8_t lx, ly, rx, ry;
  uint16_t ps2AgeMs;
  uint16_t checksum;
};
static_assert(sizeof(ControlPacket) == 22, "Packet layout mismatch");
static_assert(offsetof(ControlPacket, checksum) == 20, "CRC offset mismatch");

uint16_t packetCrc(const ControlPacket &p);
uint16_t packetCrc(const ControlPacket &p) {
  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&p);
  uint16_t crc = 0xFFFF;
  for (uint8_t i = 0; i < offsetof(ControlPacket, checksum); ++i) {
    crc ^= uint16_t(bytes[i]) << 8;
    for (uint8_t bit = 0; bit < 8; ++bit)
      crc = (crc & 0x8000) ? uint16_t((crc << 1) ^ 0x1021) : uint16_t(crc << 1);
  }
  return crc;
}

// PS2 wires: DAT4 CMD5 CS6 CLK7. nRF24: CE0 CSN20 SCK3 MOSI10 MISO1.
static const uint8_t PS2_DAT = 4, PS2_CMD = 5, PS2_CS = 6, PS2_CLK = 7;
static const uint8_t RF_CE = 0, RF_CSN = 20, RF_SCK = 3, RF_MOSI = 10, RF_MISO = 1;
static const uint32_t PS2_POLL_MS = 20, SEND_MS = 20;
static const rf24_pa_dbm_e RADIO_POWER = RF24_PA_LOW;
RF24 radio(RF_CE, RF_CSN, 4000000);

uint8_t raw[9] = {};
uint16_t buttons = 0xFFFF;
uint8_t lx = CENTER, ly = CENTER, rx = CENTER, ry = CENTER;
bool haveGoodPS2 = false, radioReady = false;
uint32_t lastGoodPS2 = 0, lastPoll = 0, lastSend = 0;
uint32_t lastConfig = 0, configDue = 0, lastRadioTry = 0, lastRadioCheck = 0;
uint32_t lastLog = 0, session = 0, sequence = 0;
uint32_t goodPS2 = 0, badPS2 = 0, sent = 0, ackOK = 0;
uint8_t configStep = 1;

// Loc nhe viet rieng: tra tam dung ngay, huong moi can 2 mau xac nhan.
// 0=dung, 1=tien, 2=lui, 3=trai, 4=phai, 5=tien phai, 6=tien trai, 7=lui phai, 8=lui trai.
struct JoyIntent {
  uint8_t xh[3]={128,128,128},yh[3]={128,128,128};
  uint8_t pos=0,samples=0,output=0,pending=0,hits=0;
  static int middle(uint8_t a,uint8_t b,uint8_t c){
    int low=a,high=a;
    if(b<low)low=b;
    if(c<low)low=c;
    if(b>high)high=b;
    if(c>high)high=c;
    return int(a)+b+c-low-high;
  }
  void clear(){pos=samples=output=pending=hits=0;}
  void feed(uint8_t rawX,uint8_t rawY,bool diagonal=false){
    int x=int(rawX)-128,y=int(rawY)-128;
    if(abs(x)<=25&&abs(y)<=25){clear();return;}
    xh[pos]=rawX;yh[pos]=rawY;pos=(pos+1)%3;
    if(samples<3)samples++;
    if(samples==3){x=middle(xh[0],xh[1],xh[2])-128;y=middle(yh[0],yh[1],yh[2])-128;}
    bool keep=(output==1&&y<=-25&&abs(x)<=45)||
              (output==2&&y>=25&&abs(x)<=45)||
              (output==3&&x<=-25&&abs(y)<=45)||
              (output==4&&x>=25&&abs(y)<=45)||
              (diagonal&&output==5&&x>=25&&y<=-25)||
              (diagonal&&output==6&&x<=-25&&y<=-25)||
              (diagonal&&output==7&&x>=25&&y>=25)||
              (diagonal&&output==8&&x<=-25&&y>=25);
    if(keep){pending=output;hits=0;return;}
    uint8_t wanted=0;
    if(diagonal&&x>=35&&y<=-35)wanted=5;
    else if(diagonal&&x<=-35&&y<=-35)wanted=6;
    else if(diagonal&&x>=35&&y>=35)wanted=7;
    else if(diagonal&&x<=-35&&y>=35)wanted=8;
    else if(y<=-35&&abs(x)<=35)wanted=1;
    else if(y>=35&&abs(x)<=35)wanted=2;
    else if(x<=-35&&abs(y)<=35)wanted=3;
    else if(x>=35&&abs(y)<=35)wanted=4;
    if(!wanted){output=pending=hits=0;return;}
    if(wanted==output){pending=wanted;hits=0;return;}
    if(wanted!=pending){pending=wanted;hits=1;}
    else if(hits<2)hits++;
    output=hits>=2?wanted:0;
  }
};
JoyIntent leftIntent,rightIntent;
uint8_t txLX=CENTER,txLY=CENTER,txRX=CENTER,txRY=CENTER;
void updateJoy(){
  leftIntent.feed(lx,ly,true);rightIntent.feed(rx,ry);
  txLX=txLY=txRX=txRY=CENTER;
  switch(leftIntent.output){
    case 1:txLY=0;break;
    case 2:txLY=255;break;
    case 3:txLX=0;break;
    case 4:txLX=255;break;
    case 5:txLX=255;txLY=0;break;
    case 6:txLX=0;txLY=0;break;
    case 7:txLX=255;txLY=255;break;
    case 8:txLX=0;txLY=255;break;
  }
  if(rightIntent.output==3)txRX=0;
  else if(rightIntent.output==4)txRX=255;
}


uint8_t transferPS2(uint8_t out) {
  uint8_t in = 0;
  for (uint8_t bit = 0; bit < 8; ++bit) {
    digitalWrite(PS2_CMD, (out & (1U << bit)) ? HIGH : LOW);
    delayMicroseconds(3);
    digitalWrite(PS2_CLK, LOW);
    delayMicroseconds(15);
    if (digitalRead(PS2_DAT)) in |= 1U << bit;
    digitalWrite(PS2_CLK, HIGH);
    delayMicroseconds(15);
  }
  digitalWrite(PS2_CMD, HIGH);
  delayMicroseconds(60);
  return in;
}

void exchangePS2(const uint8_t *out, uint8_t *in) {
  digitalWrite(PS2_CLK, HIGH);
  digitalWrite(PS2_CMD, HIGH);
  digitalWrite(PS2_CS, HIGH);
  delayMicroseconds(100);
  digitalWrite(PS2_CS, LOW);
  delayMicroseconds(100);
  for (uint8_t i = 0; i < 9; ++i) in[i] = transferPS2(out[i]);
  digitalWrite(PS2_CS, HIGH);
  digitalWrite(PS2_CLK, HIGH);
  digitalWrite(PS2_CMD, HIGH);
  delayMicroseconds(200);
}

bool ps2Fresh(uint32_t now) {
  return haveGoodPS2 && configStep == 0 && uint32_t(now - lastGoodPS2) < PS2_MAX_AGE_MS;
}

void ps2Service() {
  uint32_t now = millis();
  if (configStep) {
    if (int32_t(now - configDue) < 0) return;
    static const uint8_t commands[3][9] = {
      {1, 0x43, 0, 1, 0, 0, 0, 0, 0},
      {1, 0x44, 0, 1, 3, 0, 0, 0, 0},
      {1, 0x43, 0, 0, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A}
    };
    leftIntent.clear();rightIntent.clear();
    txLX=txLY=txRX=txRY=CENTER;
    uint8_t dummy[9];
    exchangePS2(commands[configStep - 1], dummy);
    if (++configStep == 4) {
      configStep = 0;
      lastPoll = millis();
    }
    configDue = millis() + 20;
    return;
  }
  if (uint32_t(now - lastPoll) >= PS2_POLL_MS) {
    lastPoll = now;
    static const uint8_t poll[9] = {1, 0x42, 0, 0, 0, 0, 0, 0, 0};
    exchangePS2(poll, raw);
    if (raw[2] == 0x5A && (raw[1] == 0x73 || raw[1] == 0x79)) {
      ++goodPS2;
      haveGoodPS2 = true;
      lastGoodPS2 = millis();
      const uint16_t newButtons = uint16_t(raw[3]) | (uint16_t(raw[4]) << 8);
      if (newButtons != buttons && Serial && Serial.availableForWrite() >= 16)
        Serial.printf("BTN=%04X\n", newButtons);
      buttons = newButtons;
      rx = raw[5]; ry = raw[6]; lx = raw[7]; ly = raw[8];
      updateJoy();
    } else ++badPS2;
  }
  now = millis();
  if (!ps2Fresh(now) && uint32_t(now - lastConfig) >= 1000) {
    lastConfig = now;
    configStep = 1;
    configDue = now;
  }
}

bool startRadio() {
  // begin(&SPI) preserves this custom ESP32-C3 pin assignment.
  SPI.begin(RF_SCK, RF_MISO, RF_MOSI, RF_CSN);
  if (!radio.begin(&SPI)) return false;
  radio.setAddressWidth(5);
  radio.setChannel(RADIO_CHANNEL);
  if (!radio.setDataRate(RF24_250KBPS)) return false; // Requires nRF24L01+.
  radio.setPALevel(RADIO_POWER);
  radio.setCRCLength(RF24_CRC_16);
  radio.setAutoAck(true);
  radio.setRetries(2, 5); // 750 us spacing, 5 retries; no old-command backlog.
  radio.disableDynamicPayloads();
  radio.setPayloadSize(sizeof(ControlPacket));
  radio.openWritingPipe(RADIO_ADDRESS);
  radio.stopListening();
  radio.flush_tx();
  radio.flush_rx();
  return true;
}

void radioService() {
  uint32_t now = millis();
  if (!radioReady) {
    if (uint32_t(now - lastRadioTry) < 1000) return;
    lastRadioTry = now;
    radioReady = startRadio();
    return;
  }
  if (uint32_t(now - lastRadioCheck) >= 2000) {
    lastRadioCheck = now;
    if (!radio.isChipConnected() || radio.getChannel() != RADIO_CHANNEL ||
        radio.getDataRate() != RF24_250KBPS || radio.getPayloadSize() != sizeof(ControlPacket)) {
      radioReady = false;
      return;
    }
  }
  if (uint32_t(now - lastSend) < SEND_MS) return;
  lastSend = now;
  ControlPacket p = {};
  p.magic = PACKET_MAGIC;
  p.version = PACKET_VERSION;
  p.session = session;
  p.sequence = ++sequence;
  const bool valid = ps2Fresh(now);
  p.flags = valid ? FLAG_PS2_VALID : 0;
  p.buttons = valid ? buttons : 0xFFFF;
  p.lx = valid ? txLX : CENTER; p.ly = valid ? txLY : CENTER;
  p.rx = valid ? txRX : CENTER; p.ry = valid ? txRY : CENTER;
  uint32_t age = haveGoodPS2 ? now - lastGoodPS2 : 65535UL;
  p.ps2AgeMs = age > 65535UL ? 65535U : uint16_t(age);
  p.checksum = packetCrc(p);
  ++sent;
  if (radio.write(&p, sizeof(p))) ++ackOK;
  // write() handles TX failure; never queue old joystick states for later.
}

void logService() {
  if (uint32_t(millis() - lastLog) < 500) return;
  lastLog = millis();
  // Native USB must not hold up control when the PC is disconnected.
  if (!Serial || Serial.availableForWrite() < 64) return;
  Serial.printf("PS2=%u RF=%u J=%u,%u,%u,%u B=%04X\n",
                ps2Fresh(millis()), radioReady, lx, ly, rx, ry, buttons);
  if (Serial.availableForWrite() >= 64)
    Serial.printf("ACK=%lu/%lu GOOD=%lu BAD=%lu\n",
      (unsigned long)ackOK, (unsigned long)sent,
      (unsigned long)goodPS2, (unsigned long)badPS2);
}

void setup() {
  Serial.begin(115200);
  pinMode(PS2_CMD, OUTPUT); pinMode(PS2_CS, OUTPUT);
  pinMode(PS2_CLK, OUTPUT); pinMode(PS2_DAT, INPUT);
  digitalWrite(PS2_CMD, HIGH); digitalWrite(PS2_CS, HIGH);
  digitalWrite(PS2_CLK, HIGH);
  pinMode(RF_CE, OUTPUT); digitalWrite(RF_CE, LOW);
  pinMode(RF_CSN, OUTPUT); digitalWrite(RF_CSN, HIGH);
  session = esp_random();
  if (session == 0) session = 1;
  configDue = millis();
  radioReady = startRadio();
  lastRadioTry = millis();
}

void loop() {
  ps2Service();
  radioService();
  logService();
  delay(1); // ESP32 scheduler yield; no FreeRTOS task/header dependencies.
}
