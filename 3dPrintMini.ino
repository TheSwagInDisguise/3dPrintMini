// 3dPrintMini - one-printer Bambu Lab status display for ESP8266 "SmallTV" clocks.
// Reads status over your own network (LAN MQTT). It never sends print commands.
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <DNSServer.h>
#include <EEPROM.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <SPI.h>
#include <WiFiClientSecure.h>
#include <WiFiUdp.h>
#include <coredecls.h>
#include <time.h>
#include "mqtt.h"
#include "ui.h"
#include "models.h"

// SmallTV Ultra wiring. CLK = 14 and MOSI = 13 are the chip's hardware SPI pins.
#define PIN_DC 0
#define PIN_RST 2
#define PIN_BL 5

#define AP_NAME "3dPrintMini-Setup"
#define AP_PASS "3dprintmini"

struct Config {
  uint32_t magic;
  char ssid[33], pass[65], ip[16], code[24], serial[24], tz[48];
  uint8_t bright, rotation, invert, blLow;
  uint8_t night, nightFrom, nightTo, nightBright;   // hours 0-23
  uint8_t model;                                    // 0 = detect automatically
  uint8_t lock;                                     // 1 = settings page asks for a login
  uint32_t crc;
} cfg;
static_assert(offsetof(Config, model) == 222 && offsetof(Config, lock) == 223 && offsetof(Config, crc) == 224, "must stay readable by v2");
static const uint32_t MAGIC = 0x424D4E32;
// Kept after cfg so settings saved by older versions still load.
struct Login { uint32_t magic; char user[33], pass[65]; uint32_t crc; } login;
static const uint32_t LOGIN_MAGIC = 0x424D4C31;
struct Extra { uint32_t magic; uint8_t pulse, wake, keepDone, clock12; uint32_t crc; } extra;
static const uint32_t EXTRA_MAGIC = 0x424D5831;
// Minutes each result stays on screen before going back to idle.
static const uint16_t FOREVER = 0xFFFF;
struct Stay { uint32_t magic; uint16_t done, failed, cancelled, spare; uint32_t crc; } stay;
static const uint32_t STAY_MAGIC = 0x424D5431;

Adafruit_ST7789 tft(-1, PIN_DC, PIN_RST);
ESP8266WebServer web(80);
ESP8266HTTPUpdateServer updater;
DNSServer dns;
BearSSL::WiFiClientSecure tls;
BambuMqtt mqtt(tls);
PrinterState st;

bool apMode = false, online = false;
String networks, problem = "Not connected yet";
uint32_t apSince = 0, wifiLost = 0, nextTry = 0, rebootAt = 0, lastDraw = 0;
uint32_t retryWait = 5000, lastOnline = 0, endedAt = 0;

void panelRow(int x, int y, int w, uint16_t *px) {
  tft.startWrite();
  tft.setAddrWindow(x, y, w, 1);
  tft.writePixels(px, w);
  tft.endWrite();
}
void panelFill(int x, int y, int w, int h, uint16_t c) { tft.fillRect(x, y, w, h, c); }

void backlight(int percent) {
  int on = percent * 1023 / 100;
  analogWrite(PIN_BL, cfg.blLow ? 1023 - on : on);
}
// Eases to the night or day level instead of jumping.
uint32_t alertAt = 0, wakeAt = 0;      // when a problem or the end of a print was noticed, 0 = not now
void updateBrightness(time_t t) {
  static int level = -1;
  int want = cfg.bright;
  if (cfg.night && t) {
    int h = localtime(&t)->tm_hour;
    bool dark = cfg.nightFrom <= cfg.nightTo ? h >= cfg.nightFrom && h < cfg.nightTo : h >= cfg.nightFrom || h < cfg.nightTo;
    if (dark) want = min(cfg.nightBright, cfg.bright);
  }
  if (extra.wake && (alertAt || (wakeAt && millis() - wakeAt < 60000))) want = max<int>(want, cfg.bright);
  if (level < 0) level = cfg.bright;
  if (extra.pulse && alertAt && millis() - alertAt < 120000 && want >= cfg.bright) {   // slow pulse for two minutes
    int k = millis() / 20 % 100;
    level = want * (20 + 80 * (k < 50 ? 50 - k : k - 50) / 50) / 100;
    backlight(level);
    return;
  }
  if (level == want) return;
  level += level < want ? 1 : -1;
  backlight(level);
}
void applyScreen() {
  tft.setRotation((cfg.rotation + 2) & 3);
  tft.invertDisplay(cfg.invert);
  backlight(cfg.bright);
  uiReset();
}

