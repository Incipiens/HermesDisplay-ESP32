#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <Wire.h>
#include <Adafruit_NeoPixel.h>
#include <mbedtls/sha256.h>
#include <time.h>

#include "board_config.h"
#include "touch_cst816t.h"
#include "encoder.h"

namespace {

Board::Display gfx;
TouchCst816t touch;
TwoWire touchBus(0);
Adafruit_NeoPixel ring(Board::RingLedCount, Board::PinRingData, NEO_GRB + NEO_KHZ800);

WebServer http(Board::HttpPort);
WebSocketsServer events(Board::WebSocketPort);
Preferences prefs;

LGFX_Sprite* g_sprites[Board::MaxCards + 1] = {nullptr};
LGFX_Sprite* g_scratch = nullptr;
uint8_t g_poolSize = 0;

struct CardMeta {
  String id;
  String action;
  String label;
};

CardMeta g_cards[Board::MaxCards];
uint8_t g_cardCount = 0;
String g_deckId;
String g_deckTitle;
bool g_wrap = true;
bool g_slide = true;
uint32_t g_deckTimeoutMs = 0;
uint32_t g_deckShownAt = 0;
int g_index = 0;

String g_stagedDeck;

String g_deviceId;
String g_deviceName;
String g_timezone;
uint8_t  g_brightness = 70;
uint32_t g_seq = 0;

enum class Mode { Booting, Portal, Idle, Deck, Busy };
Mode g_mode = Mode::Booting;

uint32_t g_lastClockDraw = 0;

uint16_t parseColor(const char* hex, uint16_t fallback) {
  if (hex == nullptr) return fallback;
  if (*hex == '#') ++hex;
  if (strlen(hex) < 6) return fallback;
  char* end = nullptr;
  const long value = strtol(hex, &end, 16);
  if (end == hex) return fallback;
  const uint8_t r = (value >> 16) & 0xFF;
  const uint8_t g = (value >> 8) & 0xFF;
  const uint8_t b = value & 0xFF;
  return gfx.color565(r, g, b);
}

String blobPath(const String& sha) {
  return String(Board::BlobDir) + "/" + sha.substring(0, 32) + ".img";
}

bool blobExists(const String& sha) {
  if (sha.length() < 32) return false;
  return LittleFS.exists(blobPath(sha));
}

constexpr uint8_t kBacklightChannel = 0;

void setBacklight(uint8_t percent) {
  if (percent > 100) percent = 100;
  g_brightness = percent;
  const uint32_t duty = percent == 0 ? 0 : 12 + (uint32_t)percent * 243 / 100;
  ledcWrite(kBacklightChannel, duty);
}

void setRing(uint8_t r, uint8_t g, uint8_t b) {
  for (int i = 0; i < Board::RingLedCount; ++i) ring.setPixelColor(i, r, g, b);
  ring.show();
}

uint8_t wrapText(LGFX_Sprite* target, const String& text, int maxWidth, String* lines, uint8_t maxLines) {
  uint8_t count = 0;
  int start = 0;
  String current;

  while (start <= text.length() && count < maxLines) {
    int space = text.indexOf(' ', start);
    const bool last = (space < 0);
    const String word = last ? text.substring(start) : text.substring(start, space);

    const String candidate = current.length() ? current + " " + word : word;
    if (target->textWidth(candidate) <= maxWidth || current.length() == 0) {
      current = candidate;
    } else {
      lines[count++] = current;
      current = word;
    }

    if (last) break;
    start = space + 1;
  }

  if (count < maxLines && current.length()) lines[count++] = current;
  return count;
}

int drawWrapped(LGFX_Sprite* target, const String& text, int centreY, int maxWidth, uint8_t maxLines, int lineHeight) {
  String lines[6];
  if (maxLines > 6) maxLines = 6;
  const uint8_t count = wrapText(target, text, maxWidth, lines, maxLines);
  if (count == 0) return 0;

  int y = centreY - ((count - 1) * lineHeight) / 2;
  for (uint8_t i = 0; i < count; ++i) {
    target->drawString(lines[i], Board::ScreenWidth / 2, y);
    y += lineHeight;
  }
  return count * lineHeight;
}

void drawStatus(const String& title, const String& detail, uint16_t accent) {
  gfx.fillScreen(TFT_BLACK);
  gfx.setTextDatum(middle_center);
  gfx.setTextColor(accent, TFT_BLACK);
  gfx.setFont(&fonts::FreeSansBold12pt7b);
  gfx.drawString(title, Board::ScreenWidth / 2, 150);
  gfx.setTextColor(TFT_WHITE, TFT_BLACK);
  gfx.setFont(&fonts::FreeSans9pt7b);
  gfx.drawString(detail, Board::ScreenWidth / 2, 195);
  gfx.drawCircle(Board::ScreenWidth / 2, Board::ScreenHeight / 2,
                 Board::SafeRadius + 20, accent);
}

void drawIdle(bool force) {
  const uint32_t now = millis();
  if (!force && now - g_lastClockDraw < 1000) return;
  g_lastClockDraw = now;

  LGFX_Sprite* s = g_scratch;
  if (s == nullptr) return;

  s->fillScreen(TFT_BLACK);
  s->drawCircle(Board::ScreenWidth / 2, Board::ScreenHeight / 2, Board::SafeRadius + 22, gfx.color565(24, 32, 48));
  s->setTextDatum(middle_center);

  time_t raw = time(nullptr);
  struct tm local;
  localtime_r(&raw, &local);

  char clock[8];
  char date[32];
  const bool haveTime = raw > 1600000000;
  strftime(clock, sizeof(clock), "%H:%M", &local);
  strftime(date, sizeof(date), "%a %e %b", &local);

  s->setTextColor(TFT_WHITE);
  s->setFont(&fonts::FreeSansBold24pt7b);
  s->setTextSize(1.6f);
  s->drawString(haveTime ? clock : "--:--", Board::ScreenWidth / 2, 160);
  s->setTextSize(1.0f);

  s->setTextColor(gfx.color565(140, 150, 170));
  s->setFont(&fonts::FreeSans9pt7b);
  if (haveTime) s->drawString(date, Board::ScreenWidth / 2, 218);

  s->setTextColor(gfx.color565(80, 90, 110));
  s->drawString(g_deviceName, Board::ScreenWidth / 2, 252);
  s->drawString(WiFi.localIP().toString(), Board::ScreenWidth / 2, 276);

  s->pushSprite(&gfx, 0, 0);
}

void drawImageCard(LGFX_Sprite* target, const String& sha) {
  const String path = blobPath(sha);
  File file = LittleFS.open(path, "r");
  if (!file) {
    target->fillScreen(TFT_BLACK);
    target->setTextDatum(middle_center);
    target->setTextColor(gfx.color565(200, 80, 80));
    target->setFont(&fonts::FreeSans9pt7b);
    target->drawString("missing image", Board::ScreenWidth / 2, 180);
    return;
  }

  uint8_t magic[4] = {0};
  file.read(magic, sizeof(magic));
  file.close();

  target->fillScreen(TFT_BLACK);
  if (magic[0] == 0x89 && magic[1] == 'P') {
    target->drawPngFile(LittleFS, path.c_str(), 0, 0);
  } else {
    target->drawJpgFile(LittleFS, path.c_str(), 0, 0);
  }
}

void drawMetricCard(LGFX_Sprite* target, JsonObjectConst card) {
  const uint16_t bg = parseColor(card["bg"] | "#000000", TFT_BLACK);
  const uint16_t accent = parseColor(card["color"] | "#4FA3FF", gfx.color565(79, 163, 255));

  target->fillScreen(bg);
  target->drawCircle(Board::ScreenWidth / 2, Board::ScreenHeight / 2, Board::SafeRadius + 22, accent);
  target->setTextDatum(middle_center);

  const char* label = card["label"] | "";
  const char* value = card["value"] | "--";
  const char* unit = card["unit"] | "";
  const char* sub = card["sub"] | "";

  if (strlen(label)) {
    target->setFont(&fonts::FreeSansBold9pt7b);
    target->setTextColor(accent);
    target->drawString(label, Board::ScreenWidth / 2, 112);
  }

  target->setFont(&fonts::FreeSansBold24pt7b);
  target->setTextColor(TFT_WHITE);
  const int valueWidth = target->textWidth(value);
  float scale = 2.0f;
  while (scale > 0.8f && valueWidth * scale > Board::SafeRadius * 2 - 20) scale -= 0.1f;
  target->setTextSize(scale);
  target->drawString(value, Board::ScreenWidth / 2, 178);
  target->setTextSize(1.0f);

  if (strlen(unit)) {
    target->setFont(&fonts::FreeSans12pt7b);
    target->setTextColor(gfx.color565(150, 160, 180));
    target->drawString(unit, Board::ScreenWidth / 2, 232);
  }

  if (strlen(sub)) {
    target->setFont(&fonts::FreeSans9pt7b);
    target->setTextColor(gfx.color565(110, 120, 140));
    target->drawString(sub, Board::ScreenWidth / 2, 268);
  }
}

void drawTextCard(LGFX_Sprite* target, JsonObjectConst card) {
  const uint16_t bg = parseColor(card["bg"] | "#000000", TFT_BLACK);
  const uint16_t accent = parseColor(card["color"] | "#4FA3FF", gfx.color565(79, 163, 255));

  target->fillScreen(bg);
  target->drawCircle(Board::ScreenWidth / 2, Board::ScreenHeight / 2,
                     Board::SafeRadius + 22, accent);
  target->setTextDatum(middle_center);

  const String title = card["title"] | "";
  const String body  = card["body"] | "";

  int bodyCentre = 180;
  if (title.length()) {
    target->setFont(&fonts::FreeSansBold12pt7b);
    target->setTextColor(accent);
    drawWrapped(target, title, 122, Board::SafeRadius * 2 - 24, 2, 30);
    bodyCentre = 205;
  }

  if (body.length()) {
    target->setFont(&fonts::FreeSans12pt7b);
    target->setTextColor(TFT_WHITE);
    drawWrapped(target, body, bodyCentre, Board::SafeRadius * 2 - 20, 5, 28);
  }
}

void drawPositionPip(int index, int count) {
  if (count <= 1) return;
  const int y = 326;
  const int spacing = 14;
  const int total = (count - 1) * spacing;
  int x = Board::ScreenWidth / 2 - total / 2;
  for (int i = 0; i < count; ++i) {
    if (i == index) {
      gfx.fillCircle(x, y, 4, TFT_WHITE);
    } else {
      gfx.fillCircle(x, y, 2, gfx.color565(70, 78, 92));
    }
    x += spacing;
  }
}

void showCard(int newIndex, int direction) {
  if (newIndex < 0 || newIndex >= g_cardCount) return;
  LGFX_Sprite* next = g_sprites[newIndex];
  if (next == nullptr) return;

  if (direction == 0 || !g_slide || g_sprites[g_index] == nullptr) {
    next->pushSprite(&gfx, 0, 0);
  } else {
    LGFX_Sprite* current = g_sprites[g_index];
    constexpr int kSteps = 6;
    for (int step = 1; step <= kSteps; ++step) {
      const int offset = (Board::ScreenWidth * step) / kSteps;
      current->pushSprite(&gfx, -direction * offset, 0);
      next->pushSprite(&gfx, direction * (Board::ScreenWidth - offset), 0);
    }
  }

  g_index = newIndex;
  drawPositionPip(g_index, g_cardCount);
}

void emitEvent(const char* type, const char* extraKey = nullptr, const char* extraValue = nullptr) {
  JsonDocument doc;
  doc["v"] = 1;
  doc["seq"] = ++g_seq;
  doc["device"] = g_deviceId;
  doc["type"] = type;
  if (g_cardCount > 0 && g_index < g_cardCount) {
    doc["deck"] = g_deckId;
    doc["index"] = g_index;
    doc["card"] = g_cards[g_index].id;
    if (g_cards[g_index].action.length()) doc["action"] = g_cards[g_index].action;
    if (g_cards[g_index].label.length()) doc["label"] = g_cards[g_index].label;
  }
  if (extraKey != nullptr) doc[extraKey] = extraValue;

  String out;
  serializeJson(doc, out);
  events.broadcastTXT(out);
}

void clearDeck() {
  g_cardCount = 0;
  g_index = 0;
  g_deckId = "";
  g_deckTitle = "";
  g_deckTimeoutMs = 0;
  g_mode = Mode::Idle;
  setRing(0, 0, 0);
  drawIdle(true);
}

bool applyStagedDeck(String& error) {
  if (g_stagedDeck.length() == 0) {
    error = "no staged deck";
    return false;
  }

  JsonDocument doc;
  const DeserializationError parseError = deserializeJson(doc, g_stagedDeck);
  if (parseError) {
    error = parseError.c_str();
    return false;
  }

  JsonArrayConst cards = doc["cards"].as<JsonArrayConst>();
  if (cards.isNull() || cards.size() == 0) {
    error = "deck has no cards";
    return false;
  }

  g_mode = Mode::Busy;
  setRing(0, 0, 24);
  drawStatus("Rendering", String(cards.size()) + " cards", gfx.color565(79, 163, 255));

  uint8_t written = 0;
  for (JsonObjectConst card : cards) {
    if (written >= g_poolSize) break;
    LGFX_Sprite* target = g_sprites[written];
    if (target == nullptr) break;

    const String type = card["type"] | "text";
    if (type == "image") {
      drawImageCard(target, String(card["sha256"] | ""));
    } else if (type == "metric") {
      drawMetricCard(target, card);
    } else {
      drawTextCard(target, card);
    }

    const char* cardId = card["id"] | "";
    g_cards[written].id = strlen(cardId) ? String(cardId) : String(written);
    g_cards[written].action = String(card["action"] | "");
    const char* cardLabel = card["label"] | "";
    if (!strlen(cardLabel)) cardLabel = card["title"] | "";
    g_cards[written].label = String(cardLabel);
    ++written;
  }

  g_cardCount = written;
  g_deckId = String(doc["deck"] | "deck");
  g_deckTitle = String(doc["title"] | "");
  g_wrap = doc["wrap"] | true;
  g_slide = (String(doc["transition"] | "slide") == "slide");

  const uint32_t timeoutS = doc["timeout_s"] | 0;
  g_deckTimeoutMs = timeoutS * 1000UL;
  g_deckShownAt = millis();

  if (g_cardCount == 0) {
    error = "no renderable cards";
    clearDeck();
    return false;
  }

  g_index = 0;
  g_mode = Mode::Deck;
  setRing(0, 0, 0);
  g_sprites[0]->pushSprite(&gfx, 0, 0);
  drawPositionPip(0, g_cardCount);
  emitEvent("ready");
  return true;
}

void trimBlobCache() {
  File dir = LittleFS.open(Board::BlobDir);
  if (!dir || !dir.isDirectory()) return;

  uint16_t count = 0;
  File entry = dir.openNextFile();
  while (entry) {
    ++count;
    entry.close();
    entry = dir.openNextFile();
  }
  dir.close();

  if (count <= Board::MaxCachedBlobs) return;

  uint16_t toDelete = count - Board::MaxCachedBlobs;
  dir = LittleFS.open(Board::BlobDir);
  entry = dir.openNextFile();
  while (entry && toDelete > 0) {
    const String path = String(Board::BlobDir) + "/" + entry.name();
    entry.close();
    LittleFS.remove(path);
    --toDelete;
    entry = dir.openNextFile();
  }
  dir.close();
}

void sendJson(int code, const JsonDocument& doc) {
  String out;
  serializeJson(doc, out);
  http.send(code, "application/json", out);
}

void sendError(int code, const String& message) {
  JsonDocument doc;
  doc["ok"] = false;
  doc["error"] = message;
  sendJson(code, doc);
}

void handleHealth() {
  JsonDocument doc;
  doc["ok"] = true;
  doc["device"] = g_deviceId;
  doc["name"] = g_deviceName;
  doc["model"] = "crowpanel-1.46-rotary";
  doc["firmware"] = Board::FirmwareVersion;
  doc["ip"] = WiFi.localIP().toString();
  doc["rssi"] = WiFi.RSSI();
  doc["uptime_s"] = millis() / 1000;
  doc["brightness"] = g_brightness;
  doc["timezone"] = g_timezone;

  JsonObject screen = doc["screen"].to<JsonObject>();
  screen["width"] = Board::ScreenWidth;
  screen["height"] = Board::ScreenHeight;
  screen["shape"] = "round";
  screen["safe_radius"] = Board::SafeRadius;

  JsonObject limits = doc["limits"].to<JsonObject>();
  limits["max_cards"] = g_poolSize;
  limits["max_deck_bytes"] = Board::MaxDeckBytes;
  limits["max_blob_bytes"] = Board::MaxBlobBytes;

  JsonObject state = doc["state"].to<JsonObject>();
  state["mode"] = g_mode == Mode::Deck ? "deck" : (g_mode == Mode::Busy ? "busy" : "idle");
  state["deck"] = g_deckId;
  state["cards"] = g_cardCount;
  state["index"] = g_index;

  JsonObject memory = doc["memory"].to<JsonObject>();
  memory["free_psram"] = ESP.getFreePsram();
  memory["free_heap"] = ESP.getFreeHeap();
  memory["fs_used"] = LittleFS.usedBytes();
  memory["fs_total"] = LittleFS.totalBytes();

  sendJson(200, doc);
}

void handleDeck() {
  if (!http.hasArg("plain")) {
    sendError(400, "missing body");
    return;
  }
  const String body = http.arg("plain");
  if (body.length() > Board::MaxDeckBytes) {
    sendError(413, "deck too large");
    return;
  }

  JsonDocument doc;
  const DeserializationError parseError = deserializeJson(doc, body);
  if (parseError) {
    sendError(400, String("bad json: ") + parseError.c_str());
    return;
  }

  JsonArrayConst cards = doc["cards"].as<JsonArrayConst>();
  if (cards.isNull() || cards.size() == 0) {
    sendError(400, "deck has no cards");
    return;
  }
  if (cards.size() > g_poolSize) {
    sendError(400, String("too many cards (max ") + g_poolSize + ")");
    return;
  }

  JsonDocument response;
  response["ok"] = true;
  response["cards"] = cards.size();
  JsonArray missing = response["missing"].to<JsonArray>();

  for (JsonObjectConst card : cards) {
    const String type = card["type"] | "text";
    if (type != "image") continue;
    const String sha = card["sha256"] | "";
    if (sha.length() < 32) {
      sendError(400, "image card without sha256");
      return;
    }
    if (!blobExists(sha)) missing.add(sha);
  }

  g_stagedDeck = body;

  const bool showNow = doc["show"] | true;
  const bool ready = missing.size() == 0;
  response["staged"] = true;
  response["shown"] = false;

  if (showNow && ready) {
    String error;
    if (applyStagedDeck(error)) {
      response["shown"] = true;
    } else {
      sendError(500, error);
      return;
    }
  }

  sendJson(200, response);
}

struct {
  File file;
  mbedtls_sha256_context sha;
  size_t received;
  String expected;
  bool active;
  String error;
} g_upload;

void handleBlobUpload() {
  HTTPUpload& upload = http.upload();

  if (upload.status == UPLOAD_FILE_START) {
    g_upload.received = 0;
    g_upload.error = "";
    g_upload.active = false;
    g_upload.expected = http.header("X-Blob-Sha");
    g_upload.expected.toLowerCase();

    if (g_upload.expected.length() != 64) {
      g_upload.error = "X-Blob-Sha must be a 64-character hex digest";
      return;
    }

    LittleFS.mkdir(Board::BlobDir);
    g_upload.file = LittleFS.open(String(Board::BlobDir) + "/upload.tmp", "w");
    if (!g_upload.file) {
      g_upload.error = "cannot open temp file";
      return;
    }
    mbedtls_sha256_init(&g_upload.sha);
    mbedtls_sha256_starts(&g_upload.sha, 0);
    g_upload.active = true;

  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!g_upload.active) return;
    g_upload.received += upload.currentSize;
    if (g_upload.received > Board::MaxBlobBytes) {
      g_upload.error = "blob too large";
      g_upload.active = false;
      g_upload.file.close();
      return;
    }
    g_upload.file.write(upload.buf, upload.currentSize);
    mbedtls_sha256_update(&g_upload.sha, upload.buf, upload.currentSize);

  } else if (upload.status == UPLOAD_FILE_END) {
    if (!g_upload.active) return;
    g_upload.file.close();

    uint8_t digest[32];
    mbedtls_sha256_finish(&g_upload.sha, digest);
    mbedtls_sha256_free(&g_upload.sha);

    char hex[65];
    for (int i = 0; i < 32; ++i) sprintf(hex + i * 2, "%02x", digest[i]);
    hex[64] = '\0';

    const String tmp = String(Board::BlobDir) + "/upload.tmp";
    if (g_upload.expected != hex) {
      LittleFS.remove(tmp);
      g_upload.error = "sha256 mismatch";
      g_upload.active = false;
      return;
    }

    const String finalPath = blobPath(g_upload.expected);
    LittleFS.remove(finalPath);
    if (!LittleFS.rename(tmp, finalPath)) {
      LittleFS.remove(tmp);
      g_upload.error = "cannot commit blob";
    }
    g_upload.active = false;
    trimBlobCache();

  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    if (g_upload.active) {
      g_upload.file.close();
      mbedtls_sha256_free(&g_upload.sha);
      LittleFS.remove(String(Board::BlobDir) + "/upload.tmp");
    }
    g_upload.active = false;
    g_upload.error = "upload aborted";
  }
}

