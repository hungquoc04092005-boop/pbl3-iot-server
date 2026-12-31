/*
  THEO DOI BENH NHAN - ESP32 (VIP PRO HOSPITAL EDITION + MULTI-WIFI PORTAL V3)
  MAX30102 (nhip tim, SpO2) + DS18B20 (nhiet do co the) + DHT11 (phong)
  + OLED SH1106 + CANH BAO GIONG NOI (MAX98357A)
  + GUI DU LIEU LEN WEB (HTTP POST 3s/lan, khong dung Firebase)

  TINH NANG TRONG BAN FULL V3:
    1) Giao dien web cau hinh Wi-Fi tren dien thoai (192.168.4.1) hien dai, co nut
       an/hien mat khau, hien cuong do song Wi-Fi & danh sach mang da luu.
    2) Ten Wi-Fi phat ra cua ESP32: GIAMSATSUCKHOE (Mat khau: 12345678).
    3) Can chinh icon trai tim tren OLED (x=4) de khong bi vien vo che mat goc.
    4) Tat hoan toan bao dong (den, coi, giong noi, canh bao web) doi voi nhiet do phong & do am
       (tranh bao gia do cam bien DHT11 dat trong hop kin) + bu sai so nhiet/am trong hop.
    5) Tang toc do doc & chot ket qua tat ca cam bien (MAX30102, DS18B20, DHT11).
    6) Lenh Serial Monitor (115200):
       - Go 'clear' -> xoa SACH tat ca Wi-Fi da luu (ke ca Wi-Fi mac dinh) & mo ngay AP cai dat.
       - Go 'wifi:TenWifi,MatKhau' -> luu va ket noi ngay Wi-Fi moi.
       - Go 't' -> test 2 den LED trong 5 giay.
*/

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <DHT.h>

// Audio PHAI include SAU CUNG
#include "Audio_nopsram.h"       // ESP32-audioI2S (ban khong PSRAM)

// ===================== CAU HINH WIFI / WEB =====================
// Wi-Fi mac dinh ban dau (se tu dong luu vao bo nho may neu chua bi xoa bang lenh 'clear')
const char* DEFAULT_SSID = "Anhfu";
const char* DEFAULT_PASS = "106230160";

// Thong tin Wi-Fi do ESP32 phat ra khi can cai dat mang moi
#define AP_NAME              "GIAMSATSUCKHOE"
#define AP_PASS              "12345678"    // >= 8 ky tu
#define PIN_RESET_WIFI       0             // Nut BOOT tren ESP32: giu 3 giay de mo cai dat Wi-Fi
#define MAX_SAVED_WIFI       5             // Nho toi da 5 mang Wi-Fi khac nhau
#define PORTAL_TIMEOUT_MS    180000UL      // Sau 3 phut chua cai thi quay lai thu ket noi mang cu

#define HTTP_SERVER_URL "https://pbl3-iot-server.onrender.com/api/sensor-data"
// #undef  HTTP_SERVER_URL
// #define HTTP_SERVER_URL "http://192.168.x.x:3000/api/sensor-data"

#define GROUP_NAME "Nhom 6"
#define TOPIC_NAME "He thong giam sat suc khoe tu xa cho nguoi gia/benh nhan"

const uint32_t HTTP_INTERVAL     = 8000;   // 8s/lan gui du lieu len web
const uint32_t MIN_FREE_BLOCK    = 20000;  // heap trong lien tuc toi thieu de mo TLS

// ===================== CHAN KET NOI =====================
#define SDA_PIN    21
#define SCL_PIN    22
#define I2S_BCLK   26
#define I2S_LRC    25
#define I2S_DOUT   27
#define PIN_DS      4
#define PIN_DHT    15
#define PIN_LED     2
#define PIN_LED_NGUONG 19
#define PIN_BUZZER 32
#define LED_BLINK_MS 300

#define OLED_ADDR     0x3C
#define MAX30102_ADDR 0x57
#define I2C_CLOCK     400000

// ===================== NGUONG CANH BAO =====================
// 0 = Tat bao dong nhiet do phong & do am (vi DHT11 nam trong hop kin de sai so)
// 1 = Bat bao dong nhiet do phong & do am
#define CANH_BAO_MOI_TRUONG 0

// Bu sai so cho DHT11 khi dat ben trong hop kin
#define DHT_TEMP_OFFSET     -1.5f
#define DHT_HUM_OFFSET      -8.0f

const int   NGUONG_HR_THAP           = 60;     // lan/phut
const int   NGUONG_HR_CAO            = 120;
const int   NGUONG_SPO2_THAP         = 92;     // %
const float NGUONG_NHIET_CO_THE_THAP = 35.5f;  // do C (nach: duoi 35.5 la thap)
const float NGUONG_NHIET_CO_THE_CAO  = 37.5f;  // do C
const float NGUONG_NHIET_PHONG       = 32.0f;  // do C (chi dung neu CANH_BAO_MOI_TRUONG = 1)
const float NGUONG_NHIET_PHONG_THAP  = 20.0f;  // do C
const float NGUONG_DO_AM_THAP        = 30.0f;  // %
const float NGUONG_DO_AM_CAO         = 80.0f;  // %
#define N_CHI_SO 5                             // 0=SpO2, 1=HR, 2=Body, 3=RoomTemp(tat), 4=Hum(tat)

const uint8_t  GIAY_VUOT[N_CHI_SO] = {6, 4, 4, 10, 10};
const uint32_t COOLDOWN_CHUNG  = 25000;
const uint32_t COOLDOWN_LOAI   = 120000;
const uint32_t CHO_ON_DINH     = 2500;
const uint32_t REPORT_EVERY_MS = 60000;
const uint32_t CHO_NHIET_THAP  = 45000;
// Chi doc loa SAU KHI DO XONG NHIET DO: nhiet do on dinh (thay doi < DELTA moi giay,
// lien tuc GIAY giay) va da len toi vung than nhiet, hoac da do qua CHO_NHIET_THAP.
const float   NHIET_ON_DINH_BIEN  = 0.30f;   // bien do dao dong cho phep trong cua so (do C)
const uint8_t NHIET_ON_DINH_GIAY  = 5;

// ===================== MAX30102 =====================
#define REG_INT_STATUS1  0x00
#define REG_INT_ENABLE1  0x02
#define REG_INT_ENABLE2  0x03
#define REG_FIFO_WR_PTR  0x04
#define REG_OVF_COUNTER  0x05
#define REG_FIFO_RD_PTR  0x06
#define REG_FIFO_DATA    0x07
#define REG_FIFO_CONFIG  0x08
#define REG_MODE_CONFIG  0x09
#define REG_SPO2_CONFIG  0x0A
#define REG_LED1_PA      0x0C
#define REG_LED2_PA      0x0D
#define REG_PART_ID      0xFF

#define LED_CURRENT      0x24
#define BEAT_IS_PEAK     1

// ===================== THONG SO XU LY TIN HIEU (TOI UU TOC DO DOC) =====================
#define DS_RES_BITS       10      // 10-bit (0.25C): doc nhanh gap doi (195ms thay vi 380ms)
#define DS_CONV_MS        ((DS_RES_BITS == 9) ? 100 : (DS_RES_BITS == 10) ? 195 : (DS_RES_BITS == 11) ? 380 : 760)
#define DS_OFFSET         1.5f
#define DS_EMA            0.55f
#define DS_JUMP           1.0f

// ---- BU TRE NHIET ----
#define DS_COMP_ON        1
#define DS_TAU_S          40.0f
#define DS_COMP_MAX       3.0f
#define DS_COMP_CEIL      36.8f
#define DS_COMP_FROM      28.0f
#define DS_RATE_WIN_MS    5000
#define DS_STEP_UP        1.0f
#define DS_STEP_DOWN      0.15f
#define DS_DEADBAND       0.30f   // dao dong nho hon muc nay thi giu nguyen so hien thi (chong nhay 36.x)
#define DS_RATE_MIN       0.01f
#define DS_RATE_MAX       0.25f

#define SAMPLE_MS         10      // 100 Hz
#define FINGER_THRESHOLD  50000
#define FINGER_ON_COUNT   10      // 0.1s nhan dien ngon tay ngay
#define FINGER_OFF_COUNT  25
#define SETTLE_SAMPLES    45      // 0.45s on dinh tin hieu dau
#define WARMUP_GAIN       6.0f

#define LP_ALPHA          0.32f
#define DC_ALPHA          0.015f
#define AMP_ALPHA         0.015f

#define BEAT_MIN_THR      100.0f
#define BEAT_THR_RATIO    0.78f
#define MIN_BEAT_MS       350
#define MAX_BEAT_MS       1500
#define VALLEY_TIMEOUT    60
#define OUTLIER_FRAC      0.30f
#define MIN_INTERVALS     2       // 2 khoang nhip (3 nhip tim) la hien so BPM ngay
#define HR_EMA            0.40f
#define NO_BEAT_TIMEOUT   400

Adafruit_SH1106G display(128, 64, &Wire, -1);
Audio audio;
OneWire oneWire(PIN_DS);
DallasTemperature ds(&oneWire);
DHT dht(PIN_DHT, DHT11);

