// Matrix Scan for NM-CYD-C5 (ESP32-C5, ST7789 320x240)
// Passive display of nearby WiFi networks (2.4 + 5 GHz) and BLE devices.
#include <WiFi.h>
#include <BLEDevice.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#define INVERT_DISPLAY false   // set true if the background is white
#define ROTATION 1             // set 3 if the picture is upside down

const int PIN_SCK = 6, PIN_MISO = 2, PIN_MOSI = 7;
const int PIN_CS = 23, PIN_DC = 24, PIN_BL = 25;
const int PIN_TOUCH_CS = 1, PIN_SD_CS = 10;

const uint32_t REFRESH_MS = 60000;
const int BLE_SECONDS = 8;
const int MAX_ITEMS = 200;
const int W = 320, ROW = 16, CW = 12;
const int LANES = 14, TRAIL = 9;

Adafruit_ST7789 tft(&SPI, PIN_CS, PIN_DC, -1);
GFXcanvas16 canvas(W, ROW);

struct Item { char text[40]; bool ble; };
Item items[MAX_ITEMS], fresh[MAX_ITEMS];
int itemCount = 0, nextItem = 0, wifiCount = 0, bleCount = 0;
volatile uint32_t cycleStart = 0;
volatile bool scanning = true;
SemaphoreHandle_t lock;

struct Lane { float x, speed; Item item; bool active; };
Lane lanes[LANES];

void addItem(int &n, const String &s, bool ble) {
  if (n >= MAX_ITEMS) return;
  Item &it = fresh[n++];
  it.ble = ble;
  size_t len = min((size_t)s.length(), sizeof(it.text) - 1);
  for (size_t i = 0; i < len; i++) {
    char c = s[i];
    it.text[i] = (c >= 32 && c < 127) ? c : '?';
  }
  it.text[len] = 0;
}

// Publish what we have so far, so names appear before the whole scan ends
void publish(int n, int w, int b) {
  xSemaphoreTake(lock, portMAX_DELAY);
  memcpy(items, fresh, n * sizeof(Item));
  itemCount = n;
  wifiCount = w;
  bleCount = b;
  if (nextItem >= n) nextItem = 0;
  xSemaphoreGive(lock);
}

void scanTask(void *) {
  BLEScan *ble = BLEDevice::getScan();
  ble->setActiveScan(true);   // asks devices for their names
  ble->setInterval(100);
  ble->setWindow(90);

  for (;;) {
    cycleStart = millis();
    scanning = true;
    int n = 0;

    int found = WiFi.scanNetworks(false, true);   // blocking, include hidden
    int w = found > 0 ? found : 0;
    for (int i = 0; i < w; i++) {
      String name = WiFi.SSID(i);
      if (name.length() == 0) name = "<hidden> " + WiFi.BSSIDstr(i);
      addItem(n, name, false);
    }
    WiFi.scanDelete();
    publish(n, w, bleCount);

    BLEScanResults *res = ble->start(BLE_SECONDS, false);
    int b = res ? res->getCount() : 0;
    for (int i = 0; i < b; i++) {
      BLEAdvertisedDevice d = res->getDevice(i);
      String name = d.haveName() ? String(d.getName().c_str()) : String();
      if (name.length() == 0) name = "BLE " + String(d.getAddress().toString().c_str());
      addItem(n, name, true);
    }
    ble->clearResults();
    publish(n, w, b);
    scanning = false;

    while (millis() - cycleStart < REFRESH_MS) delay(100);
  }
}

uint16_t shade(bool ble, int level) {   // level 0..255
  return tft.color565(0, level, ble ? level * 3 / 4 : 0);
}

void respawn(Lane &l) {
  l.active = false;
  xSemaphoreTake(lock, portMAX_DELAY);
  if (itemCount > 0) {
    l.item = items[nextItem];
    nextItem = (nextItem + 1) % itemCount;
    l.active = true;
  }
  xSemaphoreGive(lock);
  l.x = W + random(0, 200);
  l.speed = random(20, 45) / 10.0f;
}

char glyph() { return (char)random(33, 127); }

void drawLane(int row) {
  Lane &l = lanes[row];
  canvas.fillScreen(0);

  // faint background noise
  if (random(3) == 0) {
    uint16_t c = shade(false, 50);
    canvas.drawChar(random(W / CW) * CW, 0, glyph(), c, c, 2);
  }

  if (!l.active) respawn(l);
  if (l.active) {
    int x = (int)l.x;
    int len = strlen(l.item.text);
    for (int i = 0; i < len; i++) {
      int cx = x + i * CW;
      if (cx <= -CW || cx >= W) continue;
      uint16_t c = (i == 0) ? ST77XX_WHITE : shade(l.item.ble, 255);
      canvas.drawChar(cx, 0, l.item.text[i], c, c, 2);
    }
    for (int i = 0; i < TRAIL; i++) {    // fading random glyphs behind
      int cx = x + (len + i) * CW;
      if (cx <= -CW || cx >= W) continue;
      uint16_t c = shade(l.item.ble, 180 - i * 18);
      canvas.drawChar(cx, 0, glyph(), c, c, 2);
    }
    l.x -= l.speed;
    if (l.x + (len + TRAIL) * CW < 0) respawn(l);
  }
  tft.drawRGBBitmap(0, row * ROW, canvas.getBuffer(), W, ROW);
}

void drawStatus() {
  char s[54];
  uint32_t passed = millis() - cycleStart;
  int left = passed < REFRESH_MS ? (REFRESH_MS - passed) / 1000 : 0;
  if (scanning) snprintf(s, sizeof(s), "WiFi:%d  BLE:%d  scanning...", wifiCount, bleCount);
  else snprintf(s, sizeof(s), "WiFi:%d  BLE:%d  next scan %ds", wifiCount, bleCount, left);
  canvas.fillScreen(0);
  canvas.setTextSize(1);
  canvas.setTextColor(ST77XX_WHITE);
  canvas.setCursor(4, 4);
  canvas.print(s);
  tft.drawRGBBitmap(0, LANES * ROW, canvas.getBuffer(), W, ROW);
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_TOUCH_CS, OUTPUT); digitalWrite(PIN_TOUCH_CS, HIGH);
  pinMode(PIN_SD_CS, OUTPUT);    digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_BL, OUTPUT);       digitalWrite(PIN_BL, HIGH);

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, -1);
  tft.init(240, 320);
  tft.setSPISpeed(40000000);
  tft.setRotation(ROTATION);
  tft.invertDisplay(INVERT_DISPLAY);
  tft.fillScreen(0);
  canvas.setTextWrap(false);
  randomSeed(esp_random());

  WiFi.mode(WIFI_STA);
  WiFi.setBandMode(WIFI_BAND_MODE_AUTO);
  WiFi.disconnect();
  BLEDevice::init("");

  lock = xSemaphoreCreateMutex();
  xTaskCreate(scanTask, "scan", 8192, nullptr, 1, nullptr);
}

void loop() {
  for (int i = 0; i < LANES; i++) drawLane(i);
  drawStatus();
  delay(5);
}
