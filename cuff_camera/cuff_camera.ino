/*
  cuff_camera.ino  -  Glimpse wrist camera, firmware 2.5.0

  Board : Seeed XIAO ESP32-S3 Sense (Arduino IDE, "esp32 by Espressif" core 4.0.0)
  Tools : Board "XIAO_ESP32S3", PSRAM "OPI PSRAM", USB CDC On Boot "Enabled"

  What it does
    - Joins the Glimpse app's Wi-Fi Direct group (or, as a backup, the phone's
      hotspot) and stays connected. It never sleeps.
    - Serves a fresh JPEG at   GET http://<board-ip>/capture
      (?burst=3 = sharpest of 3 quick shots, ?ae=-2..2 = darker/brighter exposure)
      and a JSON health report at   GET http://<board-ip>/status
    - Watch mode (GET /watch?on=1, polled by the app): keeps looking ~5x a second,
      scores each frame for sharpness, steadiness and exposure, darkens/brightens
      itself for screens, and keeps the best recent frame. GET /capture?best=1
      returns that frame instantly.
    - Text metering (meter=text on /watch or /capture): exposes for the screen or page
      the phone found (roi=...), so a bright laptop/phone screen in a dim room is no
      longer blown out to white.
    - GET /zoom: full-resolution, finer-JPEG burst for reading screens (the phone stacks,
      crops and straightens it).
    - Tells the phone it is alive: POST http://<gateway>:8080/hello?id=<id>&ip=<ip>&rssi=<dBm>
      right after connecting and every 20 seconds. The gateway is the phone.
    - Optional wired buttons (USE_BUTTONS 1 in secrets.h) still work the old way:
        Capture (D0) -> takes a photo and POSTs it to /frame on the phone
        Repeat  (D1) -> POST /cmd?a=repeat      Stop (D3) -> POST /cmd?a=stop
    - A hardware watchdog restarts the board if anything hangs for 30 s.

  The status LED stays on during Watch. Only the phone gateway can request images.

  USB Serial Monitor at 115200, Newline: SET aarav|DIRECT-gl-cam|your-password
  Use the actual network shown by Glimpse. Saved USB settings override optional secrets.h.
*/

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include "esp_camera.h"
#include "esp_task_wdt.h"
#include "img_converters.h"

#include "Config.h"
#define FW_VERSION "2.5.0"

// ---------------------------------------------------------------------------
// Settings you might want to change
// ---------------------------------------------------------------------------
#define PHONE_PORT        8080    // the Glimpse app's server on the phone
#define HELLO_EVERY_MS    20000   // check in with the phone this often
#define WIFI_ATTEMPT_MS   12000   // time to wait for each network before trying the next
#define HTTP_TIMEOUT_MS   3000    // for hello / wired-button requests to the phone
#define WDT_TIMEOUT_S     30      // restart if the main loop hangs this long
#define JPEG_QUALITY      9       // high detail, lower numbers create larger JPEGs
#define XCLK_MHZ          20
#define ZOOM_JPEG_QUALITY 12      // /zoom (screen re-shot): full resolution but kept to ~200-350 KB so it sends in time
#define FLIP_VERTICAL     0       // 1 = turn the picture upside down (match V-Flip in CameraWebServer)
#define MIRROR            0       // 1 = mirror left/right (match H-Mirror in CameraWebServer)
#define LOW_POWER_WIFI    0       // 1 = Wi-Fi power saving (longer battery, slower capture)
#define USE_LED           1       // orange LED: blinks while connecting, flashes on capture

// ---------------------------------------------------------------------------
// Pins (XIAO ESP32-S3 Sense)
// ---------------------------------------------------------------------------
static const int PIN_LED     = 21;   // user LED, active LOW
static const int PIN_CAPTURE = 1;    // D0
static const int PIN_REPEAT  = 2;    // D1
static const int PIN_STOP    = 4;    // D3

#define CAM_PIN_PWDN   -1
#define CAM_PIN_RESET  -1
#define CAM_PIN_XCLK   10
#define CAM_PIN_SIOD   40
#define CAM_PIN_SIOC   39
#define CAM_PIN_Y9     48
#define CAM_PIN_Y8     11
#define CAM_PIN_Y7     12
#define CAM_PIN_Y6     14
#define CAM_PIN_Y5     16
#define CAM_PIN_Y4     18
#define CAM_PIN_Y3     17
#define CAM_PIN_Y2     15
#define CAM_PIN_VSYNC  38
#define CAM_PIN_HREF   47
#define CAM_PIN_PCLK   13

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static const WifiNet NETWORKS[] = {
  { profile.ssid, profile.pass },
#if defined(WIFI_SSID_2) && defined(WIFI_PASSWORD_2)
  { WIFI_SSID_2, WIFI_PASSWORD_2 },
#endif
};
static const int NETWORK_COUNT = sizeof(NETWORKS) / sizeof(NETWORKS[0]);

static WebServer server(80);
static bool      cameraOk = false;
static uint16_t  sensorPid = 0;
static uint32_t  captures = 0, captureErrors = 0, wifiConnects = 0;
static bool recoveryMode = false;
static bool limitToUXGA = false;
static bool softwareJpeg = false;
static camera_fb_t converted = {};
static const char *frameResult = "untested";
static const char *cameraPath() {
  return softwareJpeg ? "rgb565" : recoveryMode ? "safe-jpeg" : "jpeg";
}
static uint32_t lastInitAt = 0;
static esp_err_t lastInitError = ESP_OK;
static int       jpegQuality = JPEG_QUALITY;
static uint32_t  lastHelloAt = 0;
static int       lastHelloCode = 0;
static uint16_t  lastWidth = 0, lastHeight = 0;
static uint32_t  lastJpegBytes = 0;
static String    currentSsid;
static framesize_t maxSize  = FRAMESIZE_UXGA;   // the sensor's biggest size (camera is started at this)
static framesize_t workSize = FRAMESIZE_UXGA;   // size for normal photos and watch mode

// Text metering state (see "Text metering" below).
enum { METER_AUTO = 0, METER_TEXT = 1 };
static int meterMode = METER_AUTO;
static int roiX0 = 0, roiY0 = 0, roiX1 = 1000, roiY1 = 1000;   // region to meter, per-mille of the frame
static uint32_t roiSetAt = 0;
static int manAec = 300;      // manual exposure time (sensor lines, 1..1200)
static int manGain = 0;       // manual analog gain (0..30); only used when exposure time is maxed out
#define AEC_MIN 2
#define AEC_MAX 1200
#define GAIN_MAX 16

static RoiStats lastRoi;

// ---------------------------------------------------------------------------
// Watchdog (the API changed between esp32 core 2.x and 3.x)
// ---------------------------------------------------------------------------
static void watchdogBegin() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms     = WDT_TIMEOUT_S * 1000;
  cfg.idle_core_mask = 0;          // watch only our own task
  cfg.trigger_panic  = true;       // restart the chip when it fires
  // The core may already have started the task watchdog: reconfigure it, or start it.
  if (esp_task_wdt_reconfigure(&cfg) != ESP_OK) {
    esp_task_wdt_init(&cfg);
  }
#else
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
#endif
  esp_task_wdt_add(NULL);          // watch the task running setup() and loop()
}

static inline void feed() { esp_task_wdt_reset(); }

// ---------------------------------------------------------------------------
// LED
// ---------------------------------------------------------------------------
static void led(bool on) {
#if USE_LED
  digitalWrite(PIN_LED, on ? LOW : HIGH);
#endif
}

// ---------------------------------------------------------------------------
// Camera
// ---------------------------------------------------------------------------
static framesize_t maxFrameSizeFor(uint16_t pid) {
  switch (pid) {
    case OV5640_PID: return FRAMESIZE_QSXGA;   // 2560x1920
    case OV3660_PID: return FRAMESIZE_QXGA;    // 2048x1536
    default:         return FRAMESIZE_UXGA;    // 1600x1200 (OV2640)
  }
}