uint32_t cfgCrc() { return crc32(&cfg, offsetof(Config, crc)); }
uint32_t stayCrc() { return crc32(&stay, offsetof(Stay, crc)); }
uint32_t extraCrc() { return crc32(&extra, offsetof(Extra, crc)); }
uint32_t loginCrc() { return crc32(&login, offsetof(Login, crc)); }
void loadConfig() {
  EEPROM.begin(sizeof cfg + sizeof login + sizeof extra + sizeof stay);
  EEPROM.get(0, cfg);
  EEPROM.get(sizeof cfg, login);
  EEPROM.get(sizeof cfg + sizeof login, extra);
  if (extra.magic != EXTRA_MAGIC || extra.crc != extraCrc()) extra = {EXTRA_MAGIC, 1, 1, 0, 0, 0};
  EEPROM.get(sizeof cfg + sizeof login + sizeof extra, stay);
  if (stay.magic != STAY_MAGIC || stay.crc != stayCrc()) stay = {STAY_MAGIC, extra.keepDone ? FOREVER : (uint16_t)30, 5, 5, 0, 0};   // keepDone: v6 option
  if (login.magic != LOGIN_MAGIC || login.crc != loginCrc()) {
    memset(&login, 0, sizeof login);
    login.magic = LOGIN_MAGIC;
    if (cfg.magic == MAGIC && cfg.crc == cfgCrc() && cfg.lock) {   // v4 used the access code
      strcpy(login.user, "admin");
      strlcpy(login.pass, cfg.code, sizeof login.pass);
    }
  }
  if (cfg.magic == MAGIC && cfg.crc == cfgCrc()) return;
  memset(&cfg, 0, sizeof cfg);
  cfg.magic = MAGIC;
  strcpy(cfg.tz, "AEST-10AEDT,M10.1.0,M4.1.0/3");
  cfg.bright = 80; cfg.invert = 1; cfg.blLow = 1;
  cfg.night = 1; cfg.nightFrom = 21; cfg.nightTo = 7; cfg.nightBright = 10;
}
void saveConfig() {
  cfg.crc = cfgCrc();
  EEPROM.put(0, cfg);
  login.crc = loginCrc();
  EEPROM.put(sizeof cfg, login);
  extra.crc = extraCrc();
  EEPROM.put(sizeof cfg + sizeof login, extra);
  stay.crc = stayCrc();
  EEPROM.put(sizeof cfg + sizeof login + sizeof extra, stay);
  EEPROM.commit();
}