WebServer portalServer(80);
DNSServer dnsServer;
Preferences prefs;

bool maxOK = false;
volatile bool apPortalMode = false;
volatile bool forcePortalReq = false;
uint32_t apStartedMs = 0;

// Danh sach mang Wi-Fi quet duoc quanh day de hien len trang web
#define MAX_SCAN_LIST 12
String scanSSIDs[MAX_SCAN_LIST];
int    scanRSSI[MAX_SCAN_LIST];
int    scanCount = 0;

// ---- Trang thai bo loc / phat hien nhip (chi sensorTask dung) ----
float irLP1 = 0, irLP2 = 0, redLP1 = 0, redLP2 = 0;
float irDC = 0, redDC = 0;
float irAmp = 0, redAmp = 0;
uint32_t sampleIdx = 0;
uint32_t lastBeatIdx = 0;
uint32_t lastBeatMs = 0;
uint32_t beatEvents = 0;
bool     haveLastBeat = false;
bool     tracking = false;
float    valleyVal = 0;
uint32_t valleyIdx = 0, trackStartIdx = 0;

uint32_t ivl[8];
uint8_t  ivlCount = 0, ivlPos = 0;
uint8_t  rejectStreak = 0;
float    hrSmooth = 0;
float    spo2Smooth = 0;
int      smoothPct = 0;

int  heartRate = 0;
int  spo2 = 0;
bool fingerOn = false;
uint32_t fingerSince = 0;
uint16_t onCnt = 0, offCnt = 0;
uint32_t samplesSinceFinger = 0;

float tBody = NAN, tRoom = NAN, hum = NAN;

// ---- Bo loc + bu tre nhiet DS18B20 ----
float    dsRaw[3];
uint8_t  dsRawN = 0;
float    dsFilt = NAN;
float    dsComp = 0;
uint32_t dsHt[32];
float    dsHv[32];
uint8_t  dsHn = 0, dsHp = 0;

// Chi so debug
volatile uint8_t dbgOvf = 0;
volatile float   dbgAmp = 0, dbgDC = 0;
volatile uint8_t dbgIvl = 0;

// ---------------- Du lieu dung chung giua cac core ----------------
struct SensorData {
  int   hr = 0;
  int   spo2 = 0;
  bool  finger = false;
  uint32_t fingerSince = 0;
  float tBody = NAN, tRoom = NAN, hum = NAN;
};
SensorData shared;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// Trang thai canh bao / dieu khien
volatile bool     alertActive = false;
volatile bool     overThreshold = false;
volatile uint8_t  ledMode = 0;           // 0 = auto, 1 = on, 2 = off
volatile bool     audioBusy = false;
volatile bool     netBusy = false;
volatile bool     wifiOk = false;
volatile uint32_t audioBusySince = 0;
volatile uint32_t netBusySince = 0;

uint32_t buzzerUntil = 0;

// =====================================================================
//  Bo loc + bu tre nhiet DS18B20
// =====================================================================
void dsReset() { dsFilt = NAN; dsComp = 0; dsHn = dsHp = 0; dsRawN = 0; }

void dsPush(uint32_t now, float v) {
  dsHt[dsHp] = now; dsHv[dsHp] = v;
  dsHp = (dsHp + 1) & 31;
  if (dsHn < 32) dsHn++;
}

float dsRate(uint32_t now) {
  if (dsHn < 4) return 0;
  uint8_t newest = (dsHp + 31) & 31;
  int oldest = -1;
  for (uint8_t k = 0; k < dsHn; k++) {
    uint8_t idx = (dsHp + 32 - dsHn + k) & 31;
    if (now - dsHt[idx] <= DS_RATE_WIN_MS) { oldest = idx; break; }
  }
  if (oldest < 0 || oldest == newest) return 0;
  uint32_t dt = dsHt[newest] - dsHt[oldest];
  if (dt < DS_RATE_WIN_MS / 2) return 0;
  return (dsHv[newest] - dsHv[oldest]) * 1000.0f / (float)dt;
}

// =====================================================================
//  MAX30102
// =====================================================================
bool maxWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MAX30102_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