static const char *sensorName(uint16_t pid) {
  switch (pid) {
    case OV2640_PID: return "OV2640";
    case OV3660_PID: return "OV3660";
    case OV5640_PID: return "OV5640";
    default:         return "unknown";
  }
}

static esp_err_t cameraStart(framesize_t size) {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer   = LEDC_TIMER_0;
  c.pin_d0 = CAM_PIN_Y2;  c.pin_d1 = CAM_PIN_Y3;  c.pin_d2 = CAM_PIN_Y4;  c.pin_d3 = CAM_PIN_Y5;
  c.pin_d4 = CAM_PIN_Y6;  c.pin_d5 = CAM_PIN_Y7;  c.pin_d6 = CAM_PIN_Y8;  c.pin_d7 = CAM_PIN_Y9;
  c.pin_xclk     = CAM_PIN_XCLK;
  c.pin_pclk     = CAM_PIN_PCLK;
  c.pin_vsync    = CAM_PIN_VSYNC;
  c.pin_href     = CAM_PIN_HREF;
  c.pin_sccb_sda = CAM_PIN_SIOD;
  c.pin_sccb_scl = CAM_PIN_SIOC;
  c.pin_pwdn     = CAM_PIN_PWDN;
  c.pin_reset    = CAM_PIN_RESET;
  c.xclk_freq_hz = (softwareJpeg ? 10 : XCLK_MHZ) * 1000000;
  c.pixel_format = softwareJpeg ? PIXFORMAT_RGB565 : PIXFORMAT_JPEG;
  c.frame_size   = size;
  c.jpeg_quality = jpegQuality;
  // One buffer, filled only when empty: we throw away the (old) waiting frame
  // and take the next one, so every /capture is a fresh photo.
  c.fb_count     = 1;
  c.fb_location  = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  c.grab_mode    = CAMERA_GRAB_WHEN_EMPTY;
  lastInitError = esp_camera_init(&c);
  if (lastInitError != ESP_OK)
    Serial.printf("Camera init failed: 0x%x, PSRAM %u, clock %d MHz\n", (unsigned)lastInitError, (unsigned)ESP.getFreePsram(), c.xclk_freq_hz/1000000);
  return lastInitError;
}

static const char *sizeLabel(framesize_t size) {
  if (size==FRAMESIZE_VGA) return "640x480";
  if (size==FRAMESIZE_QVGA) return "320x240";
  if (size==FRAMESIZE_SVGA) return "800x600";
  return size==FRAMESIZE_QSXGA ? "2560x1920" : size==FRAMESIZE_QXGA ? "2048x1536" : "1600x1200";
}

// Budget camera and Watch allocations independently of the driver's JPEG buffer.
static bool fitsPsram(size_t bytes) {
  constexpr size_t reserve = 1024u * 1024u;
  size_t available = ESP.getFreePsram();
  return psramFound() && available >= reserve && bytes <= available - reserve &&
         bytes <= ESP.getMaxAllocPsram();
}

static uint8_t *photoAlloc(size_t bytes) {
  return fitsPsram(bytes) ? static_cast<uint8_t *>(ps_malloc(bytes)) : nullptr;
}

static bool allowLargeFrame(framesize_t target) {
  if (target != FRAMESIZE_QXGA && target != FRAMESIZE_QSXGA) return false;
  // Conservative allowance for a JPEG, quarter-scale Watch buffers and a burst copy.
  const size_t pixels = size_t(resolution[target].width) * resolution[target].height;
  return fitsPsram(pixels + 256u * 1024u);
}

static bool cameraInit() {
  lastInitAt = millis();
  sensorPid = 0;
  if (!psramFound()) {
    Serial.println("No PSRAM. Enable OPI PSRAM. Trying a small DRAM frame.");
    recoveryMode = true;
  }
  jpegQuality = recoveryMode ? 20 : limitToUXGA ? 16 : JPEG_QUALITY;
  workSize = maxSize = (!psramFound() || softwareJpeg) ? FRAMESIZE_QVGA :
                       recoveryMode ? FRAMESIZE_VGA : FRAMESIZE_UXGA;
  if (cameraStart(workSize) != ESP_OK) return false;
  sensor_t *s = esp_camera_sensor_get();
  if (!s) { esp_camera_deinit(); lastInitError = ESP_FAIL; return false; }
  sensorPid = s->id.PID;
  // Use a fixed 4:3 size throughout capture, with no digital zoom or crop.
  const framesize_t target = maxFrameSizeFor(sensorPid);
  if (!recoveryMode && !limitToUXGA && allowLargeFrame(target)) {
    esp_camera_deinit();
    if (cameraStart(target) == ESP_OK) {
      workSize = maxSize = target;
    } else {
      limitToUXGA = true;
      jpegQuality = 16;
      if (cameraStart(workSize) != ESP_OK) return false;
    }
    s = esp_camera_sensor_get();
    if (!s || s->id.PID != sensorPid) {
      esp_camera_deinit();
      lastInitError = ESP_FAIL;
      return false;
    }
  }
  // Keep the driver’s native tone, color and sharpness for both sensors.
  if (!recoveryMode) {
    s->set_vflip(s, FLIP_VERTICAL);
    s->set_hmirror(s, MIRROR);
  }
  Serial.printf("Camera ready: %s %s %s. Send TEST for frame check.\n", sensorName(sensorPid), sizeLabel(maxSize), cameraPath());
  return true;
}

// Requests are serialized by WebServer. Never return a converted JPEG to the camera driver.
static void releasePhoto(camera_fb_t *fb) {
  if (fb == &converted) {
    free(converted.buf);
    converted = {};
  } else if (fb) esp_camera_fb_return(fb);
}

static bool completeJpeg(const uint8_t *p, size_t n) {
  return p && n >= 4 && p[0]==0xff && p[1]==0xd8 && p[n-2]==0xff && p[n-1]==0xd9;
}

static camera_fb_t *takePhotoEx(bool fresh) {
  if (!cameraOk) { frameResult = "init-failed"; return nullptr; }
  if (fresh) {
    camera_fb_t *old = esp_camera_fb_get();
    if (!old) { frameResult = "flush-timeout"; captureErrors++; return nullptr; }
    esp_camera_fb_return(old);
    feed();
  }
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) { frameResult = "frame-timeout"; captureErrors++; return nullptr; }
  if (softwareJpeg) {
    uint8_t *out = nullptr;
    size_t len = 0;
    bool ok = fb->format==PIXFORMAT_RGB565 && fb->width==320 && fb->height==240 &&
              fb->buf && fb->len==320u*240u*2u && frame2jpg(fb, 80, &out, &len);
    esp_camera_fb_return(fb);
    if (!ok) { free(out); frameResult = "encode-failed"; captureErrors++; return nullptr; }
    converted.buf = out; converted.len = len; converted.format = PIXFORMAT_JPEG;
    converted.width = 320; converted.height = 240;
    fb = &converted;
  }
  if (fb->format != PIXFORMAT_JPEG || !completeJpeg(fb->buf, fb->len)) {
    releasePhoto(fb);
    frameResult = "bad-jpeg"; captureErrors++; return nullptr;
  }
  frameResult = "ok";
  lastWidth = fb->width; lastHeight = fb->height; lastJpegBytes = fb->len;
  captures++;
  return fb;
}

// ---------------------------------------------------------------------------
// Talking to the phone
// ---------------------------------------------------------------------------
static String phoneUrl(const String &path) {
  return "http://" + WiFi.gatewayIP().toString() + ":" + String(PHONE_PORT) + path;
}

