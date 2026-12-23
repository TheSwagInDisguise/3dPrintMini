#include "mqtt.h"
#include <ArduinoJson.h>
#include "models.h"
#include "messages.h"

static const uint32_t BYTE_TIMEOUT = 5000;

int BambuMqtt::readByte() {
  if (rxPos < rxLen) return rx[rxPos++];
  uint32_t t = millis();
  while (net.available() <= 0) {
    if (!net.connected() || millis() - t > BYTE_TIMEOUT) return -1;
    delay(1);
  }
  int n = net.read(rx, sizeof rx);
  if (n <= 0) return -1;
  yield();
  rxLen = n;
  rxPos = 1;
  return rx[0];
}

bool BambuMqtt::readHeader(uint8_t &type, uint32_t &len) {
  int b = readByte();
  if (b < 0) return false;
  type = b;
  len = 0;
  for (int shift = 0; shift < 28; shift += 7) {
    if ((b = readByte()) < 0) return false;
    len |= (uint32_t)(b & 0x7F) << shift;
    if (!(b & 0x80)) return true;
  }
  return false;
}

bool BambuMqtt::skip(uint32_t n) {
  while (n--) if (readByte() < 0) return false;
  return true;
}

bool BambuMqtt::send(uint8_t type, const uint8_t *body, size_t len) {
  uint8_t pkt[256];
  if (len > sizeof(pkt) - 3) return false;
  size_t n = 0;
  pkt[n++] = type;
  size_t l = len;
  do { uint8_t b = l & 0x7F; l >>= 7; pkt[n++] = b | (l ? 0x80 : 0); } while (l);
  if (len) memcpy(pkt + n, body, len);
  return net.write(pkt, n + len) == n + len;
}

static size_t putStr(uint8_t *p, const char *s) {
  size_t n = strlen(s);
  p[0] = n >> 8; p[1] = n;
  memcpy(p + 2, s, n);
  return n + 2;
}

int BambuMqtt::begin(const char *user, const char *pass, const char *serial) {
  strlcpy(serialNo, serial, sizeof serialNo);
  rxPos = rxLen = 0;
  if (strlen(user) + strlen(pass) > 100) return -1;
  uint8_t b[200];
  size_t n = putStr(b, "MQTT");
  b[n++] = 4;            // protocol 3.1.1
  b[n++] = 0xC2;         // user + password + clean session
  b[n++] = 0; b[n++] = 60;
  char id[24];
  snprintf(id, sizeof id, "3dprintmini-%06x", (unsigned)ESP.getChipId());
  n += putStr(b + n, id);
  n += putStr(b + n, user);
  n += putStr(b + n, pass);
  if (!send(0x10, b, n)) return -1;

  uint8_t type; uint32_t len;
  if (!readHeader(type, len) || type != 0x20 || len != 2) return -1;
  readByte();
  int rc = readByte();
  if (rc != 0) return rc;

  char topic[48];
  snprintf(topic, sizeof topic, "device/%s/report", serialNo);
  n = 0; b[n++] = 0; b[n++] = 1;
  n += putStr(b + n, topic);
  b[n++] = 0;            // QoS 0
  if (!send(0x82, b, n)) return -1;
  lastPing = lastRx = lastReport = millis();
  reports = 0;
  requestAll();
  return 0;
}

void BambuMqtt::ask(const char *json) {
  uint8_t b[200];
  char topic[48];
  snprintf(topic, sizeof topic, "device/%s/request", serialNo);
  size_t n = putStr(b, topic), len = strlen(json);
  if (n + len > sizeof b) return;
  memcpy(b + n, json, len);
  send(0x30, b, n + len);
}
// Read-only: these two just ask the printer for its status and its model name.
void BambuMqtt::requestAll() {
  ask("{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\",\"version\":1,\"push_target\":1}}");
  if (!product) ask("{\"info\":{\"sequence_id\":\"0\",\"command\":\"get_version\"}}");
}

namespace {
// Feeds ArduinoJson exactly one MQTT payload.
template <class F> struct Payload {
  F next; uint32_t left; bool failed = false;
  int read() {
    if (!left || failed) return -1;
    int c = next();
    if (c < 0) { failed = true; return -1; }
    left--;
    return c;
  }
  size_t readBytes(char *p, size_t n) {
    size_t i = 0;
    for (int c; i < n && (c = read()) >= 0; i++) p[i] = c;
    return i;
  }
};
void take(JsonVariantConst v, int &out) {   // reports only carry what changed
  if (v.is<float>()) out = (int)lroundf(v.as<float>());
  else if (v.is<const char *>()) out = atoi(v.as<const char *>());
}
}