void handleBlobDone() {
  if (g_upload.error.length()) {
    sendError(400, g_upload.error);
    return;
  }
  JsonDocument doc;
  doc["ok"] = true;
  doc["sha256"] = g_upload.expected;
  doc["bytes"] = g_upload.received;
  sendJson(200, doc);
}

void handleShow() {
  String error;
  if (!applyStagedDeck(error)) {
    sendError(400, error);
    return;
  }
  JsonDocument doc;
  doc["ok"] = true;
  doc["cards"] = g_cardCount;
  sendJson(200, doc);
}

void handleBrightness() {
  JsonDocument doc;
  if (!http.hasArg("plain") || deserializeJson(doc, http.arg("plain"))) {
    sendError(400, "expected {\"value\": 0-100}");
    return;
  }
  const int value = doc["value"] | -1;
  if (value < 0 || value > 100) {
    sendError(400, "value must be 0-100");
    return;
  }
  setBacklight((uint8_t)value);
  prefs.putUChar("brightness", g_brightness);

  JsonDocument response;
  response["ok"] = true;
  response["brightness"] = g_brightness;
  sendJson(200, response);
}

void handleConfig() {
  JsonDocument doc;
  if (!http.hasArg("plain") || deserializeJson(doc, http.arg("plain"))) {
    sendError(400, "bad json");
    return;
  }
  if (doc["name"].is<const char*>()) {
    g_deviceName = String(doc["name"].as<const char*>());
    prefs.putString("name", g_deviceName);
  }
  if (doc["tz"].is<const char*>()) {
    g_timezone = String(doc["tz"].as<const char*>());
    prefs.putString("tz", g_timezone);
    setenv("TZ", g_timezone.c_str(), 1);
    tzset();
  }
  JsonDocument response;
  response["ok"] = true;
  response["name"] = g_deviceName;
  response["timezone"] = g_timezone;
  sendJson(200, response);
}