static int postToPhone(const String &path, const uint8_t *data, size_t len, const char *type) {
  HTTPClient http;
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(phoneUrl(path))) return -1;
  http.addHeader("Content-Type", type);
  http.addHeader("X-Device-Id", profile.id);
  int code = http.POST(const_cast<uint8_t *>(data), len);
  http.end();
  return code;
}

static void sendHello() {

  String path = String("/hello?id=") + profile.id + "&ip=" + WiFi.localIP().toString() + "&rssi=" + String(WiFi.RSSI());
  path += String("&sensor=") + sensorName(sensorPid) + "&zoom=" + sizeLabel(maxSize)
      + "&camera=" + (cameraOk ? "1" : "0") + "&fw=" FW_VERSION;
  lastHelloCode = postToPhone(path, (const uint8_t *)profile.id, strlen(profile.id), "text/plain");
  lastHelloAt = millis();
  Serial.printf("Hello -> %d%s\n", lastHelloCode,
                lastHelloCode == 200 ? "" : "  (is the Glimpse app started on the phone?)");
}

// ---------------------------------------------------------------------------
// Wi-Fi
// ---------------------------------------------------------------------------
static bool tryNetwork(const WifiNet &n) {
  Serial.printf("Wi-Fi: joining \"%s\"...\n", n.ssid);
  WiFi.disconnect(false);
  delay(100);
  WiFi.begin(n.ssid, n.pass);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < WIFI_ATTEMPT_MS) {
    usbSetup();
    led(((millis() / 250) % 2) == 0);   // blink while connecting
    feed();
    delay(50);
  }
  led(false);
  if (WiFi.status() != WL_CONNECTED) return false;
  currentSsid = n.ssid;
  wifiConnects++;
  Serial.printf("Connected to \"%s\" in %lu ms. My IP %s, phone %s, signal %d dBm\n",
                n.ssid, (unsigned long)(millis() - t0), WiFi.localIP().toString().c_str(),
                WiFi.gatewayIP().toString().c_str(), (int)WiFi.RSSI());
  return true;
}

// Keeps trying every network until one works (feeding the watchdog meanwhile).
static void connectWifi() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(LOW_POWER_WIFI ? true : false);
  WiFi.setAutoReconnect(false);   // we handle reconnecting ourselves, across networks
  while (true) {
    for (int i = 0; i < NETWORK_COUNT; i++) {
      if (tryNetwork(NETWORKS[i])) {
        sendHello();
        return;
      }
    }
    Serial.println("Wi-Fi: no network found. Is the Glimpse app started (or the hotspot on)? Retrying...");
    for (int i = 0; i < 20; i++) { usbSetup(); feed(); delay(100); }
  }
}

// ---------------------------------------------------------------------------
// Web server
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Watch mode: judge every frame, auto-adjust exposure, keep the best one
// ---------------------------------------------------------------------------
static int currentAeLevel = 0;   // exposure level currently set on the sensor (-2..2)

// ---------------------------------------------------------------------------
// Text metering: expose for the SCREEN (or page), not for the room.
//
// The sensor's own auto exposure averages the whole picture. A laptop or phone
// screen in a dim room is a small, very bright patch, so auto exposure brightens
// for the dark room and the screen turns pure white: the text is gone before the
// phone ever sees it. In text mode we switch to manual exposure and steer it so
// the brightest part of the region of interest (the screen the phone found, or
// the whole picture) sits just below white. Converges in a few frames (<1 s).
// ---------------------------------------------------------------------------

static void applyManualExposure() {
  sensor_t *s = esp_camera_sensor_get();
  if (!s) return;
  s->set_exposure_ctrl(s, 0);
  s->set_gain_ctrl(s, 0);
  s->set_aec_value(s, manAec);
  s->set_agc_gain(s, manGain);
}

static void setMeter(int mode) {
  if (mode == meterMode) return;
  sensor_t *s = esp_camera_sensor_get();
  if (!s) return;
  meterMode = mode;
  if (mode == METER_TEXT) {
    applyManualExposure();
    Serial.printf("Metering: text (manual exposure %d, gain %d)\n", manAec, manGain);
  } else {
    s->set_exposure_ctrl(s, 1);
    s->set_gain_ctrl(s, 1);
    s->set_ae_level(s, currentAeLevel);
    Serial.println("Metering: auto");
  }
}

// "x0,y0,x1,y1" in per-mille. A missing or bad value means the whole picture.
static void parseRoi(const String &v) {
  int a, b, c, d;
  if (sscanf(v.c_str(), "%d,%d,%d,%d", &a, &b, &c, &d) == 4 && c - a >= 20 && d - b >= 20) {
    roiX0 = constrain(a, 0, 980); roiY0 = constrain(b, 0, 980);
    roiX1 = constrain(c, roiX0 + 20, 1000); roiY1 = constrain(d, roiY0 + 20, 1000);
  } else {
    roiX0 = roiY0 = 0; roiX1 = roiY1 = 1000;
  }
  roiSetAt = millis();
}

static RoiStats roiStats(const uint8_t *lum, int w, int h) {
  if (millis() - roiSetAt > 10000) { roiX0 = roiY0 = 0; roiX1 = roiY1 = 1000; }   // phone stopped updating it
  int x0 = roiX0 * w / 1000, x1 = max(x0 + 2, roiX1 * w / 1000), y0 = roiY0 * h / 1000, y1 = max(y0 + 2, roiY1 * h / 1000);
  x1 = min(x1, w); y1 = min(y1, h);
  uint32_t hist[256] = {0}; uint32_t n = 0; uint64_t sum = 0;
  for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) { uint8_t v = lum[y * w + x]; hist[v]++; sum += v; n++; }
  RoiStats r;
  if (!n) return r;
  uint32_t acc = 0; bool g01 = false, g50 = false, g995 = false;
  for (int v = 0; v < 256; v++) {
    acc += hist[v];
    if (!g01 && acc > n / 100) { r.p01 = v; g01 = true; }
    if (!g50 && acc > n / 2) { r.p50 = v; g50 = true; }
    if (!g995 && acc > n - n / 200) { r.p995 = v; g995 = true; }
  }
  uint32_t clip = 0; for (int v = 250; v < 256; v++) clip += hist[v];
  r.clipped = 100.0f * clip / n;
  r.spread = r.p995 - r.p01;
  r.mean = sum / n;
  return r;
}

static float gainMul(int g) { return 1.0f + g / 4.0f; }

// One step of the text exposure controller. Returns true if the exposure changed.
//  - Darkens fast (blown-out text is lost), brightens gently (at most 1.5x per step).
//  - Only call it on frames taken AFTER the last change took effect (see aeSettle): the sensor
//    applies a new exposure 1-2 frames late, and judging an old frame makes it overshoot.
//  - Stops brightening when brightening doesn't help (no screen in view: just a dark room),
//    and never goes far above the last exposure that suited the screen, so when you look back
//    at the screen it isn't blown out.
static float    lastStepP995 = 0;
static bool     raisedLast = false;
static int      stallCount = 0;
static int      goodAec = 0;          // last exposure that put the screen in range
static uint32_t goodAt = 0;