void PrinterState::setSpool(int unit, int tray, const char *rgba) {
  if (!rgba || strlen(rgba) < 6) return;
  Spool *slot = nullptr;
  for (Spool &s : spools) {
    if (s.known && s.unit == unit && s.tray == tray) { slot = &s; break; }
    if (!s.known && !slot) slot = &s;
  }
  if (!slot) return;
  if (strlen(rgba) == 8 && !strcmp(rgba + 6, "00")) { if (slot->known) slot->known = false; return; }   // empty slot
  uint32_t v = strtoul(rgba, nullptr, 16);
  if (strlen(rgba) == 8) v >>= 8;
  *slot = {(uint8_t)unit, (uint8_t)tray, (uint16_t)((v >> 8 & 0xF800) | (v >> 5 & 0x07E0) | (v >> 3 & 0x1F)), true};
}
bool PrinterState::filament(uint16_t &color) const {
  int unit, tray, sn = snow[extruder == 1];
  if (sn >= 0 && (sn & 0xFFFF) != 0xFFFF) unit = sn >> 8 & 0xFF, tray = sn & 0xFF;
  else if (trayNow >= 0 && trayNow < 80) unit = trayNow >> 2, tray = trayNow & 3;
  else if (trayNow != 255) unit = trayNow, tray = 0;
  else return false;
  if (unit >= 254) tray = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (const Spool &s : spools)
      if (s.known && s.unit == unit && s.tray == tray) { color = s.color; return true; }
    if (unit != 255) break;
    unit = 254;              // some models number the external spool 255, some 254
  }
  return false;
}

bool PrinterState::problem() const {
  if (!strcmp(gcode, "FAILED")) return !cancelled;
  return !strcmp(gcode, "PAUSE") && stage != 16 && error != 0x03008001;
}
bool PrinterState::message(char *out, size_t n) const {
  if (!strcmp(gcode, "PAUSE")) return errorText(error, out, n) || stageText(stage, out, n);
  if (!strcmp(gcode, "FAILED")) return !cancelled && errorText(error, out, n);
  return active() && stageText(stage, out, n);
}