void handleClear() {
  clearDeck();
  JsonDocument doc;
  doc["ok"] = true;
  sendJson(200, doc);
}

void handleRoot() {
  String page = F("<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
                  "<style>body{font:15px system-ui;background:#0d1117;color:#c9d1d9;padding:2rem;max-width:34rem;margin:auto}"
                  "code{background:#161b22;padding:.1rem .3rem;border-radius:4px}h1{font-size:1.2rem}</style>"
                  "<h1>HermesDisplay</h1><p>This panel is a dumb screen. Push it a deck:</p>"
                  "<p><code>POST /deck</code> &middot; <code>POST /blob</code> &middot; "
                  "<code>POST /show</code> &middot; <code>GET /health</code></p><p>Device: <code>");
  page += g_deviceId;
  page += F("</code><br>Name: <code>");
  page += g_deviceName;
  page += F("</code><br>Events: <code>ws://");
  page += WiFi.localIP().toString();
  page += F(":81</code></p>");
  http.send(200, "text/html", page);
}

void moveBy(int delta) {
  if (g_mode != Mode::Deck || g_cardCount == 0) return;

  int target = g_index + delta;
  if (g_wrap) {
    while (target < 0) target += g_cardCount;
    target %= g_cardCount;
  } else {
    if (target < 0) target = 0;
    if (target >= g_cardCount) target = g_cardCount - 1;
  }
  if (target == g_index) return;

  g_deckShownAt = millis();
  showCard(target, delta > 0 ? 1 : -1);
  emitEvent("scroll");
}