static bool textExposureStep(const RoiStats &r) {
  bool inRange = r.clipped <= 1.5f && r.p995 >= 195 && r.p995 <= 246;
  if (inRange) { goodAec = manAec; goodAt = millis(); }
  // Did the last brightening step actually brighten anything?
  if (raisedLast) stallCount = (r.p995 < lastStepP995 * 1.10f && r.clipped < 0.1f) ? stallCount + 1 : 0;
  lastStepP995 = r.p995;
  raisedLast = false;

  float f = 1.0f;
  if (r.clipped > 15.0f)      f = 0.35f;                        // badly blown out: cut hard
  else if (r.clipped > 1.5f)  f = 0.6f;
  else if (r.p995 > 246)      f = 0.85f;                        // right at the edge of white
  else if (r.p995 < 195)      f = min(1.5f, 228.0f / max(r.p995, 12));   // too dark: brighten towards ~228
  if (f > 0.93f && f < 1.07f) return false;
  if (f > 1.0f) {
    if (stallCount >= 2) return false;                          // brightening isn't helping: hold
    // Recently had the screen right: don't wander far above that (the screen probably left the view).
    if (goodAec > 0 && millis() - goodAt < 8000 && manAec >= goodAec * 3) return false;
  } else {
    stallCount = 0;
  }
  float ev = manAec * gainMul(manGain) * f;                     // wanted total exposure
  int aec = (int)ev, gain = 0;
  if (aec > AEC_MAX) {                                          // only use gain once the shutter is maxed out
    aec = AEC_MAX;
    gain = constrain((int)((ev / AEC_MAX - 1.0f) * 4.0f), 0, GAIN_MAX);
  }
  aec = constrain(aec, AEC_MIN, AEC_MAX);
  if (aec == manAec && gain == manGain) return false;
  raisedLast = f > 1.0f;
  manAec = aec; manGain = gain;
  applyManualExposure();
  return true;
}

// Frames to skip after an exposure change before judging again (the sensor applies it late).
#define AE_SETTLE_FRAMES 3
static int aeSettle = 0;

struct Watch {
  bool     on = false;
  uint32_t lastPoll = 0;        // the app polls /watch; we stop watching if it goes quiet
  float    sharp = 0, sharpMax = 0, motion = 99, clipped = 0, fps = 0;
  int      spread = 0, meanLum = 0;
  bool     ready = false;
  int      readyStreak = 0;
  uint32_t lastAeStep = 0, frames = 0, fpsSince = 0;
  uint8_t *best = nullptr;      // copy of the best recent JPEG
  size_t   bestLen = 0, bestCap = 0;
  uint16_t bestW = 0, bestH = 0;
  uint32_t bestAt = 0;
  float    bestScore = 0;
};
static Watch watch;
static uint8_t *rgbBuf = nullptr;
static uint8_t *lumCur = nullptr, *lumPrev = nullptr;
static int lumW = 0, lumH = 0;
static bool havePrev = false;
static int byteOrder = -1;        // RGB565 byte order from the decoder: -1 unknown, 0 big-endian, 1 little

static inline uint8_t lumOf(uint16_t px) {
  int r = ((px >> 11) & 31) * 255 / 31, g = ((px >> 5) & 63) * 255 / 63, b = (px & 31) * 255 / 31;
  return (uint8_t)((77 * r + 150 * g + 29 * b) >> 8);
}

// Decode the JPEG at 1/4 size into a greyscale buffer (e.g. 1600x1200 -> 400x300).
static bool decodeLum(camera_fb_t *fb) {
  int w = fb->width / 4, h = fb->height / 4;
  if (w != lumW || h != lumH) {
    free(rgbBuf); free(lumCur); free(lumPrev);
    rgbBuf = photoAlloc((size_t)w * h * 2);
    lumCur = photoAlloc((size_t)w * h);
    lumPrev = photoAlloc((size_t)w * h);
    if (!rgbBuf || !lumCur || !lumPrev) {
      free(rgbBuf); free(lumCur); free(lumPrev);
      rgbBuf = lumCur = lumPrev = nullptr;
      lumW = lumH = 0; return false;
    }
    lumW = w; lumH = h; havePrev = false;
  }
  if (!jpg2rgb565(fb->buf, fb->len, rgbBuf, JPG_SCALE_4X)) return false;
  if (byteOrder < 0) {
    // Work out the byte order once: the wrong one looks like noise (much more edge energy).
    long e0 = 0, e1 = 0;
    for (int y = 1; y < h; y += 3) for (int x = 1; x < w; x += 3) {
      int i = y * w + x, j = i - 1;
      e0 += abs(lumOf((rgbBuf[2*i] << 8) | rgbBuf[2*i+1]) - lumOf((rgbBuf[2*j] << 8) | rgbBuf[2*j+1]));
      e1 += abs(lumOf((rgbBuf[2*i+1] << 8) | rgbBuf[2*i]) - lumOf((rgbBuf[2*j+1] << 8) | rgbBuf[2*j]));
    }
    byteOrder = (e0 <= e1) ? 0 : 1;
  }
  for (int i = 0, n = w * h; i < n; i++) {
    uint16_t px = byteOrder == 0 ? (uint16_t)((rgbBuf[2*i] << 8) | rgbBuf[2*i+1]) : (uint16_t)((rgbBuf[2*i+1] << 8) | rgbBuf[2*i]);
    lumCur[i] = lumOf(px);
  }
  return true;
}

// Rank the reduced preview only. The JPEG sent to the app is never re-encoded.
// Count steep, local transitions in either polarity (paper or dark-mode screen).
// Cap strong edges so one bezel cannot dominate a whole page of small letters.
static float textDetail(const uint8_t *lum, int w, int h) {
  if (!lum || w < 5 || h < 5) return -1.0f;
  uint32_t energy = 0, weights = 0;
  for (int y = 2; y < h-2; ++y) {
    const uint8_t *row = lum + y*w;
    for (int x = 2; x < w-2; ++x) {
      const uint8_t *v = row + x;
      int dx = abs(2*int(v[0]) - v[-1] - v[1]);
      int dy = abs(2*int(v[0]) - v[-w] - v[w]);
      int edge = dx > dy ? dx : dy;
      int weight = (x >= w/5 && x < w-w/5 && y >= h/5 && y < h-h/5) ? 2 : 1;
      weights += weight;
      if (edge <= 20) continue;
      int contrast = abs(int(v[-1])-v[1]) + abs(int(v[-w])-v[w]);
      // Include narrow strokes even when both neighbors have the same color.
      if (contrast < 12 && edge < 48) continue;
      energy += weight * (edge > 100 ? 80 : edge-20);
    }
  }
  return float(energy)/weights;
}

static float burstDetail(camera_fb_t *fb) {
  if (fb->width != resolution[workSize].width || fb->height != resolution[workSize].height)
    return -1.0f;
  if (!decodeLum(fb)) return -1.0f;
  return textDetail(lumCur, lumW, lumH);
}

static void watchKeepBest(camera_fb_t *fb, float score) {
  if (fb->len > watch.bestCap) {
    watch.bestLen=0;
    free(watch.best);
    watch.best = photoAlloc(fb->len + 32768);
    watch.bestCap = watch.best ? fb->len + 32768 : 0;
  }
  if (!watch.best) return;
  memcpy(watch.best, fb->buf, fb->len);
  watch.bestLen = fb->len; watch.bestW = fb->width; watch.bestH = fb->height;
  watch.bestAt = millis(); watch.bestScore = score;
}

static void stopWatching() {
  watch.on=false; watch.ready=false;
  free(watch.best); watch.best=nullptr;
  watch.bestCap=0; watch.bestLen=0; watch.bestScore=0; watch.bestAt=0;
  led(false);
}