uint8_t maxRead(uint8_t reg) {
  Wire.beginTransmission(MAX30102_ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom(MAX30102_ADDR, 1);
  return Wire.available() ? Wire.read() : 0;
}

bool initMAX30102() {
  if (!maxWrite(REG_MODE_CONFIG, 0x40)) return false;
  delay(100);
  maxRead(REG_INT_STATUS1);
  maxWrite(REG_INT_ENABLE1, 0x00);
  maxWrite(REG_INT_ENABLE2, 0x00);
  maxWrite(REG_FIFO_WR_PTR, 0x00);
  maxWrite(REG_OVF_COUNTER, 0x00);
  maxWrite(REG_FIFO_RD_PTR, 0x00);
  maxWrite(REG_FIFO_CONFIG, 0x00);
  maxWrite(REG_MODE_CONFIG, 0x03);
  maxWrite(REG_SPO2_CONFIG, 0x27);
  maxWrite(REG_LED1_PA, LED_CURRENT);
  maxWrite(REG_LED2_PA, LED_CURRENT);
  return true;
}

void resetSignal() {
  irLP1 = irLP2 = redLP1 = redLP2 = 0;
  irDC = redDC = irAmp = redAmp = 0;
  haveLastBeat = false;
  tracking = false;
  ivlCount = ivlPos = 0;
  rejectStreak = 0;
  hrSmooth = spo2Smooth = 0;
  heartRate = 0;
  spo2 = 0;
  samplesSinceFinger = 0;
  smoothPct = 0;
  lastBeatMs = 0;
}

uint32_t medianInterval() {
  if (ivlCount == 0) return 0;
  uint32_t t[8];
  for (uint8_t i = 0; i < ivlCount; i++) t[i] = ivl[i];
  for (uint8_t i = 1; i < ivlCount; i++) {
    uint32_t v = t[i]; int8_t j = i - 1;
    while (j >= 0 && t[j] > v) { t[j + 1] = t[j]; j--; }
    t[j + 1] = v;
  }
  return (ivlCount & 1) ? t[ivlCount / 2] : (t[ivlCount / 2 - 1] + t[ivlCount / 2]) / 2;
}

void pushInterval(uint32_t ms) {
  ivl[ivlPos] = ms;
  ivlPos = (ivlPos + 1) & 7;
  if (ivlCount < 8) ivlCount++;
}

void recomputeHR() {
  uint32_t med = medianInterval();
  if (med == 0) return;
  float bpm = 60000.0f / (float)med;
  hrSmooth = (hrSmooth == 0) ? bpm : hrSmooth * (1.0f - HR_EMA) + bpm * HR_EMA;
  heartRate = (ivlCount >= MIN_INTERVALS) ? (int)lroundf(hrSmooth) : 0;
}

void onBeat(uint32_t idx) {
  if (!haveLastBeat) {
    haveLastBeat = true;
    lastBeatIdx = idx;
    lastBeatMs = millis();
    beatEvents++;
    return;
  }
  uint32_t dt = (idx - lastBeatIdx) * SAMPLE_MS;

  if (dt < MIN_BEAT_MS) return;
  beatEvents++;
  lastBeatMs = millis();

  if (dt > MAX_BEAT_MS) {
    lastBeatIdx = idx;
    return;
  }

  uint32_t med = medianInterval();
  if (ivlCount >= 3 && med > 0) {
    float dev = fabsf((float)dt - (float)med) / (float)med;
    if (dev > OUTLIER_FRAC) {
      if (++rejectStreak >= 4) {
        ivlCount = ivlPos = 0;
        rejectStreak = 0;
        pushInterval(dt);
        recomputeHR();
      }
      lastBeatIdx = idx;
      return;
    }
  }
  rejectStreak = 0;
  pushInterval(dt);
  lastBeatIdx = idx;
  recomputeHR();
}

void processSample(uint32_t ir, uint32_t red) {
  if (ir < FINGER_THRESHOLD) {
    onCnt = 0;
    if (fingerOn && ++offCnt >= FINGER_OFF_COUNT) {
      fingerOn = false;
      fingerSince = 0;
      resetSignal();
    }
    return;
  }
  offCnt = 0;
  if (!fingerOn) {
    if (++onCnt < FINGER_ON_COUNT) return;
    fingerOn = true;
    fingerSince = millis();
    resetSignal();
    irLP1 = irLP2 = irDC = ir;
    redLP1 = redLP2 = redDC = red;
  }

  irLP1  += LP_ALPHA * (ir  - irLP1);
  irLP2  += LP_ALPHA * (irLP1  - irLP2);
  redLP1 += LP_ALPHA * (red - redLP1);
  redLP2 += LP_ALPHA * (redLP1 - redLP2);

  float wu = (samplesSinceFinger < SETTLE_SAMPLES) ? WARMUP_GAIN : 1.0f;
  irDC  += DC_ALPHA * wu * (irLP2  - irDC);
  redDC += DC_ALPHA * wu * (redLP2 - redDC);

  float acIr  = irLP2  - irDC;
  float sig   = BEAT_IS_PEAK ? -acIr : acIr;
  float acRed = redLP2 - redDC;

  irAmp  += AMP_ALPHA * wu * (fabsf(acIr)  - irAmp);
  redAmp += AMP_ALPHA * wu * (fabsf(acRed) - redAmp);

  sampleIdx++;
  if (samplesSinceFinger < SETTLE_SAMPLES) {
    samplesSinceFinger++;
    return;
  }

  float thr = fmaxf(BEAT_MIN_THR, BEAT_THR_RATIO * irAmp);
  uint32_t refractory = MIN_BEAT_MS / SAMPLE_MS;
  uint32_t med = medianInterval();
  if (med > 0) refractory = fmaxf((float)refractory, 0.6f * med / SAMPLE_MS);

  if (!tracking) {
    bool armed = !haveLastBeat || (sampleIdx - lastBeatIdx) > refractory;
    if (armed && sig < -thr) {
      tracking = true;
      valleyVal = sig;
      valleyIdx = trackStartIdx = sampleIdx;
    }
  } else {
    if (sig < valleyVal) {
      valleyVal = sig;
      valleyIdx = sampleIdx;
    } else if (sig > valleyVal * 0.5f) {
      tracking = false;
      onBeat(valleyIdx);
    }
    if (tracking && (sampleIdx - trackStartIdx) > VALLEY_TIMEOUT) tracking = false;
  }

  if (irAmp > 10 && redAmp > 10 && irDC > 0 && redDC > 0) {
    float R = (redAmp / redDC) / (irAmp / irDC);
    float s = constrain(-45.060f * R * R + 30.354f * R + 94.845f, 85.0f, 100.0f);
    spo2Smooth = (spo2Smooth == 0) ? s : spo2Smooth * 0.96f + s * 0.04f;
    spo2 = (int)lroundf(spo2Smooth);
  }
}

void readFIFO() {
  Wire.beginTransmission(MAX30102_ADDR);
  Wire.write(REG_FIFO_WR_PTR);
  Wire.endTransmission(false);
  if (Wire.requestFrom((uint8_t)MAX30102_ADDR, (uint8_t)3) < 3) return;
  uint8_t wr  = Wire.read() & 0x1F;
  uint8_t ovf = Wire.read() & 0x1F;
  uint8_t rd  = Wire.read() & 0x1F;

  int n = (wr - rd) & 0x1F;
  if (ovf > 0) {
    n = 32;
    sampleIdx += ovf;
    tracking = false;
    maxWrite(REG_OVF_COUNTER, 0x00);
  }
  dbgOvf = ovf;

  while (n > 0) {
    int chunk = (n > 20) ? 20 : n;
    Wire.beginTransmission(MAX30102_ADDR);
    Wire.write(REG_FIFO_DATA);
    Wire.endTransmission(false);
    int got = Wire.requestFrom((uint8_t)MAX30102_ADDR, (uint8_t)(chunk * 6));
    for (int i = 0; i + 6 <= got; i += 6) {
      uint32_t r0 = Wire.read(), r1b = Wire.read(), r2 = Wire.read();
      uint32_t i0 = Wire.read(), i1  = Wire.read(), i2 = Wire.read();
      uint32_t red = ((r0 << 16) | (r1b << 8) | r2) & 0x3FFFF;
      uint32_t ir  = ((i0 << 16) | (i1  << 8) | i2) & 0x3FFFF;
      processSample(ir, red);
    }
    n -= chunk;
  }
}

// =====================================================================
//  OLED VIP PRO UI - HOSPITAL ICU SWEEP MONITOR (y = 0..28)
// =====================================================================
#define OLED_Y0         32
#define OLED_DECOR      2
#define OLED_FRAME_MS   ((OLED_DECOR == 2) ? 50 : 500)

#define ECG_BASE_Y      20      // Duong nen (nam trong vung 0..28 che vet soc ngang)
#define ECG_SWEEP_GAP   10      // Khoang trang xoa song cu phia truoc dau tia quet (px)

#if OLED_DECOR
static void thickLine(int x0, int y0, int x1, int y1) {
  display.drawLine(x0,     y0,     x1,     y1,     SH110X_WHITE);
  display.drawLine(x0 + 1, y0,     x1 + 1, y1,     SH110X_WHITE);
  display.drawLine(x0,     y0 + 1, x1,     y1 + 1, SH110X_WHITE);
}
#endif

#if OLED_DECOR == 1
static void drawEcgDecor() {
  static const int8_t pts[][2] = {
    {0,20},{8,20},{11,16},{14,20},{18,20},{20,23},{24,3},{28,27},{31,20},{36,20},{38,18},{41,20}
  };
  const int n = sizeof(pts) / sizeof(pts[0]);
  const int period = 42;
  int px = pts[0][0], py = pts[0][1];
  for (int rep = 0; rep < 3; rep++) {
    for (int i = 0; i < n; i++) {
      int x = rep * period + pts[i][0];
      int y = pts[i][1];
      if (rep > 0 || i > 0) thickLine(px, py, x, y);
      px = x; py = y;
    }
  }
  thickLine(px, py, 126, py);
}
#elif OLED_DECOR == 2
static void drawEcgDecor() {
  static const int8_t TPL[] = {
     0, -1, -3, -4, -3, -1,  0,  0,        // Song P
     2,  5, -8,-18, -6,  7,  3,  0,        // Phuc bo Q-R-S
     0,  0, -1, -3, -5, -6, -5, -3, -1, 0  // Song T
  };
  const int TPL_LEN = sizeof(TPL);

  static uint8_t  yBuf[128];
  static bool     inited = false;
  static uint32_t lastMs = 0;
  static uint32_t lastWaveMs = 0;
  static uint32_t seenBeats = 0;
  static float    sweepPos = 0.0f;
  static int      tplIdx = -1;

  uint32_t now = millis();
  if (!inited) {
    memset(yBuf, ECG_BASE_Y, sizeof(yBuf));
    lastMs = now;
    lastWaveMs = now;
    seenBeats = beatEvents;
    inited = true;
  }

  for (int gx = 4; gx < 128; gx += 16) {
    for (int gy = 4; gy <= 28; gy += 8) {
      display.drawPixel(gx, gy, SH110X_WHITE);
    }
  }

  if (!fingerOn) {
    tplIdx = -1;
    seenBeats = beatEvents;
  } else {
    bool triggerBeat = false;
    if (beatEvents != seenBeats) {
      seenBeats = beatEvents;
      triggerBeat = true;
    }
    if (heartRate > 0) {
      uint32_t periodMs = 60000UL / (uint32_t)constrain(heartRate, 40, 180);
      if (now - lastWaveMs >= periodMs) {
        triggerBeat = true;
      }
    }
    if (triggerBeat && (tplIdx < 0 || tplIdx > 16)) {
      tplIdx = 0;
      lastWaveMs = now;
    }
  }

  uint32_t dt = now - lastMs;
  if (dt > 200) dt = 200;
  lastMs = now;

  sweepPos += 36.0f * (dt / 1000.0f);
  int steps = (int)sweepPos;
  sweepPos -= steps;
  if (steps < 1) steps = 1;

  static int headX = 0;
  for (int s = 0; s < steps; s++) {
    headX = (headX + 1) & 127;
    int y = ECG_BASE_Y;
    if (fingerOn && tplIdx >= 0) {
      y += TPL[tplIdx];
      int advance = (heartRate >= 110 && (tplIdx == 4 || tplIdx == 19)) ? 2 : 1;
      tplIdx += advance;
      if (tplIdx >= TPL_LEN) tplIdx = -1;
    }
    yBuf[headX] = (uint8_t)constrain(y, 1, 28);
  }

  for (int x = 0; x < 127; x++) {
    int distAhead = (x - headX + 128) & 127;
    if (distAhead > 0 && distAhead <= ECG_SWEEP_GAP) continue;
    if (x == headX) continue;
    thickLine(x, yBuf[x], x + 1, yBuf[x + 1]);
  }

  display.fillCircle(headX, yBuf[headX], 2, SH110X_WHITE);
}
#endif

// ---- Icon VIP PRO (Can chinh le trai 4px de khong bi khung vo che mat goc) ----
static void drawHeart(int x, int y, bool pulse) {
  if (pulse) {
    display.fillCircle(x + 3, y + 3, 4, SH110X_WHITE);
    display.fillCircle(x + 9, y + 3, 4, SH110X_WHITE);
    display.fillTriangle(x - 1, y + 4, x + 13, y + 4, x + 6, y + 12, SH110X_WHITE);
  } else {
    display.fillCircle(x + 3, y + 3, 3, SH110X_WHITE);
    display.fillCircle(x + 8, y + 3, 3, SH110X_WHITE);
    display.fillTriangle(x, y + 4, x + 11, y + 4, x + 5, y + 11, SH110X_WHITE);
  }
}

static void drawDrop(int x, int y) {
  display.fillTriangle(x + 4, y, x, y + 8, x + 8, y + 8, SH110X_WHITE);
  display.fillCircle(x + 4, y + 8, 4, SH110X_WHITE);
}

static void drawThermo(int x, int y) {
  display.drawRoundRect(x, y, 6, 10, 3, SH110X_WHITE);
  display.fillRect(x + 2, y + 3, 2, 6, SH110X_WHITE);
  display.fillCircle(x + 3, y + 11, 3, SH110X_WHITE);
}

static void drawWifiIcon(int x, int y, bool connected) {
  if (connected) {
    display.fillRect(x,     y + 6, 2, 3, SH110X_WHITE);
    display.fillRect(x + 3, y + 3, 2, 6, SH110X_WHITE);
    display.fillRect(x + 6, y,     2, 9, SH110X_WHITE);
  } else {
    display.drawLine(x, y + 1, x + 6, y + 7, SH110X_WHITE);
    display.drawLine(x + 6, y + 1, x, y + 7, SH110X_WHITE);
  }
}

static void drawSpinner(int cx, int cy, uint8_t head) {
  for (int k = 0; k < 8; k++) {
    float a = k * 0.785398f;
    int px = cx + (int)lroundf(5.0f * cosf(a));
    int py = cy + (int)lroundf(5.0f * sinf(a));
    if (((k - head + 8) & 7) < 3) display.fillRect(px - 1, py - 1, 2, 2, SH110X_WHITE);
    else                          display.drawPixel(px, py, SH110X_WHITE);
  }
}

static int measurePct() {
  if (heartRate > 0) {
    smoothPct = 100;
    return 100;
  }

  static uint32_t lastStepMs = 0;
  uint32_t now = millis();

  uint32_t elapsed = (now > fingerSince) ? (now - fingerSince) : 0;
  int timePct = (int)(elapsed * 100UL / 3500UL);
  int beatPct = (samplesSinceFinger < SETTLE_SAMPLES)
                  ? (samplesSinceFinger * 20) / SETTLE_SAMPLES
                  : (haveLastBeat ? (30 + (ivlCount * 65) / MIN_INTERVALS) : 20);

  int target = (beatPct > timePct) ? beatPct : timePct;
  if (target > 99) target = 99;

  if (target > smoothPct) {
    if (now - lastStepMs >= 45) {
      int diff = target - smoothPct;
      smoothPct += (diff > 6) ? 3 : 1;
      lastStepMs = now;
    }
  }
  return smoothPct;
}

void drawOLED() {
  char b[16];
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  display.setTextWrap(false);

#if OLED_DECOR
  drawEcgDecor();              // Vung y = 0..28: Duong dien tim kieu may Monitor Benh Vien
#endif

  const bool haveHR    = fingerOn && heartRate > 0 && spo2 > 0;
  const bool measuring = fingerOn && maxOK && heartRate == 0;
  const bool heartBeatAnim = fingerOn && (millis() - lastBeatMs < 160);

  // --- Hang 1 (y = 31..46): Nhip tim (Trai - x=4) | SpO2 (Phai) ---
  drawHeart(4, 33, heartBeatAnim);
  display.setTextSize(2);
  display.setCursor(19, 31);
  if (haveHR) {
    snprintf(b, sizeof(b), "%d", heartRate);
    display.print(b);
    if (heartRate < 100) {
      display.setTextSize(1);
      display.setCursor(45, 38);
      display.print("bpm");
    }
  } else {
    display.print("--");
  }

  display.drawFastVLine(64, 31, 16, SH110X_WHITE);

  drawDrop(68, 33);
  display.setTextSize(2);
  display.setCursor(80, 31);
  if (haveHR) {
    snprintf(b, sizeof(b), "%d", spo2);
    display.print(b);
    int pctX = (spo2 >= 100) ? 116 : 104;
    display.setTextSize(1);
    display.setCursor(pctX, 32);
    display.print("%");
    display.setCursor(pctX, 40);
    display.print("O2");
  } else {
    display.print("--");
    display.setTextSize(1);
    display.setCursor(105, 35);
    display.print("%");
  }

  // --- Hang 2 (y = 49..63): Nhiet do co the (Trai - x=3) | Trang thai (Phai) ---
  drawThermo(3, 49);
  display.setTextSize(2);
  display.setCursor(13, 49);
  if (!isnan(tBody)) {
    snprintf(b, sizeof(b), "%.1f", tBody);
    display.print(b);
  } else {
    display.print("--.-");
  }
  display.drawCircle(63, 51, 1, SH110X_WHITE);
  display.setTextSize(1);
  display.setCursor(66, 53);
  display.print("C");

  if (!maxOK) {
    display.setTextSize(1);
    display.setCursor(75, 53);
    display.print("Loi MAX");
  } else if (!fingerOn) {
    display.setTextSize(1);
    display.setCursor(75, 53);
    if (apPortalMode) {
      display.print("AP 4.1");
    } else {
      display.print("Dat tay");
    }
    drawWifiIcon(119, 52, wifiOk);
  } else if (measuring) {
    int pct = measurePct();
    drawSpinner(80, 56, (uint8_t)((millis() / 90) & 7));
    display.setTextSize(2);
    display.setCursor(89, 49);
    snprintf(b, sizeof(b), "%d", pct);
    display.print(b);
    int px = (pct >= 10) ? 113 : 101;
    display.setTextSize(1);
    display.setCursor(px, 53);
    display.print("%");
  } else {
    if (overThreshold && ((millis() / 300) & 1)) {
      display.fillRoundRect(75, 49, 40, 14, 2, SH110X_WHITE);
      display.setTextColor(SH110X_BLACK);
      display.setTextSize(1);
      display.setCursor(81, 52);
      display.print("ALERT");
      display.setTextColor(SH110X_WHITE);
    } else {
      display.setTextSize(2);
      display.setCursor(79, 49);
      display.print("OK");
    }
    drawWifiIcon(119, 52, wifiOk);
  }

  display.display();
}

// =====================================================================
//  Quan ly danh sach nhieu Wi-Fi (Preferences) + Giao dien Web dep
// =====================================================================
void ensureDefaultWifiSaved() {
  prefs.begin("wifi_list", false);
  int count = prefs.getInt("count", 0);
  bool skipDef = prefs.getBool("skip_def", false);
  if (count <= 0 && !skipDef && strlen(DEFAULT_SSID) > 0) {
    prefs.putInt("count", 1);
    prefs.putString("s0", DEFAULT_SSID);
    prefs.putString("p0", DEFAULT_PASS);
  }
  prefs.end();
}

void saveWifiCredential(const String& newSsid, const String& newPass) {
  if (newSsid.length() == 0) return;
  prefs.begin("wifi_list", false);
  int count = prefs.getInt("count", 0);
  if (count < 0) count = 0;
  if (count > MAX_SAVED_WIFI) count = MAX_SAVED_WIFI;

  String ssids[MAX_SAVED_WIFI];
  String passes[MAX_SAVED_WIFI];
  int n = 0;

  ssids[n] = newSsid;
  passes[n] = newPass;
  n++;

  for (int i = 0; i < count && n < MAX_SAVED_WIFI; i++) {
    String s = prefs.getString(("s" + String(i)).c_str(), "");
    String p = prefs.getString(("p" + String(i)).c_str(), "");
    if (s.length() > 0 && s != newSsid) {
      ssids[n] = s;
      passes[n] = p;
      n++;
    }
  }

  prefs.putInt("count", n);
  for (int i = 0; i < n; i++) {
    prefs.putString(("s" + String(i)).c_str(), ssids[i]);
    prefs.putString(("p" + String(i)).c_str(), passes[i]);
  }
  prefs.end();
  Serial.println("Da luu Wi-Fi: " + newSsid + " (Tong cong " + String(n) + " mang da nho)");
}

void clearAllSavedWifi() {
  prefs.begin("wifi_list", false);
  prefs.clear();
  prefs.putBool("skip_def", true);
  prefs.end();
}

void scanNearbyNetworks() {
  scanCount = 0;
  int n = WiFi.scanNetworks(false, false);
  if (n > 0) {
    for (int i = 0; i < n && scanCount < MAX_SCAN_LIST; i++) {
      String s = WiFi.SSID(i);
      if (s.length() == 0) continue;
      bool dup = false;
      for (int j = 0; j < scanCount; j++) {
        if (scanSSIDs[j] == s) { dup = true; break; }
      }
      if (!dup) {
        scanSSIDs[scanCount] = s;
        scanRSSI[scanCount] = WiFi.RSSI(i);
        scanCount++;
      }
    }
  }
  WiFi.scanDelete();
}

String htmlEscape(const String& s) {
  String out;
  out.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

String signalLabel(int rssi) {
  if (rssi >= -60) return "Mạnh";
  if (rssi >= -75) return "Khá";
  return "Yếu";
}

void handlePortalPage() {
  prefs.begin("wifi_list", true);
  int cnt = prefs.getInt("count", 0);
  String savedTags = "";
  for (int i = 0; i < cnt; i++) {
    String sn = prefs.getString(("s" + String(i)).c_str(), "");
    if (sn.length() > 0) {
      savedTags += "<span class='tag'>" + htmlEscape(sn) + "</span>";
    }
  }
  prefs.end();

  String page = F(
    "<!DOCTYPE html><html lang='vi'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1'>"
    "<title>Cài đặt Wi-Fi | GIAMSATSUCKHOE</title>"
    "<style>"
    "*{box-sizing:border-box;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif}"
    "body{margin:0;min-height:100vh;background:linear-gradient(135deg,#e0f2fe 0%,#f0fdf4 100%);padding:16px;color:#1e293b}"
    ".wrap{max-width:420px;margin:8px auto;background:#fff;border-radius:20px;overflow:hidden;box-shadow:0 12px 30px rgba(15,76,129,.12)}"
    ".hdr{background:linear-gradient(135deg,#0f4c81 0%,#0284c7 100%);color:#fff;padding:22px 20px;text-align:center}"
    ".hdr .icon{width:48px;height:48px;background:rgba(255,255,255,.16);border-radius:14px;display:inline-flex;align-items:center;justify-content:center;font-size:24px;margin-bottom:8px}"
    ".hdr h1{margin:0;font-size:19px;font-weight:700;letter-spacing:.2px}"
    ".hdr p{margin:5px 0 0;font-size:13px;opacity:.9}"
    ".badge{display:inline-block;margin-top:10px;background:rgba(255,255,255,.2);padding:4px 12px;border-radius:99px;font-size:12px;font-weight:600}"
    ".body{padding:20px}"
    "label{display:block;font-size:13px;font-weight:600;color:#334155;margin:14px 0 6px}"
    "label:first-child{margin-top:0}"
    ".net-list{max-height:155px;overflow-y:auto;border:1.5px solid #e2e8f0;border-radius:12px;background:#f8fafc}"
    ".net-item{display:flex;justify-content:space-between;align-items:center;padding:11px 14px;border-bottom:1px solid #e2e8f0;cursor:pointer;transition:.15s}"
    ".net-item:last-child{border-bottom:none}"
    ".net-item:active,.net-item.sel{background:#e0f2fe;color:#0369a1;font-weight:600}"
    ".sig{font-size:11px;padding:3px 8px;border-radius:99px;background:#e2e8f0;color:#475569;font-weight:600}"
    ".sig.good{background:#dcfce7;color:#15803d}"
    "input{width:100%;padding:12px 14px;border:1.5px solid #cbd5e1;border-radius:12px;font-size:15px;outline:none;transition:.2s}"
    "input:focus{border-color:#0284c7;box-shadow:0 0 0 3px rgba(2,132,199,.15)}"
    ".pw-box{position:relative}"
    ".pw-box input{padding-right:64px}"
    ".pw-btn{position:absolute;right:8px;top:50%;transform:translateY(-50%);background:#f1f5f9;border:none;border-radius:8px;padding:6px 10px;font-size:12px;font-weight:600;color:#475569;cursor:pointer}"
    ".btn{width:100%;padding:14px;margin-top:18px;border:none;border-radius:12px;font-size:15px;font-weight:700;cursor:pointer;transition:.2s}"
    ".btn-main{background:linear-gradient(135deg,#0284c7 0%,#0f4c81 100%);color:#fff;box-shadow:0 6px 16px rgba(2,132,199,.28)}"
    ".btn-main:active{transform:scale(.98)}"
    ".btn-sub{background:#f1f5f9;color:#475569;margin-top:10px;font-size:13px;padding:11px}"
    ".saved-box{margin-top:18px;padding-top:14px;border-top:1px dashed #cbd5e1;font-size:12px;color:#64748b}"
    ".tag{display:inline-block;background:#eff6ff;color:#1d4ed8;border:1px solid #bfdbfe;padding:3px 9px;border-radius:8px;margin:4px 4px 0 0;font-weight:600}"
    "</style></head><body><div class='wrap'>"
    "<div class='hdr'><div class='icon'>&#10084;&#65039;</div>"
    "<h1>Hệ Thống Giám Sát Sức Khỏe</h1>"
    "<p>Cấu hình kết nối mạng Wi-Fi cho thiết bị</p>"
    "<span class='badge'>Thiết bị: GIAMSATSUCKHOE</span></div>"
    "<div class='body'><form id='wf' action='/save' method='POST' onsubmit='onSub()'>"
  );

  if (scanCount > 0) {
    page += "<label>Chọn nhanh Wi-Fi xung quanh (" + String(scanCount) + " mạng):</label><div class='net-list'>";
    for (int i = 0; i < scanCount; i++) {
      String esc = htmlEscape(scanSSIDs[i]);
      String cls = (scanRSSI[i] >= -75) ? "sig good" : "sig";
      page += "<div class='net-item' onclick=\"pickWifi(this,'" + esc + "')\">"
              "<span>" + esc + "</span>"
              "<span class='" + cls + "'>" + signalLabel(scanRSSI[i]) + " (" + String(scanRSSI[i]) + " dBm)</span></div>";
    }
    page += "</div>";
  }

  page += F(
    "<label>Tên Wi-Fi (SSID):</label>"
    "<input id='ssid' name='s' required placeholder='Bấm chọn ở trên hoặc nhập tên Wi-Fi'>"
    "<label>Mật khẩu Wi-Fi:</label>"
    "<div class='pw-box'><input id='pass' name='p' type='password' placeholder='Nhập mật khẩu (để trống nếu Wi-Fi mở)'>"
    "<button type='button' class='pw-btn' onclick='togglePw()' id='pwb'>Hiện</button></div>"
    "<button id='subBtn' class='btn btn-main' type='submit'>Lưu &amp; Kết Nối Ngay</button>"
    "</form>"
    "<form action='/clear' method='POST' onsubmit=\"return confirm('Xóa toàn bộ Wi-Fi đã lưu trên máy?');\">"
    "<button class='btn btn-sub' type='submit'>Xóa danh sách Wi-Fi đã lưu</button>"
    "</form>"
  );

  if (cnt > 0) {
    page += "<div class='saved-box'><b>Wi-Fi đã ghi nhớ (" + String(cnt) + "/" + String(MAX_SAVED_WIFI) + "):</b><br>" + savedTags + "</div>";
  }

  page += F(
    "</div></div><script>"
    "function pickWifi(el,name){document.getElementById('ssid').value=name;"
    "document.querySelectorAll('.net-item').forEach(x=>x.classList.remove('sel'));"
    "el.classList.add('sel');document.getElementById('pass').focus();}"
    "function togglePw(){var p=document.getElementById('pass'),b=document.getElementById('pwb');"
    "if(p.type==='password'){p.type='text';b.textContent='Ẩn';}else{p.type='password';b.textContent='Hiện';}}"
    "function onSub(){var b=document.getElementById('subBtn');b.textContent='Đang lưu & khởi động lại...';b.style.opacity='.75';}"
    "</script></body></html>"
  );
  portalServer.send(200, "text/html", page);
}

void handlePortalSave() {
  String s = portalServer.arg("s");
  String p = portalServer.arg("p");
  s.trim();
  if (s.length() == 0) {
    portalServer.send(400, "text/plain", "Ten Wi-Fi khong duoc de trong!");
    return;
  }
  saveWifiCredential(s, p);
  portalServer.send(200, "text/html",
    "<!DOCTYPE html><html lang='vi'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<style>body{font-family:-apple-system,sans-serif;background:#f0fdf4;display:flex;align-items:center;justify-content:center;min-height:100vh;margin:0;padding:16px}"
    ".box{background:#fff;padding:28px 24px;border-radius:20px;text-align:center;max-width:360px;box-shadow:0 10px 25px rgba(0,0,0,.08)}"
    "h2{color:#15803d;margin:10px 0 6px}p{color:#475569;font-size:14px;line-height:1.5}</style></head>"
    "<body><div class='box'><div style='font-size:44px'>&#9989;</div>"
    "<h2>Đã Lưu Wi-Fi Thành Công!</h2>"
    "<p>Mạng <b>" + htmlEscape(s) + "</b> đã được lưu.<br>Thiết bị đang khởi động lại để kết nối tự động...</p>"
    "</div></body></html>");
  delay(900);
  ESP.restart();
}

void handlePortalClear() {
  clearAllSavedWifi();
  portalServer.send(200, "text/html",
    "<!DOCTYPE html><html lang='vi'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<style>body{font-family:-apple-system,sans-serif;background:#f8fafc;display:flex;align-items:center;justify-content:center;min-height:100vh;margin:0;padding:16px}"
    ".box{background:#fff;padding:28px 24px;border-radius:20px;text-align:center;max-width:360px;box-shadow:0 10px 25px rgba(0,0,0,.08)}"
    "h2{color:#0f4c81;margin:10px 0 6px}p{color:#475569;font-size:14px}</style></head>"
    "<body><div class='box'><div style='font-size:40px'>&#128465;&#65039;</div>"
    "<h2>Đã Xóa Danh Sách Wi-Fi</h2>"
    "<p>Thiết bị đang khởi động lại...</p></div></body></html>");
  delay(800);
  ESP.restart();
}

void startPureAPPortal() {
  if (apPortalMode) return;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  vTaskDelay(pdMS_TO_TICKS(200));

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_NAME, AP_PASS);
  vTaskDelay(pdMS_TO_TICKS(100));

  dnsServer.start(53, "*", WiFi.softAPIP());
  portalServer.on("/", HTTP_GET, handlePortalPage);
  portalServer.on("/save", HTTP_POST, handlePortalSave);
  portalServer.on("/clear", HTTP_POST, handlePortalClear);
  portalServer.onNotFound(handlePortalPage);
  portalServer.begin();

  apPortalMode = true;
  apStartedMs = millis();

  Serial.println("====================================================");
  Serial.println("DA MO WI-FI CAI DAT:");
  Serial.println("  1. Tren dien thoai, ket noi Wi-Fi: " AP_NAME);
  Serial.println("  2. Mat khau: " AP_PASS);
  Serial.println("  3. Trinh duyet tu mo hoac vao: http://192.168.4.1");
  Serial.println("====================================================");
}

void stopPureAPPortal() {
  if (!apPortalMode) return;
  portalServer.stop();
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  vTaskDelay(pdMS_TO_TICKS(200));
  apPortalMode = false;
}

bool tryConnectSavedWifis() {
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);

  Serial.println("Dang quet cac mang Wi-Fi quanh day...");
  scanNearbyNetworks();

  prefs.begin("wifi_list", true);
  int count = prefs.getInt("count", 0);
  if (count > MAX_SAVED_WIFI) count = MAX_SAVED_WIFI;
  String ssids[MAX_SAVED_WIFI];
  String passes[MAX_SAVED_WIFI];
  for (int i = 0; i < count; i++) {
    ssids[i] = prefs.getString(("s" + String(i)).c_str(), "");
    passes[i] = prefs.getString(("p" + String(i)).c_str(), "");
  }
  prefs.end();

  if (count <= 0) return false;

  for (int i = 0; i < count; i++) {
    if (ssids[i].length() == 0) continue;
    bool inRange = (scanCount == 0);
    for (int j = 0; j < scanCount; j++) {
      if (scanSSIDs[j] == ssids[i]) { inRange = true; break; }
    }
    if (!inRange) continue;

    Serial.println("Dang thu ket noi Wi-Fi: " + ssids[i]);
    WiFi.begin(ssids[i].c_str(), passes[i].c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 12000UL) {
      if (forcePortalReq) return false;
      vTaskDelay(pdMS_TO_TICKS(200));
    }
    if (WiFi.status() == WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(1500));
      Serial.println("Wi-Fi OK (" + ssids[i] + "): " + WiFi.localIP().toString());
      return true;
    }
  }

  Serial.println("Khong thay Wi-Fi quen quanh day -> mo che do cai dat Wi-Fi moi!");
  return false;
}