// ---------- settings page ----------
String esc(const String &s) {
  String o;
  for (char c : s) {
    if (c == '&') o += F("&amp;"); else if (c == '<') o += F("&lt;"); else if (c == '"') o += F("&quot;"); else if (c == '\'') o += F("&#39;"); else o += c;
  }
  return o;
}
bool locked() { return !apMode && cfg.lock && login.user[0] && login.pass[0]; }   // setup Wi-Fi is the way back in
bool allowed() {
  if (!locked() || web.authenticate(login.user, login.pass)) return true;
  web.requestAuthentication(BASIC_AUTH, "3dPrintMini");
  return false;
}
static const char HEAD[] PROGMEM = R"(<!doctype html><meta name=viewport content="width=device-width,initial-scale=1"><title>3dPrintMini</title><style>
body{font:17px system-ui;max-width:26em;margin:auto;padding:1em;background:#111;color:#eee}label{display:block;margin:1em 0 .3em}
input,select,button{font:inherit;width:100%;box-sizing:border-box;padding:.6em;border-radius:8px;border:1px solid #666;background:#222;color:#eee}
input[type=checkbox]{width:auto;margin-right:.5em}button{background:#ffc828;color:#111;border:0;margin-top:1.5em;font-weight:600}small,a{color:#bbb}h2{margin-top:1.5em;font-size:1.1em}</style><h1>3dPrintMini</h1>)";

void field(String &h, const __FlashStringHelper *label, const char *name, const String &val, int maxLen, const char *extra = "") {
  h += F("<label for="); h += name; h += '>'; h += label; h += F("</label><input id="); h += name; h += F(" name="); h += name;
  h += F(" maxlength="); h += maxLen; h += F(" value=\""); h += esc(val); h += F("\" "); h += extra; h += '>';
}
void check(String &h, const __FlashStringHelper *label, const char *name, bool on) {
  h += F("<label><input type=checkbox name="); h += name; if (on) h += F(" checked"); h += '>'; h += label; h += F("</label>");
}
void stayField(String &h, const __FlashStringHelper *label, const char *name, uint16_t val) {
  static const uint16_t choices[] = {0, 1, 2, 5, 10, 15, 30, 60, 120, 240, 480, FOREVER};
  h += F("<label for="); h += name; h += '>'; h += label; h += F("</label><select id="); h += name; h += F(" name="); h += name; h += '>';
  for (uint16_t m : choices) {
    h += F("<option value="); h += m; if (m == val) h += F(" selected"); h += '>';
    if (!m) h += F("Don't show it");
    else if (m == FOREVER) h += F("Until the next print");
    else if (m < 60) { h += m; h += m == 1 ? F(" minute") : F(" minutes"); }
    else { h += m / 60; h += m == 60 ? F(" hour") : F(" hours"); }
    h += F("</option>");
  }
  h += F("</select>");
}
struct Zone { const char *name, *tz; };
static const Zone zones[] = {
  {"Sydney, Melbourne, Hobart, Canberra", "AEST-10AEDT,M10.1.0,M4.1.0/3"}, {"Brisbane", "AEST-10"},
  {"Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3"}, {"Darwin", "ACST-9:30"}, {"Perth", "AWST-8"},
  {"New Zealand", "NZST-12NZDT,M9.5.0,M4.1.0/3"}, {"UK", "GMT0BST,M3.5.0/1,M10.5.0"}, {"Central Europe", "CET-1CEST,M3.5.0,M10.5.0/3"},
  {"US Eastern", "EST5EDT,M3.2.0,M11.1.0"}, {"US Central", "CST6CDT,M3.2.0,M11.1.0"}, {"US Mountain", "MST7MDT,M3.2.0,M11.1.0"},
  {"US Pacific", "PST8PDT,M3.2.0,M11.1.0"}, {"UTC", "UTC0"}};

void handleRoot() {
  if (!allowed()) return;
  web.setContentLength(CONTENT_LENGTH_UNKNOWN);
  web.send(200, "text/html; charset=utf-8", "");
  web.sendContent_P(HEAD);
  String h;
  h.reserve(1200);
  h = F("<p>Printer: "); h += online ? F("connected") : F("not connected");
  if (!online) { h += F(" ("); h += esc(problem); h += ')'; }
  h += F("<br><small>Free memory "); h += ESP.getFreeHeap(); h += F("</small></p><form method=post action=/save><h2>Wi-Fi (2.4 GHz)</h2>");
  field(h, F("Network name"), "ssid", cfg.ssid, 32, "list=nets required");
  h += F("<datalist id=nets>"); h += networks; h += F("</datalist>");
  web.sendContent(h); h = "";
  field(h, F("Password (blank = keep saved one)"), "pass", "", 64, "type=password");
  h += F("<h2>Printer</h2>");
  field(h, F("IP address"), "ip", cfg.ip, 15, "required inputmode=decimal");
  field(h, F("LAN access code (blank = keep saved one)"), "code", "", 23, "autocomplete=off");
  field(h, F("Serial number"), "serial", cfg.serial, 23, "required autocapitalize=characters");
  h += F("<label for=model>Model</label><select id=model name=model><option value=0>Detect automatically</option>");
  for (int i = 1; i <= MODEL_COUNT; i++) {
    h += F("<option value="); h += i; if (cfg.model == i) h += F(" selected"); h += '>'; h += MODELS[i - 1].name; h += F("</option>");
  }
  h += F("</select>");
  web.sendContent(h); h = "";
  h += F("<h2>Screen</h2><label for=tz>Time zone</label><select id=tz name=tz>");
  for (const Zone &z : zones) {
    h += F("<option value=\""); h += z.tz; h += '"'; if (!strcmp(z.tz, cfg.tz)) h += F(" selected"); h += '>'; h += z.name; h += F("</option>");
  }
  h += F("</select>");
  web.sendContent(h); h = "";
  field(h, F("Brightness (5-100)"), "bright", String(cfg.bright), 3, "type=number min=5 max=100");
  check(h, F("Dim the screen at night"), "night", cfg.night);
  field(h, F("Night starts (hour, 0-23)"), "nfrom", String(cfg.nightFrom), 2, "type=number min=0 max=23");
  field(h, F("Night ends (hour, 0-23)"), "nto", String(cfg.nightTo), 2, "type=number min=0 max=23");
  field(h, F("Night brightness (0-100, 0 = screen off)"), "nbright", String(cfg.nightBright), 3, "type=number min=0 max=100");
  web.sendContent(h); h = "";
  field(h, F("Rotation (0-3 quarter turns)"), "rot", String(cfg.rotation), 1, "type=number min=0 max=3");
  check(h, F("Invert colours (untick if it looks like a negative)"), "inv", cfg.invert);
  check(h, F("Backlight is active-low (change if the screen stays dark)"), "bl", cfg.blLow);
  h += F("<h2>How long results stay on screen</h2>");
  stayField(h, F("Finished prints"), "sdone", stay.done);
  stayField(h, F("Failed prints"), "sfail", stay.failed);
  web.sendContent(h); h = "";
  stayField(h, F("Prints you cancelled"), "scan", stay.cancelled);
  h += F("<h2>Alerts and clock</h2>");
  check(h, F("Pulse the screen when a print has a problem"), "pulse", extra.pulse);
  check(h, F("Wake from night dimming when a print ends or has a problem"), "wake", extra.wake);
  check(h, F("12-hour clock"), "h12", extra.clock12);
  h += F("<h2>Security</h2>");
  check(h, F("Ask for a login"), "lock", cfg.lock);
  h += F("<div id=lg>");
  field(h, F("Username"), "luser", login.user, 32, "autocomplete=username autocapitalize=none");
  field(h, login.pass[0] ? F("Password (blank = keep saved one)") : F("Password"), "lpass", "", 64, "type=password autocomplete=new-password");
  h += F("</div><script>{let c=document.querySelector('[name=lock]'),u=document.getElementById('luser'),p=document.getElementById('lpass'),f=()=>{lg.hidden=!c.checked;u.required=c.checked;p.required=c.checked&&");
  h += login.pass[0] ? '0' : '1';
  h += F("};c.onchange=f;f()}</script>");
  web.sendContent(h); h = "";
  h += F("<small>When off, anyone on your Wi-Fi can change these settings or the firmware.</small><button>Save and restart</button></form><p><a href=/update>Update firmware</a></p>");
  web.sendContent(h);
  web.sendContent("");
}
void grab(const char *arg, char *dst, size_t n, bool keepBlank) {
  String v = web.arg(arg);
  if (strcmp(arg, "pass") && strcmp(arg, "ssid")) v.trim();
  if (!strcmp(arg, "serial")) v.toUpperCase();
  if (v.length() || !keepBlank) strlcpy(dst, v.c_str(), n);
}
void handleSave() {
  if (!allowed()) return;
  String user = web.arg("luser");
  user.trim();
  if (web.hasArg("lock") && (!user.length() || user.indexOf(':') >= 0 || (!web.arg("lpass").length() && !login.pass[0]))) {
    web.send(400, "text/html; charset=utf-8", String(FPSTR(HEAD)) + F("<p>Nothing was saved. To ask for a login, enter a username (without a colon) and a password.</p><p><a href=/>Back</a></p>"));
    return;
  }
  if (web.hasArg("lock")) {
    strlcpy(login.user, user.c_str(), sizeof login.user);
    if (web.arg("lpass").length()) strlcpy(login.pass, web.arg("lpass").c_str(), sizeof login.pass);
  } else {
    memset(login.user, 0, sizeof login.user);      // turning it off forgets the login
    memset(login.pass, 0, sizeof login.pass);
  }
  if (web.arg("ssid") != cfg.ssid) cfg.pass[0] = 0;
  grab("ssid", cfg.ssid, sizeof cfg.ssid, true);
  grab("pass", cfg.pass, sizeof cfg.pass, true);
  grab("ip", cfg.ip, sizeof cfg.ip, true);
  grab("code", cfg.code, sizeof cfg.code, true);
  grab("serial", cfg.serial, sizeof cfg.serial, true);
  grab("tz", cfg.tz, sizeof cfg.tz, true);
  cfg.bright = constrain(web.arg("bright").toInt(), 5, 100);
  cfg.night = web.hasArg("night");
  cfg.nightFrom = constrain(web.arg("nfrom").toInt(), 0, 23);
  cfg.nightTo = constrain(web.arg("nto").toInt(), 0, 23);
  cfg.nightBright = constrain(web.arg("nbright").toInt(), 0, 100);
  cfg.rotation = constrain(web.arg("rot").toInt(), 0, 3);
  cfg.model = constrain(web.arg("model").toInt(), 0, MODEL_COUNT);
  cfg.lock = web.hasArg("lock");
  extra.pulse = web.hasArg("pulse");
  extra.wake = web.hasArg("wake");
  if (web.hasArg("sdone")) stay.done = web.arg("sdone").toInt();
  if (web.hasArg("sfail")) stay.failed = web.arg("sfail").toInt();
  if (web.hasArg("scan")) stay.cancelled = web.arg("scan").toInt();
  extra.clock12 = web.hasArg("h12");
  cfg.invert = web.hasArg("inv");
  cfg.blLow = web.hasArg("bl");
  saveConfig();
  web.send(200, "text/html; charset=utf-8", String(FPSTR(HEAD)) + F("<p>Saved. The clock is restarting.</p>"));
  rebootAt = millis() + 1500;
}
void startWeb() {
  web.on("/", HTTP_GET, handleRoot);
  web.on("/save", HTTP_POST, handleSave);
  if (!locked()) updater.setup(&web);
  else updater.setup(&web, "/update", login.user, login.pass);
  web.onNotFound([]() { web.sendHeader("Location", apMode ? "http://192.168.4.1/" : "/"); web.send(302, "text/plain", ""); });
  web.begin();
}
void startSetup() {
  apMode = true;
  apSince = millis();
  uiMessage("Setting up", "Looking for Wi-Fi...");
  WiFi.mode(WIFI_AP_STA);
  WiFi.disconnect();
  int n = WiFi.scanNetworks();
  for (int i = 0; i < n && i < 15; i++) networks += "<option value=\"" + esc(WiFi.SSID(i)) + "\">";
  WiFi.scanDelete();
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_NAME, AP_PASS);
  dns.start(53, "*", WiFi.softAPIP());
  startWeb();
  uiMessage("Join this Wi-Fi", AP_NAME, "Password: " AP_PASS, "Open 192.168.4.1");
}

// ---------- printer ----------
void connectPrinter() {
  static int fragment = -1;                  // small TLS buffers if the printer allows them
  IPAddress ip;
  if (!ip.fromString(cfg.ip)) { problem = "Bad printer IP"; return; }
  static bool first = true;
  if (first) uiMessage("Connecting", "to printer", cfg.ip);
  first = false;
  tls.stop();
  {                                          // quick check, so a switched-off printer doesn't stall us
    WiFiClient knock;
    knock.setTimeout(1500);
    if (!knock.connect(ip, 8883)) { problem = "Check printer IP"; return; }
    knock.stop();
  }
  if (fragment < 0) fragment = BearSSL::WiFiClientSecure::probeMaxFragmentLength(ip, 8883, 2048);
  tls.setBufferSizes(fragment ? 2048 : 16384, 512);
  tls.setInsecure();                         // printers use a self-signed certificate
  tls.setTimeout(8000);
  if (!tls.connect(ip, 8883)) {
    int e = tls.getLastSSLError();
    problem = "Secure link error " + String(e);
    return;
  }
  int rc = mqtt.begin("bblp", cfg.code, cfg.serial);
  if (rc == 0) { online = true; retryWait = 5000; problem = ""; return; }
  problem = rc == 4 || rc == 5 ? String("Wrong access code") : "Refused, code " + String(rc);
  tls.stop();
}

// Routers sometimes give the printer a new address. Bambu printers announce themselves every few
// seconds, so while we can't reach ours, listen for its serial number and follow it.
void findPrinter(bool searching) {
  static WiFiUDP ear[2];
  static bool open = false;
  if (searching != open) {
    open = searching;
    WiFi.setSleepMode(open ? WIFI_NONE_SLEEP : WIFI_MODEM_SLEEP);   // a napping radio misses announcements
    for (int i = 0; i < 2; i++) {
      if (open) ear[i].beginMulticast(WiFi.localIP(), IPAddress(239, 255, 255, 250), i ? 1990 : 2021);
      else ear[i].stop();
    }
  }
  if (!open) return;
  for (WiFiUDP &u : ear) {
    if (u.parsePacket() <= 0) continue;
    char b[600];
    int n = u.read(b, sizeof b - 1);
    if (n <= 0) continue;
    b[n] = 0;
    char serial[24] = "", where[24] = "";
    for (char *s = strtok(b, "\r\n"); s; s = strtok(nullptr, "\r\n")) {
      char *v = strchr(s, ':');
      if (!v) continue;
      do v++; while (*v == ' ');
      if (!strncasecmp(s, "USN:", 4)) strlcpy(serial, v, sizeof serial);
      else if (!strncasecmp(s, "Location:", 9)) strlcpy(where, v, sizeof where);
    }
    IPAddress ip;
    if (strcasecmp(serial, cfg.serial) || !ip.fromString(where) || !strcmp(where, cfg.ip)) continue;
    strlcpy(cfg.ip, ip.toString().c_str(), sizeof cfg.ip);
    saveConfig();
    retryWait = 5000;
    nextTry = millis();
  }
}

void setup() {
  analogWriteRange(1023);
  analogWriteFreq(1000);
  loadConfig();
  uiClock12 = extra.clock12;
  pinMode(PIN_BL, OUTPUT);
  digitalWrite(PIN_BL, cfg.blLow);           // dark until the first real screen is drawn
  tft.init(240, 240, SPI_MODE3);
  tft.setSPISpeed(40000000);
  tft.fillScreen(0);
  applyScreen();
  Update.onStart([]() {                      // free the TLS memory for the upload
    tls.stop();
    online = false;
    WiFi.setSleepMode(WIFI_NONE_SLEEP);      // full speed for the upload
    uiMessage("Updating", "Keep the power on");
  });

  WiFi.persistent(false);
  WiFi.hostname("3dprintmini");
  if (!cfg.ssid[0] || !cfg.ip[0] || !cfg.code[0]) { startSetup(); return; }

  uiMessage("Connecting", "to Wi-Fi", cfg.ssid);
  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_MODEM_SLEEP);      // the radio naps between messages: cooler
  WiFi.begin(cfg.ssid, cfg.pass);
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 40000) delay(100);
  if (WiFi.status() != WL_CONNECTED) { startSetup(); return; }
  configTime(cfg.tz, "pool.ntp.org", "time.google.com");
  MDNS.begin("3dprintmini");
  startWeb();
  uiMessage("Settings page", "Open in a browser:", WiFi.localIP().toString().c_str());
  delay(3000);
}