static void watchStep() {
  if (!watch.on || !cameraOk) return;
  if (millis() - watch.lastPoll > 15000) {          // the app stopped watching: save power
    stopWatching();
    Serial.println("Watch mode off (the app stopped asking)");
    return;
  }
  // Background monitoring must never wait for a new frame while HTTP requests queue.
  if (!esp_camera_available_frames()) return;
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) return;
  if (fb->format != PIXFORMAT_JPEG || !decodeLum(fb)) { esp_camera_fb_return(fb); return; }
  int w = lumW, h = lumH, n = w * h;

  // Exposure: histogram, spread (p1..p99), clipped highlights, mean.
  uint32_t hist[256] = {0}; uint64_t sum = 0;
  for (int i = 0; i < n; i++) { hist[lumCur[i]]++; sum += lumCur[i]; }
  int lo = 0, hi = 255; uint32_t acc = 0;
  for (int v = 0; v < 256; v++) { acc += hist[v]; if (acc > n / 100) { lo = v; break; } }
  acc = 0;
  for (int v = 255; v >= 0; v--) { acc += hist[v]; if (acc > n / 100) { hi = v; break; } }
  uint32_t clippedPx = 0; for (int v = 250; v < 256; v++) clippedPx += hist[v];
  watch.spread = hi - lo; watch.meanLum = sum / n; watch.clipped = 100.0f * clippedPx / n;

  // In text mode, judge exposure (and sharpness) on the screen/page region only.
  bool textMode = meterMode == METER_TEXT;
  if (textMode) lastRoi = roiStats(lumCur, w, h);
  int sx0 = 1, sx1 = w - 1, sy0 = 1, sy1 = h - 1;
  if (textMode) {
    sx0 = max(1, roiX0 * w / 1000); sx1 = min(w - 1, max(sx0 + 4, roiX1 * w / 1000));
    sy0 = max(1, roiY0 * h / 1000); sy1 = min(h - 1, max(sy0 + 4, roiY1 * h / 1000));
  }

  // Sharpness: average edge strength (Laplacian). Blur from focus or movement lowers it.
  uint64_t lap = 0; uint32_t cnt = 0;
  for (int y = sy0; y < sy1; y += 1) for (int x = sx0; x < sx1; x += 2) {
    int i = y * w + x;
    lap += abs(4 * lumCur[i] - lumCur[i-1] - lumCur[i+1] - lumCur[i-w] - lumCur[i+w]); cnt++;
  }
  watch.sharp = cnt ? (float)lap / cnt : 0;
  watch.sharpMax = max(watch.sharp, watch.sharpMax * 0.97f);      // slowly forget old peaks

  // Steadiness: how much the picture changed since the last frame.
  if (havePrev) {
    uint64_t d = 0; uint32_t m = 0;
    for (int i = 0; i < n; i += 7) { d += abs(lumCur[i] - lumPrev[i]); m++; }
    watch.motion = (float)d / m;
  }
  uint8_t *t = lumPrev; lumPrev = lumCur; lumCur = t; havePrev = true;
  if (watch.motion > 8.0f) stallCount = 0;   // the view changed a lot: brightening may help again

  // Good exposure = dark text clearly separated from the background. A bright white page is fine;
  // a washed-out screen (everything pale) is not.
  bool exposureOk = textMode
      ? (lastRoi.clipped < 3.0f && lastRoi.spread >= 40 && lastRoi.p995 >= 110)
      : (watch.spread >= 80 && watch.meanLum > 35 && watch.clipped < 40.0f);
  bool steady = watch.motion < 4.0f;
  bool sharp = watch.sharp >= 0.80f * watch.sharpMax && watch.sharp > 3.0f;
  bool good = exposureOk && steady && sharp;
  watch.readyStreak = good ? watch.readyStreak + 1 : 0;
  watch.ready = watch.readyStreak >= 2;                           // good for 2 frames in a row
  float score = watch.sharp * (exposureOk ? 1.0f : 0.5f) * (steady ? 1.0f : 0.5f);
  if (good && (score >= watch.bestScore || millis() - watch.bestAt > 1500)) watchKeepBest(fb, score);
  esp_camera_fb_return(fb);

  // Text mode: steer manual exposure so the screen/page sits just below white.
  // Every ~2 frames, because a new exposure only shows up a frame later.
  if (textMode) {
    if (aeSettle > 0) {
      aeSettle--;
    } else {
      if (textExposureStep(lastRoi)) {
        aeSettle = AE_SETTLE_FRAMES;
        watch.readyStreak = 0; watch.ready = false;
        Serial.printf("Watch: text exposure %d gain %d (screen clipped %.1f%%, p99.5 %d)\n",
                      manAec, manGain, lastRoi.clipped, lastRoi.p995);
      }
      watch.lastAeStep = millis();
    }
  } else
  // Auto exposure for screens: too many white-clipped pixels -> darker; too dark -> brighter.
  if (millis() - watch.lastAeStep > 700) {
    int target = currentAeLevel;
    if (watch.spread < 80 && watch.clipped > 4.0f && currentAeLevel > -2) target--;   // washed out
    else if (watch.meanLum < 60 && watch.clipped < 0.5f && currentAeLevel < 1) target++;
    if (target != currentAeLevel) {
      bool darker = target < currentAeLevel;
      sensor_t *s = esp_camera_sensor_get();
      if (s) s->set_ae_level(s, target);
      currentAeLevel = target;
      watch.readyStreak = 0; watch.ready = false;
      Serial.printf("Watch: exposure %s to %d (clipped %.1f%%, mean %d)\n",
                    darker ? "down" : "up", target, watch.clipped, watch.meanLum);
    }
    watch.lastAeStep = millis();
  }
  watch.frames++;
  if (millis() - watch.fpsSince >= 2000) {
    watch.fps = watch.frames * 1000.0f / (millis() - watch.fpsSince);
    watch.frames = 0; watch.fpsSince = millis();
  }
}

static void handleWatch() {
  if (!phoneOnly()) return;
  if (!cameraOk || recoveryMode) {
    server.send(200, "application/json", "{\"on\":false,\"ready\":false,\"zoom\":false}");
    return;
  }
  if (server.hasArg("on")) {
    bool on = server.arg("on") != "0";
    if (on && !watch.on) { watch.sharpMax = 0; watch.bestAt = 0; watch.bestScore = 0; watch.fpsSince = millis(); Serial.println("Watch mode on"); }
    watch.on = on;
    if (!on) stopWatching(); else led(true);
  }
  // meter=text: expose for the screen/page (roi=x0,y0,x1,y1 per-mille, from the phone's screen finder).
  if (server.hasArg("meter")) setMeter(server.arg("meter") == "text" ? METER_TEXT : METER_AUTO);
  if (server.hasArg("roi")) parseRoi(server.arg("roi"));
  watch.lastPoll = millis();
  char json[480];
  snprintf(json, sizeof(json),
           "{\"on\":%s,\"ready\":%s,\"sharp\":%.1f,\"sharp_max\":%.1f,\"motion\":%.1f,\"spread\":%d,"
           "\"clipped\":%.1f,\"mean\":%d,\"ae\":%d,\"fps\":%.1f,\"best_age_ms\":%lu,"
           "\"meter\":\"%s\",\"aec\":%d,\"gain\":%d,\"roi_clipped\":%.1f,\"roi_p995\":%d,\"roi_spread\":%d,\"zoom\":true}",
           watch.on ? "true" : "false", watch.ready ? "true" : "false", watch.sharp, watch.sharpMax, watch.motion,
           watch.spread, watch.clipped, watch.meanLum, currentAeLevel, watch.fps,
           (unsigned long)(watch.bestLen ? millis() - watch.bestAt : 0),
           meterMode == METER_TEXT ? "text" : "auto", manAec, manGain, lastRoi.clipped, lastRoi.p995, lastRoi.spread);
  server.send(200, "application/json", json);
}

// Sends a JPEG to the phone. If the Wi-Fi is slower than the camera, the send
// buffer fills up and write() returns 0 (the library may print "errno 12, Out of
// memory"). That only means "wait a moment", so keep trying for up to 8 s.
static size_t writeAll(WiFiClient &client, const uint8_t *data, size_t len) {
  const uint8_t *p = data;
  size_t left = len;
  uint32_t lastProgress = millis();
  while (left > 0 && client.connected() && millis() - lastProgress < 8000) {
    // Big writes: small ones made the board send at only ~150 KB/s.
    size_t n = client.write(p, left > 16384 ? 16384 : left);
    if (n == 0) {
      delay(1);
    } else {
      p += n;
      left -= n;
      lastProgress = millis();
    }
    feed();
  }
  return left;
}