void onSelect() {
  if (g_mode != Mode::Deck) {
    drawIdle(true);
    return;
  }
  g_deckShownAt = millis();
  setRing(0, 40, 20);
  emitEvent("select");
  delay(90);
  setRing(0, 0, 0);
}

void onBack() {
  if (g_mode == Mode::Deck) {
    emitEvent("back");
    clearDeck();
  }
}

void pollTouch() {
  static bool wasDown = false;
  static uint32_t downAt = 0;

  uint16_t x = 0;
  uint16_t y = 0;
  const bool down = touch.read(x, y);
  (void)x;
  (void)y;

  if (down && !wasDown) {
    downAt = millis();
  } else if (!down && wasDown) {
    const uint32_t held = millis() - downAt;
    if (held < 600) onSelect();
  }
  wasDown = down;
}

void powerUpPanel() {
  pinMode(Board::PinLcdRst, OUTPUT);
  digitalWrite(Board::PinLcdRst, HIGH);
  delay(10);
  digitalWrite(Board::PinLcdRst, LOW);
  delay(10);
  digitalWrite(Board::PinLcdRst, HIGH);

  touchBus.setPins(Board::PinTouchSda, Board::PinTouchScl);
  touchBus.begin();

  pinMode(Board::PinPowerLed, OUTPUT);
  digitalWrite(Board::PinPowerLed, LOW);

  pinMode(Board::PinPanelPower1, OUTPUT);
  digitalWrite(Board::PinPanelPower1, HIGH);
  pinMode(Board::PinPanelPower2, OUTPUT);
  digitalWrite(Board::PinPanelPower2, HIGH);

  pinMode(Board::PinRingPower, OUTPUT);
  digitalWrite(Board::PinRingPower, HIGH);
}