bool BambuMqtt::parseReport(uint32_t len, PrinterState &st) {
  JsonDocument filter;
  JsonObject f = filter["print"].to<JsonObject>();
  for (const char *k : {"gcode_state", "subtask_name", "mc_percent", "mc_remaining_time", "layer_num", "total_layer_num",
                        "nozzle_temper", "nozzle_target_temper", "bed_temper", "bed_target_temper", "print_error", "stg_cur"}) f[k] = true;
  JsonObject fd = f["device"].to<JsonObject>();
  fd["bed"]["info"]["temp"] = true;
  fd["extruder"]["state"] = true;
  fd["extruder"]["info"][0]["id"] = true;
  fd["extruder"]["info"][0]["temp"] = true;
  fd["extruder"]["info"][0]["snow"] = true;
  JsonObject fa = f["ams"].to<JsonObject>();
  fa["tray_now"] = true;
  fa["ams"][0]["id"] = true;
  fa["ams"][0]["humidity_raw"] = true;
  fa["ams"][0]["tray"][0]["id"] = true;
  fa["ams"][0]["tray"][0]["tray_color"] = true;
  f["vt_tray"]["tray_color"] = true;
  f["vir_slot"][0]["id"] = true;
  f["vir_slot"][0]["tray_color"] = true;
  filter["info"]["module"][0]["product_name"] = true;
  auto next = [this]() { return readByte(); };
  Payload<decltype(next)> in{next, len};
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, in, DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(16));
  if (in.failed || !skip(in.left)) return false;
  if (err) return true;                      // odd message: ignore it, stay connected
  for (JsonObjectConst m : doc["info"]["module"].as<JsonArrayConst>())
    if (int id = modelFromProduct(m["product_name"] | "")) product = id;
  JsonObjectConst p = doc["print"];
  if (p.isNull() || p.size() == 0) return true;
  const char *s;
  bool wasActive = st.active();
  if ((s = p["gcode_state"])) strlcpy(st.gcode, s, sizeof st.gcode);
  // 0300-400C and 0500-400E both mean "the task was cancelled".
  uint32_t code = p["print_error"] | 0u;
  take(p["stg_cur"], st.stage);
  if (code) st.error = code;
  else if (st.active() && strcmp(st.gcode, "PAUSE")) st.error = 0;
  if (code == 0x0300400C || code == 0x0500400E) st.cancelled = true;
  else if (st.active() || !strcmp(st.gcode, "FINISH")) st.cancelled = false;
  if ((s = p["subtask_name"])) strlcpy(st.job, s, sizeof st.job);
  take(p["mc_percent"], st.pct);
  take(p["mc_remaining_time"], st.remain);
  take(p["layer_num"], st.layer);
  take(p["total_layer_num"], st.layers);
  take(p["nozzle_temper"], st.nozzle);
  take(p["nozzle_target_temper"], st.nozzleT);
  take(p["bed_temper"], st.bed);
  take(p["bed_target_temper"], st.bedT);
  // Newer printers (H2, P2, X2...) pack target and actual temperature into one number.
  JsonVariantConst ex = p["device"]["extruder"], bt = p["device"]["bed"]["info"]["temp"];
  if (ex["state"].is<uint32_t>()) st.extruder = (ex["state"].as<uint32_t>() >> 4) & 15;
  for (JsonObjectConst e : ex["info"].as<JsonArrayConst>()) {
    uint32_t id = e["id"] | 0;
    if (id < 2 && e["temp"].is<uint32_t>()) { st.heads[id] = e["temp"]; st.packed = true; }
    if (id < 2 && e["snow"].is<int32_t>()) st.snow[id] = e["snow"];
  }
  if (st.packed) {
    uint32_t v = st.heads[st.extruder == 1];
    st.nozzle = v & 0xFFFF;
    st.nozzleT = v >> 16;
  }
  if (bt.is<uint32_t>()) { st.bed = bt.as<uint32_t>() & 0xFFFF; st.bedT = bt.as<uint32_t>() >> 16; }
  take(p["ams"]["tray_now"], st.trayNow);
  int damp = 0;
  for (JsonObjectConst a : p["ams"]["ams"].as<JsonArrayConst>()) {
    int h = 0;
    take(a["humidity_raw"], h);
    if (h > damp && h <= 100) damp = h;
    int unit = -1;
    take(a["id"], unit);
    for (JsonObjectConst tr : a["tray"].as<JsonArrayConst>()) {
      int tray = -1;
      take(tr["id"], tray);
      if (unit >= 0 && tray >= 0) st.setSpool(unit, tray, tr["tray_color"]);
    }
  }
  if (damp) st.humidity = damp;
  st.setSpool(254, 0, p["vt_tray"]["tray_color"]);
  for (JsonObjectConst v : p["vir_slot"].as<JsonArrayConst>()) {
    int id = -1;
    take(v["id"], id);
    if (id >= 254) st.setSpool(id, 0, v["tray_color"]);
  }
  if (st.active()) {
    if (!wasActive) st.printColorKnown = false;      // a new print
    uint16_t c;
    if (st.filament(c)) { st.printColor = c; st.printColorKnown = true; }
  }
  st.pct = constrain(st.pct, 0, 100);
  if (st.gcode[0]) st.seen = true;
  lastReport = millis();
  reports++;
  return true;
}

bool BambuMqtt::loop(PrinterState &st) {
  if (!ready() && !net.connected()) return false;
  uint32_t now = millis();
  if (now - lastPing > 10000) { lastPing = now; if (!send(0xC0, nullptr, 0)) return false; }
  if (now - lastRx > 35000) return false;    // no ping replies either: dead link
  if (!ready()) return true;

  uint8_t type; uint32_t len;
  if (!readHeader(type, len)) return false;
  lastRx = millis();
  if ((type & 0xF0) != 0x30) return skip(len);
  if (len < 2) return false;
  int hi = readByte(), lo = readByte();
  if (hi < 0 || lo < 0) return false;
  uint32_t head = ((hi << 8) | lo) + ((type & 0x06) ? 2 : 0);
  if (head + 2 > len || !skip(head)) return false;
  return parseReport(len - 2 - head, st);
}