static uint32_t lastTransferMs = 0;
static bool incompleteTransfer = false;
static size_t sendJpeg(const uint8_t *data, size_t len) {
  uint32_t started = millis();
  server.sendHeader("X-Device-Id", profile.id);
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(len);
  server.send(200, "image/jpeg", "");
  WiFiClient client = server.client();
  client.setNoDelay(true);   // send right away instead of batching small packets
  size_t remaining = writeAll(client, data, len);
  lastTransferMs = millis() - started;
  incompleteTransfer = remaining != 0;
  return remaining;
}

// Only restart after releasing all driver-owned frames. Do not loop on a disconnected sensor.
static bool recoverCamera() {
  if (!cameraOk && recoveryMode && millis() - lastInitAt < 5000) return false;
  stopWatching();
  if (cameraOk) esp_camera_deinit();
  free(rgbBuf); free(lumCur); free(lumPrev);
  rgbBuf = lumCur = lumPrev = nullptr;
  lumW = lumH = 0;
  // Change paths after a failed VGA request. Cycle back if raw capture also fails.
  softwareJpeg = recoveryMode && !softwareJpeg && psramFound() && sensorPid == OV3660_PID;
  if (!recoveryMode && (workSize == FRAMESIZE_QXGA || workSize == FRAMESIZE_QSXGA)) {
    limitToUXGA = true;
  } else {
    recoveryMode = true;
  }
  meterMode = METER_AUTO;
  currentAeLevel = 0;
  havePrev = false;
  feed();
  cameraOk = cameraInit();
  frameResult = cameraOk ? "untested" : "init-failed";
  return cameraOk;
}

// Single-frame response uses the original buffer even if a second allocation failed.
static void sendDirectFrame(camera_fb_t *fb, bool zoom) {
  if (fb) {
    if (zoom) {
      size_t len = fb->len;
      uint8_t hdr[] = {uint8_t(len >> 24), uint8_t(len >> 16), uint8_t(len >> 8), uint8_t(len)};
      server.sendHeader("X-Device-Id", profile.id);
      server.sendHeader("Cache-Control", "no-store");
      server.sendHeader("X-Frames", "1");
      server.setContentLength(len + 4);
      server.send(200, "application/octet-stream", "");
      WiFiClient client = server.client();
      if (!writeAll(client, hdr, 4)) writeAll(client, fb->buf, len);
    } else {
      sendJpeg(fb->buf, fb->len);
    }
    releasePhoto(fb);
  } else {
    server.send(503, "application/json", cameraOk ? "{\"error\":\"no JPEG after recovery\"}" :
                "{\"error\":\"sensor initialization failed; check OPI PSRAM and ribbon\"}");
  }
  led(false);
}

static void retryPhoto(bool zoom) {
  Serial.printf("Retry after %s on %s\n", frameResult, cameraPath());
  sendDirectFrame(recoverCamera() ? takePhotoEx(false) : nullptr, zoom);
}

// Explicit USB-only self-test. Discard all images locally, including before Wi-Fi setup.
static void testCameraUSB() {
  stopWatching();
  led(true);
  if (!cameraOk) cameraOk = cameraInit();
  for (int i=0; i<4; ++i) {
    feed();
    if (i && (!psramFound() || (recoveryMode && sensorPid!=OV3660_PID))) break;
    if (i) recoverCamera();
    led(true);
    camera_fb_t *fb = takePhotoEx(i==0);
    Serial.printf("TEST %s fw=" FW_VERSION " sensor=%s mode=%s size=%s result=%s init=0x%x psram=%u bytes=%u\n",
      fb ? "PASS" : "FAIL",sensorName(sensorPid),cameraPath(),sizeLabel(workSize),frameResult,
      (unsigned)lastInitError,(unsigned)ESP.getPsramSize(),fb ? (unsigned)fb->len : 0);
    if (fb) { releasePhoto(fb); break; }
  }
  led(false);
}

static bool dropFrames(int n) {
  for (int i = 0; i < n; i++) {
    camera_fb_t *f = esp_camera_fb_get();
    if (!f) return false;
    esp_camera_fb_return(f);
    feed();
  }
  return true;
}

// Text metering outside watch mode: a few quick frames to find the right exposure for the
// screen/page before the real photo. Usually 2-4 frames.
static bool convergeTextExposure(int maxFrames) {
  setMeter(METER_TEXT);
  if (!dropFrames(1)) return false;
  for (int i = 0; i < maxFrames; i++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) return false;
    bool ok = fb->format == PIXFORMAT_JPEG && decodeLum(fb);
    esp_camera_fb_return(fb);
    if (!ok) break;
    lastRoi = roiStats(lumCur, lumW, lumH);
    if (!textExposureStep(lastRoi)) break;   // settled
    if (!dropFrames(AE_SETTLE_FRAMES)) return false; // the next frames may still have the old exposure
  }
  Serial.printf("Text exposure settled: %d gain %d (clipped %.1f%%, p99.5 %d)\n",
                manAec, manGain, lastRoi.clipped, lastRoi.p995);
  return true;
}