// =====================================================================
//  Task cam bien (core 0): MAX30102 + OLED + DS18B20 + DHT11
// =====================================================================
void sensorTask(void*) {
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(I2C_CLOCK);

  if (!display.begin(OLED_ADDR, true)) {
    Serial.println("Khong khoi dong duoc OLED!");
  }

  for (int i = 1; i <= 5 && !maxOK; i++) {
    maxOK = initMAX30102();
    if (!maxOK) {
      Serial.printf("MAX30102 chua phan hoi (lan %d/5)\n", i);
      vTaskDelay(pdMS_TO_TICKS(300));
    }
  }
  Serial.println(maxOK ? "MAX30102 OK" : "MAX30102 KHONG GIAO TIEP DUOC!");
  Serial.printf("PART ID = 0x%02X (dung la 0x15)\n", maxRead(REG_PART_ID));

  ds.begin();
  ds.setWaitForConversion(false);
  DeviceAddress dsAddr;
  bool dsHave = ds.getAddress(dsAddr, 0);
  if (dsHave) ds.setResolution(dsAddr, DS_RES_BITS);
  Serial.printf("DS18B20 tim thay: %d cam bien, do phan giai = %d bit (mong doi %d)\n",
                ds.getDeviceCount(), dsHave ? ds.getResolution(dsAddr) : 0, DS_RES_BITS);
  dht.begin();

  uint32_t tDs = 0, tDht = 0, tDraw = 0, tDbg = 0, dsReqMs = 0;
  bool dsReq = false;
  bool dhtFirst = true;
  uint8_t dsFail = 0;

  for (;;) {
    uint32_t now = millis();

    if (maxOK) readFIFO();

    if (maxOK && now - tDbg >= 1000) {
      tDbg = now;
      dbgAmp = irAmp;
      dbgDC  = irDC;
      dbgIvl = ivlCount;
    }

    if (haveLastBeat && (sampleIdx - lastBeatIdx) > NO_BEAT_TIMEOUT) {
      heartRate = 0;
      ivlCount = ivlPos = 0;
      hrSmooth = 0;
      haveLastBeat = false;
      smoothPct = 20;
    }

    // DS18B20 (chuyen doi 195ms/lan)
    if (!dsHave) {
      if (now - tDs >= 1500) {
        tDs = now;
        ds.begin();
        dsHave = ds.getAddress(dsAddr, 0);
        if (dsHave) ds.setResolution(dsAddr, DS_RES_BITS);
      }
    } else if (!dsReq) {
      ds.requestTemperatures();
      dsReq = true; dsReqMs = now;
    } else if (now - dsReqMs >= DS_CONV_MS) {
      float t = ds.getTempC(dsAddr);
      if (t > -100 && t < 84.0f) {
        t += DS_OFFSET;
        if (dsRawN < 3) dsRaw[dsRawN++] = t;
        else { dsRaw[0] = dsRaw[1]; dsRaw[1] = dsRaw[2]; dsRaw[2] = t; }
        float tm = t;
        if (dsRawN == 3) {
          float a = dsRaw[0], b = dsRaw[1], c = dsRaw[2];
          tm = fmaxf(fminf(a, b), fminf(fmaxf(a, b), c));
        }
        if (isnan(dsFilt) || fabsf(tm - dsFilt) > DS_JUMP) dsFilt = tm;
        else dsFilt += DS_EMA * (tm - dsFilt);
        dsPush(now, dsFilt);

        float target = 0;
#if DS_COMP_ON
        float rate = dsRate(now);
        if (dsFilt >= DS_COMP_FROM && rate > DS_RATE_MIN && rate < DS_RATE_MAX)
          target = fminf(DS_TAU_S * rate, DS_COMP_MAX);
#endif
        dsComp += 0.25f * (target - dsComp);
        float tTarget = fmaxf(dsFilt, fminf(dsFilt + dsComp, DS_COMP_CEIL));
        if (isnan(tBody)) tBody = tTarget;
        else {
          float diff = tTarget - tBody;
          if (fabsf(diff) <= DS_DEADBAND) { /* giu nguyen: chong nhay lui nhay toi */ }
          else if (diff > 0) tBody += fminf(diff, DS_STEP_UP);
          else               tBody -= fminf(-diff, DS_STEP_DOWN);
        }
        dsFail = 0;
      }
      else if (++dsFail >= 10) { tBody = NAN; dsReset(); }
      dsReq = false;
    }

    // DHT11: Doc ngay lan dau khi bat nguon & cap nhat moi 2 giay (co bu sai so hop kin)
    if (dhtFirst || (now - tDht >= 2000)) {
      dhtFirst = false;
      tDht = now;
      float t = dht.readTemperature();
      float h = dht.readHumidity();
      if (!isnan(t) && !isnan(h)) {
        tRoom = t + DHT_TEMP_OFFSET;
        hum   = constrain(h + DHT_HUM_OFFSET, 10.0f, 99.0f);
      }
    }

    // OLED
    if (now - tDraw >= OLED_FRAME_MS) {
      tDraw = now;
      drawOLED();
    }

    // Chia se du lieu
    SensorData d;
    d.hr = heartRate; d.spo2 = spo2; d.finger = fingerOn; d.fingerSince = fingerSince;
    d.tBody = tBody; d.tRoom = tRoom; d.hum = hum;
    portENTER_CRITICAL(&mux);
    shared = d;
    portEXIT_CRITICAL(&mux);

    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

// =====================================================================
//  Gui du lieu len WEB + Quan ly Wi-Fi (netTask, core 0, uu tien 1)
// =====================================================================
static double r1(float v) { return round((double)v * 10.0) / 10.0; }

SensorData snapshot() {
  SensorData d;
  portENTER_CRITICAL(&mux);
  d = shared;
  portEXIT_CRITICAL(&mux);
  return d;
}

void packValues(const SensorData& d, int& hr, int& sp, float& bt, float& rt, float& hu) {
  bool ok = d.finger && d.hr > 0;
  hr = ok ? d.hr : 0;
  sp = (ok && d.spo2 > 0) ? d.spo2 : 0;
  bt = isnan(d.tBody) ? 0 : d.tBody;
  rt = isnan(d.tRoom) ? 0 : d.tRoom;
  hu = isnan(d.hum)   ? 0 : d.hum;
}

void sendHTTP(const SensorData& d) {
  int hr, sp; float bt, rt, hu;
  packValues(d, hr, sp, bt, rt, hu);

  HTTPClient http;
  bool isHttps = String(HTTP_SERVER_URL).startsWith("https://");
  WiFiClientSecure secureClient;

  if (isHttps) {
    secureClient.setInsecure();
    http.begin(secureClient, HTTP_SERVER_URL);
  } else {
    http.begin(HTTP_SERVER_URL);
  }
  http.setTimeout(4000);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("ngrok-skip-browser-warning", "true");

  StaticJsonDocument<384> doc;
  doc["group"]     = GROUP_NAME;
  doc["topic"]     = TOPIC_NAME;
  doc["heartRate"] = hr;
  doc["spo2"]      = sp;
  doc["bodyTemp"]  = r1(bt);
  doc["roomTemp"]  = r1(rt);
  doc["humidity"]  = r1(hu);
  doc["alert"]     = (bool)alertActive;
  doc["timestamp"] = millis();

  String payload;
  serializeJson(doc, payload);

  int code = http.POST(payload);
  Serial.printf("HTTP POST -> %d | HR=%d SpO2=%d Body=%.1f (heap %u, maxBlk %u)\n",
                code, hr, sp, bt, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  if (code <= 0) {
    Serial.printf("HTTP loi ket noi: %s\n", http.errorToString(code).c_str());
    if (isHttps) {
      char eb[100] = "";
      secureClient.lastError(eb, sizeof(eb));
      Serial.printf("TLS loi: %s\n", eb);
    }
  } else if (code >= 300) {
    Serial.printf("HTTP server tra ve: %s\n", http.getString().c_str());
  } else {
    StaticJsonDocument<128> r;
    if (!deserializeJson(r, http.getString())) {
      const char* m = r["alertLed"] | "";
      if      (!strcmp(m, "auto")) ledMode = 0;
      else if (!strcmp(m, "on"))   ledMode = 1;
      else if (!strcmp(m, "off"))  ledMode = 2;
    }
  }
  http.end();
}

void netTask(void*) {
  ensureDefaultWifiSaved();

    bool ok = tryConnectSavedWifis();
  if (ok) {
    wifiOk = true;
    audio.connecttospeech("Hệ thống đã sẵn sàng", "vi");
  } else {
    wifiOk = false;
    startPureAPPortal();
  }

  uint32_t tHttp = 0, tWifi = 0;

  for (;;) {
    uint32_t now = millis();

    if (forcePortalReq) {
      forcePortalReq = false;
      wifiOk = false;
      if (!apPortalMode) {
        WiFi.mode(WIFI_STA);
        scanNearbyNetworks();
        startPureAPPortal();
      }
    }

    if (apPortalMode) {
      dnsServer.processNextRequest();
      portalServer.handleClient();

      if (now - apStartedMs > PORTAL_TIMEOUT_MS) {
        Serial.println("Het 3 phut cho cai dat -> thu ket noi lai Wi-Fi da luu...");
        stopPureAPPortal();
        if (tryConnectSavedWifis()) {
          wifiOk = true;
        } else {
          startPureAPPortal();
        }
      }
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }

    wifiOk = (WiFi.status() == WL_CONNECTED);

    if (!wifiOk) {
      if (now - tWifi > 15000) {
        tWifi = now;
        WiFi.reconnect();
      }
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    bool audioStuck = audioBusy && (millis() - audioBusySince > 25000);
    uint32_t maxBlk = ESP.getMaxAllocHeap();
    static uint32_t tLog = 0;
    if ((audioBusy && !audioStuck) || maxBlk < MIN_FREE_BLOCK) {
      if (millis() - tLog > 5000) {
        tLog = millis();
        Serial.printf("NET: tam hoan (audio=%d, khoi RAM lon nhat=%u)\n", (int)audioBusy, maxBlk);
      }
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }

    netBusy = true;
    netBusySince = millis();
    if (now - tHttp >= HTTP_INTERVAL) { sendHTTP(snapshot()); tHttp = millis(); }
    netBusy = false;

    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// =====================================================================
//  Doc ket qua + loi khuyen bang giong noi (core 1)
// =====================================================================
#define TTS_QUEUE_SIZE 16
String   ttsQueue[TTS_QUEUE_SIZE];
uint8_t  ttsHead = 0, ttsCount = 0;
uint32_t lastSpeakMs = 0;

void noiThem(const String& s) {
  if (ttsCount >= TTS_QUEUE_SIZE) return;
  ttsQueue[(ttsHead + ttsCount) % TTS_QUEUE_SIZE] = s;
  ttsCount++;
}

void huyHangDoi() {
  for (uint8_t i = 0; i < TTS_QUEUE_SIZE; i++) ttsQueue[i] = "";
  ttsHead = ttsCount = 0;
}

void xuLyHangDoiNoi() {
  if (ttsCount == 0 || audio.isRunning()) return;
  if (millis() - lastSpeakMs < 1500) return;
  if (netBusy && millis() - netBusySince < 8000) return;
  if (WiFi.status() != WL_CONNECTED) { huyHangDoi(); return; }

  String s = ttsQueue[ttsHead];
  ttsQueue[ttsHead] = "";
  ttsHead = (ttsHead + 1) % TTS_QUEUE_SIZE;
  ttsCount--;
  audioBusySince = millis();
  lastSpeakMs = millis();
  audio.connecttospeech(s.c_str(), "vi");
}

String viNum(float v) {
  String s = String(v, 1);
  s.replace('.', ',');
  return s;
}

const char* CAU_AN_TOAN[3] = {
  "Các chỉ số sức khỏe đều trong mức an toàn. Bác cứ yên tâm và ngồi nghỉ thoải mái nhé.",
  "Mọi chỉ số đều bình thường. Bác nhớ uống nước đều đặn và nghỉ ngơi hợp lý nhé.",
  "Tất cả chỉ số đều trong mức an toàn. Chúc bác một ngày nhiều sức khỏe."
};

void loiKhuyen(int i, const SensorData& d) {
  switch (i) {
    case 0:
      noiThem("Oxy trong máu thấp hơn mức an toàn. Bác ngồi thẳng, hít thở chậm và sâu, mở cửa cho thoáng, làm ấm bàn tay rồi đo lại nhé.");
      noiThem("Nếu vẫn thấp, hoặc bác khó thở, đau ngực, môi tím tái, hãy gọi cấp cứu một một năm.");
      break;
    case 1:
      if (d.hr > NGUONG_HR_CAO) {
        noiThem("Nhịp tim đang nhanh hơn mức an toàn. Bác ngồi nghỉ, thở chậm và đều, tránh cà phê, trà đặc, thuốc lá và uống một ít nước.");
      } else {
        noiThem("Nhịp tim đang chậm hơn mức an toàn. Bác ngồi hoặc nằm nghỉ, đứng dậy từ từ và báo cho người nhà biết nhé.");
      }
      noiThem("Nếu hồi hộp, đau ngực, chóng mặt hoặc choáng, hãy gọi cấp cứu một một năm.");
      break;
    case 2:
      if (d.tBody >= NGUONG_NHIET_CO_THE_CAO) {
        noiThem("Nhiệt độ cơ thể đang cao hơn mức an toàn. Bác nghỉ ở nơi thoáng mát, uống nhiều nước, mặc đồ rộng và lau người bằng khăn ấm.");
        noiThem("Bác đo lại sau ba mươi phút. Nếu trên 39 độ hoặc sốt kéo dài, hãy đi khám sớm.");
      } else {
        noiThem("Nhiệt độ đo được đang thấp hơn mức an toàn. Bác kiểm tra xem đầu cảm biến đã áp sát da, kẹp kín dưới nách chưa, rồi đo lại nhé.");
        noiThem("Nếu đã kẹp đúng mà vẫn thấp, người lạnh run hoặc mệt lả, bác hãy giữ ấm và báo người nhà ngay.");
      }
      break;
    default:
      break;
  }
}

bool baoCaoKetQua(const SensorData& d, bool hrOk, bool spo2Ok, const bool vuot[N_CHI_SO]) {
  String s = "Kết quả đo: ";
  if (hrOk)   s += "nhịp tim " + String(d.hr) + " lần mỗi phút, ";
  if (spo2Ok) s += "oxy trong máu " + String(d.spo2) + " phần trăm, ";
  s.remove(s.length() - 2);
  s += ".";
  noiThem(s);

  if (!isnan(d.tBody)) noiThem("Nhiệt độ cơ thể " + viNum(d.tBody) + " độ.");

  // Chi xet bat thuong tren 3 chi so y te (SpO2, Nhip tim, Nhiet do co the)
  bool bad = vuot[0] || vuot[1] || vuot[2];
  if (!bad) {
    static uint8_t k = 0;
    noiThem(CAU_AN_TOAN[k++ % 3]);
  } else {
    for (int i = 0; i < 3; i++) if (vuot[i]) loiKhuyen(i, d);
  }
  return bad;
}

void danhGia() {
  SensorData d = snapshot();

  uint32_t now = millis();
  bool onDinh = d.finger && d.fingerSince && (now - d.fingerSince) > CHO_ON_DINH;
  bool hrOk   = onDinh && d.hr > 0;
  bool spo2Ok = hrOk && d.spo2 > 0;

  bool vuot[N_CHI_SO];
  vuot[0] = spo2Ok && d.spo2 < NGUONG_SPO2_THAP;
  vuot[1] = hrOk && (d.hr < NGUONG_HR_THAP || d.hr > NGUONG_HR_CAO);
  bool theThapDuLau = onDinh && (now - d.fingerSince) > CHO_NHIET_THAP;
  vuot[2] = !isnan(d.tBody) && (d.tBody >= NGUONG_NHIET_CO_THE_CAO ||
                                 (theThapDuLau && d.tBody < NGUONG_NHIET_CO_THE_THAP));

  // ---- Da do xong nhiet do chua? (tranh doc khi nhiet moi nhich 27, 28 do) ----
  static float   tWin[NHIET_ON_DINH_GIAY];
  static uint8_t tWinN = 0, tWinPos = 0;
  if (!d.finger || isnan(d.tBody)) { tWinN = 0; tWinPos = 0; }
  else {
    tWin[tWinPos] = d.tBody;
    tWinPos = (tWinPos + 1) % NHIET_ON_DINH_GIAY;
    if (tWinN < NHIET_ON_DINH_GIAY) tWinN++;
  }
  bool tOnDinh = false;     // on dinh = trong NHIET_ON_DINH_GIAY giay gan nhat, max - min <= BIEN
  if (tWinN >= NHIET_ON_DINH_GIAY) {
    float mn = tWin[0], mx = tWin[0];
    for (uint8_t i = 1; i < NHIET_ON_DINH_GIAY; i++) { mn = fminf(mn, tWin[i]); mx = fmaxf(mx, tWin[i]); }
    tOnDinh = (mx - mn) <= NHIET_ON_DINH_BIEN;
  }
  bool nhietXong = !isnan(d.tBody) &&
                   ((tOnDinh && d.tBody >= NGUONG_NHIET_CO_THE_THAP) || theThapDuLau);

#if CANH_BAO_MOI_TRUONG
  vuot[3] = !isnan(d.tRoom) && (d.tRoom >= NGUONG_NHIET_PHONG || d.tRoom <= NGUONG_NHIET_PHONG_THAP);
  vuot[4] = !isnan(d.hum)   && (d.hum < NGUONG_DO_AM_THAP || d.hum > NGUONG_DO_AM_CAO);
#else
  // Tat hoan toan bao dong nhiet do phong & do am (tranh bao gia do DHT11 trong hop kin)
  vuot[3] = false;
  vuot[4] = false;
#endif

  overThreshold = vuot[0] || vuot[1] || vuot[2] || vuot[3] || vuot[4];

  static uint8_t dem[N_CHI_SO] = {0};
  for (int i = 0; i < N_CHI_SO; i++) {
    if (vuot[i]) { if (dem[i] < 250) dem[i]++; } else dem[i] = 0;
  }

  bool abnormal = false;
  for (int i = 0; i < N_CHI_SO; i++) if (dem[i] >= GIAY_VUOT[i]) abnormal = true;
  alertActive = (ledMode == 1) ? true : (ledMode == 2) ? false : abnormal;

  Serial.printf("HR=%d SpO2=%d Body=%.2f Room=%.1f Hum=%.0f finger=%d | irAmp=%.1f irDC=%.0f ovf=%d ivl=%d wifi=%d heap=%u\n",
                d.hr, d.spo2, d.tBody, d.tRoom, d.hum, d.finger,
                dbgAmp, dbgDC, dbgOvf, dbgIvl, WiFi.status() == WL_CONNECTED, ESP.getFreeHeap());

  static uint32_t lastAny = 0, lastReport = 0;
  static uint32_t lastType[N_CHI_SO] = {0};
  if (!d.finger) lastReport = 0;

  if (audio.isRunning()) {
    if (millis() - audioBusySince > 25000) {
      Serial.println("Audio bi ket -> stopSong()");
      audio.stopSong();
    }
    return;
  }
  if (ttsCount > 0) return;
  if (netBusy && millis() - netBusySince < 8000) return;
  if (lastAny && now - lastAny < COOLDOWN_CHUNG) return;

  bool matWifi = (WiFi.status() != WL_CONNECTED);

  // 1) Doc ket qua do (lan dau khi do on dinh, sau do lap lai moi REPORT_EVERY_MS)
  if (hrOk && nhietXong && (lastReport == 0 || now - lastReport >= REPORT_EVERY_MS)) {
    lastAny = lastReport = now;
    bool bad = baoCaoKetQua(d, hrOk, spo2Ok, vuot);
    for (int i = 0; i < 3; i++) if (vuot[i]) lastType[i] = now;
    if (matWifi) { huyHangDoi(); if (bad) buzzerUntil = now + 2000; }
    return;
  }

  // 2) Canh bao som: chi xet 3 chi so y te (SpO2, Nhip tim, Nhiet do co the)
  if (!nhietXong) return;   // cho do xong nhiet do roi moi noi
  for (int i = 0; i < 3; i++) {
    if (dem[i] < GIAY_VUOT[i]) continue;
    if (lastType[i] && now - lastType[i] < COOLDOWN_LOAI) continue;
    lastAny = lastType[i] = now;
    loiKhuyen(i, d);
    if (matWifi) { huyHangDoi(); buzzerUntil = now + 2000; }
    break;
  }
}

// =====================================================================
void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  pinMode(PIN_LED_NGUONG, OUTPUT);
  digitalWrite(PIN_LED_NGUONG, LOW);
  pinMode(PIN_RESET_WIFI, INPUT_PULLUP);

  audio.setPinout(I2S_BCLK, I2S_LRC, I2S_DOUT);
  audio.setVolume(21);

  xTaskCreatePinnedToCore(sensorTask, "sensor", 8192, NULL, 2, NULL, 0);
  xTaskCreatePinnedToCore(netTask,    "net",   16384, NULL, 1, NULL, 0);
}

void loop() {
  // Giu nut BOOT (GPIO 0) 3 giay -> mo cong cai dat Wi-Fi moi (khong xoa Wi-Fi cu)
  static uint32_t btnDown = 0;
  static bool btnHandled = false;
  if (digitalRead(PIN_RESET_WIFI) == LOW) {
    if (!btnDown) {
      btnDown = millis();
      btnHandled = false;
    } else if (!btnHandled && (millis() - btnDown > 3000)) {
      btnHandled = true;
      forcePortalReq = true;
      Serial.println("Da nhan giu nut BOOT 3s -> dang mo cong cai dat Wi-Fi...");
      for (int k = 0; k < 2; k++) { digitalWrite(PIN_LED, HIGH); delay(100); digitalWrite(PIN_LED, LOW); delay(100); }
    }
  } else {
    btnDown = 0;
    btnHandled = false;
  }

  audio.loop();
  xuLyHangDoiNoi();
  bool running = audio.isRunning() || (millis() - lastSpeakMs < 1500);
  if (running && !audioBusy) audioBusySince = millis();
  audioBusy = running;

  digitalWrite(PIN_BUZZER, (int32_t)(buzzerUntil - millis()) > 0);

  // Lenh qua Serial Monitor (115200):
  //   - Go 't' -> test 2 LED 5 giay
  //   - Go 'clear' -> xoa SACH tat ca Wi-Fi da luu & mo ngay AP cai dat
  //   - Go 'wifi:TenWifi,MatKhau' -> doi va luu Wi-Fi ngay lap tuc
  static uint32_t testUntil = 0;
  static String serialLine = "";
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      serialLine.trim();
      if (serialLine.equalsIgnoreCase("t")) {
        testUntil = millis() + 5000;
        Serial.println("TEST LED: 5 giay");
      } else if (serialLine.equalsIgnoreCase("clear")) {
        clearAllSavedWifi();
        Serial.println("Da xoa SACH Wi-Fi -> dang khoi dong lai vao che do cai dat...");
        delay(500);
        ESP.restart();
      } else if (serialLine.startsWith("wifi:") || serialLine.startsWith("WIFI:")) {
        String rest = serialLine.substring(5);
        int comma = rest.indexOf(',');
        if (comma > 0) {
          String s = rest.substring(0, comma);
          String p = rest.substring(comma + 1);
          s.trim();
          saveWifiCredential(s, p);
          Serial.println("Da luu Wi-Fi qua Serial -> khoi dong lai...");
          delay(500);
          ESP.restart();
        }
      }
      serialLine = "";
    } else {
      serialLine += c;
    }
  }
  bool testLed = (int32_t)(testUntil - millis()) > 0;

  digitalWrite(PIN_LED, (alertActive || testLed) ? HIGH : LOW);
  bool nhayOn = ((millis() / LED_BLINK_MS) & 1);
  digitalWrite(PIN_LED_NGUONG, ((overThreshold && nhayOn) || testLed) ? HIGH : LOW);

  static uint32_t tEval = 0;
  if (millis() - tEval >= 1000) {
    tEval = millis();
    danhGia();
  }
}