void allocateSprites() {
  for (uint8_t i = 0; i < Board::MaxCards + 1; ++i) {
    auto* sprite = new LGFX_Sprite(&gfx);
    sprite->setPsram(true);
    sprite->setColorDepth(16);
    if (sprite->createSprite(Board::ScreenWidth, Board::ScreenHeight) == nullptr) {
      delete sprite;
      break;
    }
    sprite->fillScreen(TFT_BLACK);
    g_sprites[i] = sprite;
  }

  uint8_t allocated = 0;
  while (allocated < Board::MaxCards + 1 && g_sprites[allocated] != nullptr) ++allocated;

  if (allocated == 0) return;
  g_scratch = g_sprites[allocated - 1];
  g_sprites[allocated - 1] = nullptr;
  g_poolSize = allocated - 1;
}

void startNetworking() {
  WiFiManager wm;
  wm.setConfigPortalTimeout(300);
  wm.setAPCallback([](WiFiManager* manager) {
    g_mode = Mode::Portal;
    setRing(20, 12, 0);
    drawStatus("Setup", manager->getConfigPortalSSID(), gfx.color565(255, 170, 40));
  });

  const String apName = "HermesDisplay-" + g_deviceId;
  drawStatus("Connecting", "Wi-Fi", gfx.color565(79, 163, 255));

  if (!wm.autoConnect(apName.c_str())) {
    drawStatus("Wi-Fi failed", "restarting", gfx.color565(220, 80, 80));
    delay(2500);
    ESP.restart();
  }

  setenv("TZ", g_timezone.c_str(), 1);
  tzset();
  configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");

  if (MDNS.begin(("hermesdisplay-" + g_deviceId).c_str())) {
    MDNS.addService(Board::ServiceType, "tcp", Board::HttpPort);
    MDNS.addServiceTxt(Board::ServiceType, "tcp", "id", g_deviceId);
    MDNS.addServiceTxt(Board::ServiceType, "tcp", "name", g_deviceName);
    MDNS.addServiceTxt(Board::ServiceType, "tcp", "model", "crowpanel-1.46-rotary");
    MDNS.addServiceTxt(Board::ServiceType, "tcp", "fw", Board::FirmwareVersion);
    MDNS.addServiceTxt(Board::ServiceType, "tcp", "ws", String(Board::WebSocketPort));
  }

  const char* headers[] = {"X-Blob-Sha"};
  http.collectHeaders(headers, 1);

  http.on("/", HTTP_GET, handleRoot);
  http.on("/health", HTTP_GET, handleHealth);
  http.on("/deck", HTTP_POST, handleDeck);
  http.on("/blob", HTTP_POST, handleBlobDone, handleBlobUpload);
  http.on("/show", HTTP_POST, handleShow);
  http.on("/brightness", HTTP_POST, handleBrightness);
  http.on("/config", HTTP_POST, handleConfig);
  http.on("/clear", HTTP_POST, handleClear);
  http.onNotFound([]() { sendError(404, "not found"); });
  http.begin();

  events.begin();
  events.onEvent([](uint8_t client, WStype_t type, uint8_t* payload, size_t length) {
    (void)payload;
    (void)length;
    if (type == WStype_CONNECTED) {
      JsonDocument doc;
      doc["v"] = 1;
      doc["type"] = "hello";
      doc["device"] = g_deviceId;
      doc["name"] = g_deviceName;
      doc["firmware"] = Board::FirmwareVersion;
      String out;
      serializeJson(doc, out);
      events.sendTXT(client, out);
    }
  });
}

} 