// GET /zoom?n=1&q=12&exp=300&roi=x0,y0,x1,y1&meter=text
//   The "look closer" shot for reading a screen: switches to the sensor's FULL resolution,
//   lower JPEG compression, and takes n frames (exp = manual exposure for each frame;
//   without exp, text metering picks one, plus a darker safety frame). The phone lines the
//   frames up and averages them (less noise and screen moire), crops the screen and
//   straightens it.
//   Reply: application/octet-stream = for each frame, a 4-byte big-endian length + the JPEG.
static void handleZoom() {
  if (!phoneOnly()) return;
  uint32_t t0 = millis();
  sensor_t *s = esp_camera_sensor_get();
  if (!cameraOk || !s) { retryPhoto(true); return; }
  if (recoveryMode) {
    camera_fb_t *fb = takePhotoEx(true);
    if (fb) sendDirectFrame(fb, true); else retryPhoto(true);
    return;
  }
  led(true);
  int n = server.hasArg("n") ? constrain(server.arg("n").toInt(), 1, 4) : 1;
  int q = server.hasArg("q") ? constrain(server.arg("q").toInt(), 4, 30) : ZOOM_JPEG_QUALITY;
  if (server.hasArg("roi")) parseRoi(server.arg("roi"));
  if (sensorPid == OV3660_PID) q = max(q, jpegQuality);
  int exps[4]; int ne = 0;
  if (server.hasArg("exp")) {
    String v = server.arg("exp");
    int from = 0;
    while (ne < 4 && from < (int)v.length()) {
      int comma = v.indexOf(',', from);
      if (comma < 0) comma = v.length();
      int e = v.substring(from, comma).toInt();
      if (e > 0) exps[ne++] = constrain(e, AEC_MIN, AEC_MAX);
      from = comma + 1;
    }
  }
  int savedMeter = meterMode, savedAec = manAec, savedGain = manGain;
  if (ne == 0 && server.arg("meter") == "text") {
    if ((meterMode != METER_TEXT || !watch.on) && !convergeTextExposure(4)) { retryPhoto(true); return; }
    for (int i = 0; i < n; i++) exps[i] = manAec;
    if (n >= 3) exps[n - 1] = max(AEC_MIN, manAec * 6 / 10);   // safety frame in case the screen still clips
    ne = n;
    savedMeter = meterMode; savedAec = manAec; savedGain = manGain;
  }

  // Full resolution, finer JPEG.
  if (maxSize != workSize && s->set_framesize(s, maxSize) != 0) {
    Serial.println("Zoom switch failed. Falling back to normal capture.");
    maxSize = workSize;
    if (s->set_framesize(s, workSize) != 0) {
      retryPhoto(true);
      return;
    }
  }
  s->set_quality(s, q);
  if (!dropFrames(2)) { retryPhoto(true); return; }   // the first frames after a size change can be half old / corrupt

  uint8_t *bufs[4] = {nullptr, nullptr, nullptr, nullptr};
  size_t lens[4] = {0, 0, 0, 0};
  int got = 0, qNow = q;
  String expUsed;
  for (int i = 0; i < n; i++) {
    if (ne > 0) {
      int e = exps[min(i, ne - 1)];
      if (meterMode != METER_TEXT || e != manAec) {
        manAec = e; manGain = (i < ne && e == savedAec) ? savedGain : 0;
        meterMode = METER_TEXT;
        applyManualExposure();
        if (!dropFrames(AE_SETTLE_FRAMES)) break;
      }
    }
    camera_fb_t *fb = nullptr;
    for (int attempt = 0; attempt < 3 && !fb; attempt++) {
      fb = esp_camera_fb_get();
      if (!fb) break;
      if (fb && (fb->format != PIXFORMAT_JPEG || !completeJpeg(fb->buf,fb->len) || fb->width != resolution[maxSize].width || fb->height != resolution[maxSize].height)) { esp_camera_fb_return(fb); fb = nullptr; }
      if (!fb && qNow < 30) { qNow += 3; s->set_quality(s, qNow); dropFrames(1); }   // too detailed to fit: compress more
      feed();
    }
    if (!fb) break;
    uint8_t *copy = photoAlloc(fb->len);
    if (copy) {
      memcpy(copy, fb->buf, fb->len);
      bufs[got] = copy; lens[got] = fb->len; got++;
      if (expUsed.length()) expUsed += ",";
      expUsed += String(manAec);
      lastWidth = fb->width; lastHeight = fb->height; lastJpegBytes = fb->len;
      captures++;
    }
    esp_camera_fb_return(fb);
    feed();
  }

  // Back to normal photos and the exposure we had.
  if (maxSize != workSize && s->set_framesize(s, workSize) != 0) {
    stopWatching();
    esp_camera_deinit();
    cameraOk = cameraInit();
    s = esp_camera_sensor_get();
    if (!cameraOk || !s) {
      for (int i=0; i<got; ++i) free(bufs[i]);
      server.send(503,"application/json","{\"error\":\"camera recovery failed\"}");
      return;
    }
  }
  if (!got && maxSize != workSize) {
    Serial.println("Full-size burst failed. Using normal resolution until restart.");
    maxSize = workSize;
  }
  s->set_quality(s, jpegQuality);
  manAec = savedAec; manGain = savedGain;
  if (savedMeter == METER_TEXT) { meterMode = METER_TEXT; applyManualExposure(); }
  else { meterMode = METER_TEXT; setMeter(METER_AUTO); }
  uint32_t tFrames = millis() - t0;

  if (!got) {
    captureErrors++;
    retryPhoto(true);
    return;
  }
  size_t total = 0;
  for (int i = 0; i < got; i++) total += 4 + lens[i];
  server.sendHeader("X-Device-Id", profile.id);
  server.sendHeader("X-Glimpse-Sensor",sensorName(sensorPid));
  server.sendHeader("X-Frames", String(got));
  server.sendHeader("X-Exp", expUsed);
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(total);
  server.send(200, "application/octet-stream", "");
  WiFiClient client = server.client();
  client.setNoDelay(true);
  size_t left = 0;
  for (int i = 0; i < got; i++) {
    uint8_t hdr[4] = { (uint8_t)(lens[i] >> 24), (uint8_t)(lens[i] >> 16), (uint8_t)(lens[i] >> 8), (uint8_t)lens[i] };
    left += writeAll(client, hdr, 4);
    left += writeAll(client, bufs[i], lens[i]);
    free(bufs[i]);
  }
  Serial.printf("Zoom: %d frames %ux%u (exp %s, q %d), %u bytes. Frames took %lu ms, sending %lu ms%s\n",
                got, (unsigned)lastWidth, (unsigned)lastHeight, expUsed.c_str(), qNow, (unsigned)total,
                (unsigned long)tFrames, (unsigned long)(millis() - t0 - tFrames), left ? " (INCOMPLETE)" : "");
  led(false);
  dropFrames(1);   // flush a frame at the old size before watch mode decodes again
}

// GET /capture                 one fresh photo
// GET /capture?burst=3         compare text detail when extra frames fit the time budget
// GET /capture?ae=-2           exposure: -2 (darker, for screens) ... 0 (normal) ... +2 (brighter)
// A valid first frame takes priority over waiting for the rest of a burst.
static bool directCapture(uint32_t elapsed, size_t bytes) {
  return elapsed >= 650UL || bytes >= 384u*1024u ||
         incompleteTransfer || lastTransferMs >= 2500UL;
}

static bool extraFrameReady(uint32_t start) {
  uint32_t waitFrom = millis();
  while (millis()-start < 1250UL && millis()-waitFrom < 220UL) {
    if (esp_camera_available_frames()) return true;
    feed();
    delay(2);
  }
  return false;
}

static void handleCapture() {
  if (!phoneOnly()) return;
  uint32_t t0 = millis();
  led(true);

  if (!cameraOk) { retryPhoto(false); return; }
  if (recoveryMode) {
    camera_fb_t *fb = takePhotoEx(true);
    if (fb) sendDirectFrame(fb, false); else retryPhoto(false);
    return;
  }

  // Watch mode already has a good, checked frame from the last 2.5 s: send it instantly.
  if (server.hasArg("best") && watch.on && watch.bestLen && millis() - watch.bestAt < 2500) {
    uint32_t age = millis() - watch.bestAt;
    size_t left = sendJpeg(watch.best, watch.bestLen);
    Serial.printf("Capture: best watched frame (%ux%u, %u bytes, %lu ms old), sending took %lu ms%s\n",
                  (unsigned)watch.bestW, (unsigned)watch.bestH, (unsigned)watch.bestLen, (unsigned long)age,
                  (unsigned long)(millis() - t0), left ? " (INCOMPLETE)" : "");
    led(false);
    return;
  }

  // meter=text: expose for the screen/page (see "Text metering"), not for the room.
  if (server.hasArg("roi")) parseRoi(server.arg("roi"));
  if (cameraOk && server.arg("meter") == "text") {
    stallCount = 0;
    if ((!watch.on || meterMode != METER_TEXT) && !convergeTextExposure(4)) { retryPhoto(false); return; }
  } else if (cameraOk && meterMode == METER_TEXT && (!watch.on || !server.hasArg("best"))) {
    setMeter(METER_AUTO);
    if (!dropFrames(3)) { retryPhoto(false); return; }
  }

  // Exposure change requested by the app: apply it and let auto-exposure settle.
  if (server.hasArg("ae") && cameraOk && (!watch.on || !server.hasArg("best")) && meterMode == METER_AUTO) {
    int ae = constrain(server.arg("ae").toInt(), -2, 2);
    if (ae != currentAeLevel) {
      sensor_t *s = esp_camera_sensor_get();
      if (s) s->set_ae_level(s, ae);
      currentAeLevel = ae;
      for (int i = 0; i < 2; i++) {          // the fresh capture also discards a frame
        camera_fb_t *f = esp_camera_fb_get();
        if (!f) { retryPhoto(false); return; }
        esp_camera_fb_return(f);
        feed();
      }
      Serial.printf("Exposure level set to %d\n", ae);
    }
  }
  int burst = server.hasArg("burst") ? constrain(server.arg("burst").toInt(), 1, 5) : 1;

  // Keep at most one extra full JPEG. Stop early to leave time for Wi-Fi transfer.
  uint8_t *best = nullptr;
  size_t bestLen = 0, bestCap = 0;
  uint16_t bestW = 0, bestH = 0;
  float bestScore = -1.0f;
  int winner = 0;
  for (int i = 0; i < burst; ++i) {
    if (best && !extraFrameReady(t0)) break;
    camera_fb_t *fb = takePhotoEx(i == 0);
    if (!fb) break;
    if (burst == 1 || (!best && directCapture(millis()-t0, fb->len))) {
      sendDirectFrame(fb, false);
      return;
    }
    feed();
    float score = burstDetail(fb);
    feed();
    Serial.printf("Frame %d: %u bytes, text detail %.2f\n", i+1, (unsigned)fb->len, score);
    if (!best || score > bestScore) {
      // A failed preview allocation must never discard an otherwise valid shot.
      if (score < 0 || i+1 == burst || millis() - t0 >= 1250UL) {
        free(best);
        sendDirectFrame(fb, false);
        return;
      }
      if (fb->len > bestCap) {
        free(best);
        best = photoAlloc(fb->len);
        if (!best) { sendDirectFrame(fb, false); return; }
        bestCap = fb->len;
      }
      memcpy(best, fb->buf, fb->len);
      bestLen = fb->len;
      bestW = fb->width;
      bestH = fb->height;
      bestScore = score;
      winner = i+1;
    }
    releasePhoto(fb);
  }
  if (!best) {
    // A very detailed scene can overflow the sensor JPEG buffer. Try the same
    // resolution with slightly more compression before stepping down.
    if (jpegQuality < 12 && millis()-t0 < 5200UL) {
      sensor_t *sensor = esp_camera_sensor_get();
      if (sensor && sensor->set_quality(sensor, 12) == 0) {
        jpegQuality = 12;
        feed();
        camera_fb_t *retry = takePhotoEx(false);
        if (retry) { sendDirectFrame(retry, false); return; }
      }
    }
    retryPhoto(false);
    return;
  }
  lastWidth = bestW; lastHeight = bestH; lastJpegBytes = bestLen;
  frameResult = "ok";
  size_t left = sendJpeg(best, bestLen);
  Serial.printf("Capture: frame %d, detail %.2f, %u bytes, %lu ms%s\n", winner, bestScore,
                (unsigned)bestLen, (unsigned long)(millis()-t0), left ? " (INCOMPLETE)" : "");
  free(best);
  led(false);
}