void loop() {
  web.handleClient();
  uint32_t now = millis();
  if (rebootAt && (int32_t)(now - rebootAt) > 0) ESP.restart();
  if (apMode) {
    dns.processNextRequest();
    if (WiFi.softAPgetStationNum()) apSince = now;
    if (cfg.ssid[0] && now - apSince > 300000) ESP.restart();   // router was probably down: try again
    delay(2);
    return;
  }
  MDNS.update();

  if (WiFi.status() != WL_CONNECTED) {
    if (online) { online = false; tls.stop(); }
    problem = "Wi-Fi lost";
    if (!wifiLost) wifiLost = now;
    if (now - wifiLost > 300000) ESP.restart();
  } else {
    wifiLost = 0;
    findPrinter(!online && millis() - lastOnline > 15000);
    if (online) {
      if (!mqtt.loop(st)) { online = false; tls.stop(); problem = "Connection dropped"; nextTry = millis() + retryWait; }
      else if (millis() - mqtt.lastReport > 330000) { mqtt.requestAll(); mqtt.lastReport = millis(); }  // max once per 5 min
    } else if ((int32_t)(now - nextTry) >= 0) {
      connectPrinter();
      if (!online) { nextTry = millis() + retryWait; retryWait = min<uint32_t>(retryWait * 2, 60000); }
    }
  }

  if (millis() - lastDraw > 60) {
    lastDraw = millis();
    if (online) lastOnline = millis();
    st.model = cfg.model ? cfg.model : mqtt.product ? mqtt.product : modelFromSerial(cfg.serial);
    static char before[sizeof st.gcode] = "";                 // react to changes, but not to old news at power-on
    if (strcmp(before, st.gcode)) {
      if (before[0] && st.ended()) wakeAt = millis() | 1;
      if (st.problem() && (before[0] || !st.ended())) alertAt = millis() | 1;
      strcpy(before, st.gcode);
    }
    if (!st.problem() || st.stale) alertAt = 0;
    if (!st.ended()) endedAt = 0, st.stale = false;
    else if (!endedAt) endedAt = millis() | 1;
    uint32_t minutes = !strcmp(st.gcode, "FINISH") ? stay.done : st.cancelled ? stay.cancelled : stay.failed;
    if (st.ended()) st.stale = minutes != FOREVER && (int32_t)(millis() - endedAt) >= (int32_t)(minutes * 60000) - 1;
    time_t t = time(nullptr);
    if (t < 1700000000) t = 0;               // internet time not received yet
    updateBrightness(t);
    if (st.seen) uiStatus(st, online || millis() - lastOnline < 15000, (long)t);
    else if (!online) uiMessage("No printer", problem.c_str(), "Settings page:", WiFi.localIP().toString().c_str());
    else if (millis() - mqtt.lastReport > 20000) uiMessage("No data yet", "Check serial number", "or turn on the printer's", "Developer Mode");
    else uiMessage("Connected", "Waiting for status...");
  }
  delay(5);
}