void setup() {
  Serial.begin(115200);
  delay(200);

  powerUpPanel();

  gfx.init();
  gfx.initDMA();
  gfx.setColor(0, 0, 0);
  gfx.fillScreen(TFT_BLACK);

  ledcSetup(kBacklightChannel, 5000, 8);
  ledcAttachPin(Board::PinBacklight, kBacklightChannel);

  ring.begin();
  ring.setBrightness(30);
  ring.clear();
  ring.show();

  Encoder::begin();

  prefs.begin("hermesdisp", false);

  uint8_t mac[6];
  WiFi.macAddress(mac);
  char id[7];
  sprintf(id, "%02X%02X%02X", mac[3], mac[4], mac[5]);
  g_deviceId = String(id);

  g_deviceName = prefs.getString("name", "Hermes Display");
  g_timezone = prefs.getString("tz", "GMT0BST,M3.5.0/1,M10.5.0");
  setBacklight(prefs.getUChar("brightness", 70));

  touch.begin(touchBus);

  if (!LittleFS.begin(true)) {
    drawStatus("Storage failed", "formatting", gfx.color565(220, 80, 80));
    delay(1500);
  }
  LittleFS.mkdir(Board::BlobDir);

  drawStatus("HermesDisplay", "starting", gfx.color565(79, 163, 255));
  allocateSprites();
  if (g_poolSize == 0) {
    drawStatus("PSRAM failed", "no card buffers", gfx.color565(220, 80, 80));
    delay(5000);
    ESP.restart();
  }

  if (digitalRead(Board::PinEncoderSw) == LOW) {
    drawStatus("Hold to reset", "release to keep Wi-Fi", gfx.color565(255, 170, 40));
    const uint32_t start = millis();
    while (digitalRead(Board::PinEncoderSw) == LOW && millis() - start < 3000) delay(50);
    if (millis() - start >= 3000) {
      WiFiManager wm;
      wm.resetSettings();
      drawStatus("Wi-Fi cleared", "restarting", gfx.color565(255, 170, 40));
      delay(1500);
      ESP.restart();
    }
  }

  startNetworking();

  Encoder::takeDetents();
  Encoder::takeShortPresses();
  Encoder::takeLongPresses();

  clearDeck();
  Serial.printf("HermesDisplay %s ready at %s (pool %u cards)\n", g_deviceId.c_str(), WiFi.localIP().toString().c_str(), g_poolSize);
}

void loop() {
  http.handleClient();
  events.loop();

  const int16_t detents = Encoder::takeDetents();
  if (detents != 0) moveBy(detents > 0 ? 1 : -1);

  if (Encoder::takeShortPresses() > 0) onSelect();
  if (Encoder::takeLongPresses() > 0) onBack();

  pollTouch();

  if (g_mode == Mode::Deck && g_deckTimeoutMs > 0 &&
      millis() - g_deckShownAt > g_deckTimeoutMs) {
    emitEvent("timeout");
    clearDeck();
  }

  if (g_mode == Mode::Idle) drawIdle(false);

  delay(5);
}