static bool phoneOnly() {
  if (server.client().remoteIP()!=WiFi.gatewayIP() || lastHelloCode!=200) {
    server.send(403,"text/plain","Start Glimpse on the connected phone");
    return false;
  }
  return true;
}

static void handleStatus() {
  if (!phoneOnly()) return;
  String ssid=currentSsid;
  ssid.replace("\\","\\\\"); ssid.replace("\"","\\\"");
  char json[896];
  snprintf(json, sizeof(json),
           "{\"firmware\":\"" FW_VERSION "\",\"id\":\"%s\",\"ip\":\"%s\",\"ssid\":\"%s\",\"rssi\":%d,\"uptime_s\":%lu,"
           "\"camera\":%s,\"sensor\":\"%s\",\"zoom_size\":\"%s\",\"capture_size\":\"%s\",\"last_photo\":\"%ux%u\",\"last_photo_bytes\":%lu,"
           "\"transfer_ms\":%lu,\"incomplete\":%s,\"jpeg_quality\":%d,\"captures\":%lu,\"capture_errors\":%lu,\"wifi_connects\":%lu,\"last_hello\":%d,"
           "\"mode\":\"%s\",\"frame\":\"%s\",\"recovery\":%s,\"init_error\":%d,\"free_heap\":%lu,\"free_psram\":%lu}",
           profile.id, WiFi.localIP().toString().c_str(), ssid.c_str(), (int)WiFi.RSSI(),
           (unsigned long)(millis() / 1000), cameraOk ? "true" : "false", sensorName(sensorPid), sizeLabel(maxSize), sizeLabel(workSize),
           (unsigned)lastWidth, (unsigned)lastHeight, (unsigned long)lastJpegBytes,
           (unsigned long)lastTransferMs, incompleteTransfer ? "true" : "false",
           jpegQuality, (unsigned long)captures, (unsigned long)captureErrors, (unsigned long)wifiConnects, lastHelloCode,
           cameraPath(), frameResult, recoveryMode ? "true" : "false", (int)lastInitError, (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getFreePsram());
  server.send(200, "application/json", json);
}

// ---------------------------------------------------------------------------
// Optional wired buttons
// ---------------------------------------------------------------------------
#if USE_BUTTONS
static const int BUTTON_PINS[3] = { PIN_CAPTURE, PIN_REPEAT, PIN_STOP };
static bool lastPressed[3] = { false, false, false };
static uint32_t lastChange[3] = { 0, 0, 0 };

static void buttonPressed(int i) {
  if (i == 0) {
    led(true);
    camera_fb_t *fb = takePhotoEx(true);
    led(watch.on);
    if (!fb) { Serial.println("Button Capture: camera failed"); return; }
    int code = postToPhone("/frame", fb->buf, fb->len, "image/jpeg");
    Serial.printf("Button Capture: POST /frame (%u bytes) -> %d\n", (unsigned)fb->len, code);
    releasePhoto(fb);
  } else {
    const char *a = (i == 1) ? "repeat" : "stop";
    int code = postToPhone(String("/cmd?a=") + a, (const uint8_t *)a, strlen(a), "text/plain");
    Serial.printf("Button %s: POST /cmd -> %d\n", a, code);
  }
}

static void pollButtons() {
  for (int i = 0; i < 3; i++) {
    bool pressed = digitalRead(BUTTON_PINS[i]) == LOW;
    if (pressed != lastPressed[i] && millis() - lastChange[i] > 40) {   // 40 ms debounce
      lastChange[i] = millis();
      lastPressed[i] = pressed;
      if (pressed) buttonPressed(i);
    }
  }
}
#endif

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  loadProfile();
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2000) delay(10);   // give the Serial Monitor a moment
  Serial.printf("\nGlimpse " FW_VERSION " camera \"%s\" starting\n", profile.id);

  watchdogBegin();
#if USE_LED
  pinMode(PIN_LED, OUTPUT);
  led(false);
#endif
  while (!validProfile(profile)) {
    Serial.println("Glimpse setup: SET boardID|networkName|password (115200, Newline)");
    for(int i=0;i<100;i++){ usbSetup(); feed(); delay(50); }
  }
#if USE_BUTTONS
  for (int i = 0; i < 3; i++) pinMode(BUTTON_PINS[i], INPUT_PULLUP);
#endif

  if (!cameraOk) cameraOk = cameraInit();
  if (!cameraOk) frameResult = "init-failed";
  feed();
  connectWifi();

  server.on("/capture", HTTP_GET, handleCapture);
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/watch", HTTP_GET, handleWatch);
  server.on("/zoom", HTTP_GET, handleZoom);
  server.onNotFound([]() { server.send(404, "text/plain", "Glimpse camera: try /capture or /status"); });
  server.begin();
  Serial.printf("Ready: http://%s/capture\n", WiFi.localIP().toString().c_str());
}

void loop() {
  feed();
  usbSetup();
  if (WiFi.status() != WL_CONNECTED) {
    stopWatching();
    lastHelloCode=0;
    Serial.println("Wi-Fi lost, reconnecting");
    connectWifi();
  }
  if (!cameraOk && millis() - lastInitAt >= 10000 && recoverCamera()) sendHello();
  server.handleClient();
#if USE_BUTTONS
  if(lastHelloCode==200) pollButtons();
#endif
  if (millis() - lastHelloAt >= (lastHelloCode==200 ? HELLO_EVERY_MS : 3000UL)) sendHello();
  if (lastHelloCode!=200 && watch.on) stopWatching();
  watchStep();
  if (watch.on) led(true);
  delay(2);
}
