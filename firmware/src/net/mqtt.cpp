#include "mqtt.h"
#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <deque>
#include <vector>
#include "api.h"
#include "netmgr.h"
#include "../diag/journal.h"

namespace mqtt {

namespace {
struct Cfg { std::string host, user, pass, prefix = "wakeuplight"; uint16_t port = 1883; bool enabled = false; };
Cfg cfg;                                      // настройки (меняются в loop()/API под mu)
Cfg lc;                                       // копия настроек для сетевой задачи
uint32_t cfgGen = 1;
bool loaded = false;
SemaphoreHandle_t mu = nullptr;
struct Msg { std::string topic, payload; bool retain; };
std::deque<Msg> outQ, inQ;                    // исходящие (loop → задача) и входящие команды (задача → loop)
volatile bool up = false;                     // соединение с брокером установлено
volatile bool needDisc = true;                // после (пере)подключения: опубликовать discovery
volatile uint32_t nConn = 0, nOut = 0, nIn = 0, nFail = 0;
volatile uint8_t lastRc = 0;
TaskHandle_t task = nullptr;
std::string baseT, idT;                       // wakeuplight/<id>, <id>

void load() {
  if (loaded) return;
  loaded = true;
  if (!mu) mu = xSemaphoreCreateMutex();
  Preferences p; p.begin("mqtt", true);
  cfg.host = p.getString("host", "").c_str(); cfg.user = p.getString("user", "").c_str(); cfg.pass = p.getString("pass", "").c_str();
  cfg.prefix = p.getString("prefix", "wakeuplight").c_str(); cfg.port = p.getUShort("port", 1883); cfg.enabled = p.getBool("en", false);
  p.end();
}

std::string deviceId() {
  std::string n = netmgr::deviceName();            // WakeUpLight-XXXX
  for (auto& c : n) { c = static_cast<char>(tolower(static_cast<unsigned char>(c))); if (c == '-') c = '_'; }
  return n;
}

void put(const std::string& topic, const std::string& payload, bool retain) {
  xSemaphoreTake(mu, portMAX_DELAY);
  if (outQ.size() < 60) outQ.push_back({topic, payload, retain});
  xSemaphoreGive(mu);
}

// ---------- кодирование пакетов ----------
void addLen(std::string& s, size_t n) { do { uint8_t b = n % 128; n /= 128; if (n) b |= 0x80; s.push_back(static_cast<char>(b)); } while (n); }
void addStr(std::string& s, const std::string& v) { s.push_back(static_cast<char>(v.size() >> 8)); s.push_back(static_cast<char>(v.size() & 255)); s += v; }
bool sendAll(WiFiClient& c, const std::string& s) { return c.write(reinterpret_cast<const uint8_t*>(s.data()), s.size()) == s.size(); }

bool sendPublish(WiFiClient& c, const Msg& m) {
  std::string body; addStr(body, m.topic); body += m.payload;
  std::string pk; pk.push_back(static_cast<char>(0x30 | (m.retain ? 1 : 0))); addLen(pk, body.size()); pk += body;
  return sendAll(c, pk);
}

bool readByte(WiFiClient& c, uint8_t& b, uint32_t ms) {
  const uint32_t t0 = millis();
  while (!c.available()) { if (!c.connected() || millis() - t0 > ms) return false; delay(2); }
  b = static_cast<uint8_t>(c.read()); return true;
}

bool connectBroker(WiFiClient& c) {
  if (!c.connect(lc.host.c_str(), lc.port, 3000)) return false;
  c.setNoDelay(true);
  std::string vh; addStr(vh, "MQTT"); vh.push_back(4);
  uint8_t flags = 0x02 | 0x04 | 0x20;                           // чистая сессия, завещание (retain)
  if (!lc.user.empty()) flags |= 0x80 | (lc.pass.empty() ? 0 : 0x40);
  vh.push_back(static_cast<char>(flags)); vh.push_back(0); vh.push_back(30);   // keepalive 30 с
  std::string pl; addStr(pl, idT); addStr(pl, baseT + "/status"); addStr(pl, "offline");
  if (!lc.user.empty()) { addStr(pl, lc.user); if (!lc.pass.empty()) addStr(pl, lc.pass); }
  std::string pk; pk.push_back(static_cast<char>(0x10)); addLen(pk, vh.size() + pl.size()); pk += vh; pk += pl;
  if (!sendAll(c, pk)) return false;
  uint8_t b[4];
  for (int i = 0; i < 4; ++i) if (!readByte(c, b[i], 3000)) return false;
  lastRc = b[3];
  if (b[0] != 0x20 || b[3] != 0) return false;                   // CONNACK, код 0 — принято
  // подписка на команды: <base>/set/#
  std::string body; body.push_back(0); body.push_back(1); addStr(body, baseT + "/set/#"); body.push_back(0);
  std::string sub; sub.push_back(static_cast<char>(0x82)); addLen(sub, body.size()); sub += body;
  return sendAll(c, sub);
}

// ---------- discovery ----------
void discovery(const char* comp, const char* obj, const char* name, JsonDocument& extra) {
  JsonDocument d;
  d["name"] = name; d["unique_id"] = idT + "_" + obj; d["object_id"] = idT + "_" + obj;
  d["availability_topic"] = baseT + "/status";
  JsonObject dev = d["device"].to<JsonObject>();
  dev["identifiers"].to<JsonArray>().add(idT);
  dev["name"] = "Wake-up Light"; dev["manufacturer"] = "Philips"; dev["model"] = "HF3550 + ESP32";
  for (JsonPair kv : extra.as<JsonObject>()) d[kv.key()] = kv.value();
  std::string out; serializeJson(d, out);
  put(std::string("homeassistant/") + comp + "/" + idT + "/" + obj + "/config", out, true);
}

void publishDiscovery() {
  const std::string st = baseT + "/state", set = baseT + "/set/";
  auto base = [&](JsonDocument& e) { e["state_topic"] = st; };
  { JsonDocument e; e["schema"] = "json"; e["state_topic"] = baseT + "/light"; e["command_topic"] = set + "light";
    e["brightness"] = true; e["brightness_scale"] = 20; e["supported_color_modes"].to<JsonArray>().add("brightness");
    discovery("light", "light", "Лампа", e); }
  auto sw = [&](const char* obj, const char* name, const char* key, const char* cat) {
    JsonDocument e; base(e); e["command_topic"] = set + obj; e["value_template"] = std::string("{{ 'ON' if value_json.") + key + " else 'OFF' }}";
    if (cat) e["entity_category"] = cat;
    discovery("switch", obj, name, e); };
  sw("sound", "Звук", "sound", nullptr);
  sw("board_led", "Индикатор на плате", "boardLed", "config");
  sw("bt_confirm", "Подтверждать телефоны", "btConfirm", "config");
  auto num = [&](const char* obj, const char* name, const char* key, int mn, int mx, int step, const char* unit, const char* cat) {
    JsonDocument e; base(e); e["command_topic"] = set + obj; e["value_template"] = std::string("{{ value_json.") + key + " }}";
    e["min"] = mn; e["max"] = mx; e["step"] = step; e["mode"] = "slider"; if (unit) e["unit_of_measurement"] = unit; if (cat) e["entity_category"] = cat;
    discovery("number", obj, name, e); };
  num("volume", "Громкость часов", "vol", 0, 20, 1, nullptr, nullptr);
  num("output_gain", "Усиление сигнала", "gain", 10, 100, 5, "%", "config");
  num("dusk_minutes", "Длительность заката", "duskMin", 5, 60, 5, "мин", "config");
  auto btn = [&](const char* obj, const char* name) {
    JsonDocument e; e["command_topic"] = set + obj; e["payload_press"] = "PRESS"; discovery("button", obj, name, e); };
  btn("dusk_start", "Закат: старт"); btn("dusk_stop", "Закат: стоп"); btn("alarm_stop", "Будильник: стоп");
  btn("alarm_snooze", "Будильник: снуз"); btn("light_off", "Погасить лампу");
  auto sen = [&](const char* obj, const char* name, const char* key, const char* cls, const char* unit, bool diag) {
    JsonDocument e; base(e); e["value_template"] = std::string("{{ value_json.") + key + " }}";
    if (cls) e["device_class"] = cls; if (unit) e["unit_of_measurement"] = unit; if (diag) e["entity_category"] = "diagnostic";
    discovery("sensor", obj, name, e); };
  sen("mode", "Режим", "mode", nullptr, nullptr, false);
  sen("next_alarm", "Следующий будильник", "next", nullptr, nullptr, false);
  sen("rssi", "Сигнал Wi-Fi", "rssi", "signal_strength", "dBm", true);
  sen("heap", "Свободная память", "heap", nullptr, "B", true);
  sen("uptime", "Время работы", "up", "duration", "s", true);
  sen("fw", "Версия часов", "fw", nullptr, nullptr, true);
  auto bin = [&](const char* obj, const char* name, const char* key, const char* cls) {
    JsonDocument e; base(e); e["value_template"] = std::string("{{ 'ON' if value_json.") + key + " else 'OFF' }}";
    if (cls) e["device_class"] = cls; discovery("binary_sensor", obj, name, e); };
  bin("clock_link", "Часы на связи", "link", "connectivity");
  bin("ringing", "Звонит будильник", "ringing", nullptr);
}

void netTask(void*) {
  WiFiClient c;
  uint32_t myGen = 0;
  uint32_t backoff = 3000, lastPing = 0, lastRx = 0;
  std::string in;
  for (;;) {
    xSemaphoreTake(mu, portMAX_DELAY);
    if (myGen != cfgGen) { lc = cfg; myGen = cfgGen; c.stop(); up = false; backoff = 3000; }   // настройки изменили — переподключиться
    xSemaphoreGive(mu);
    if (!lc.enabled || lc.host.empty() || !netmgr::wifiUp()) { if (c.connected()) c.stop(); up = false; delay(1000); continue; }
    if (!c.connected()) {
      up = false;
      idT = deviceId(); baseT = lc.prefix + "/" + idT;
      if (connectBroker(c)) {
        up = true; ++nConn; backoff = 3000; lastPing = lastRx = millis(); needDisc = true; in.clear();
        jr::log("MQTT: подключён к %s:%u", lc.host.c_str(), (unsigned)lc.port);
        publishDiscovery();
        put(baseT + "/status", "online", true);
      } else {
        ++nFail; c.stop();
        if (nFail % 10 == 1) jr::log("MQTT: нет связи с %s:%u (код %u)", lc.host.c_str(), (unsigned)lc.port, (unsigned)lastRc);
        delay(backoff); backoff = std::min<uint32_t>(backoff * 2, 60000); continue;
      }
    }
    // исходящие
    for (int i = 0; i < 12; ++i) {
      Msg m; bool have = false;
      xSemaphoreTake(mu, portMAX_DELAY);
      if (!outQ.empty()) { m = outQ.front(); outQ.pop_front(); have = true; }
      xSemaphoreGive(mu);
      if (!have) break;
      if (!sendPublish(c, m)) { c.stop(); break; }
      ++nOut; lastPing = millis();
    }
    // входящие
    while (c.connected() && c.available()) {
      uint8_t h; if (!readByte(c, h, 500)) break;
      size_t len = 0, mul = 1; uint8_t b; bool okLen = true;
      do { if (!readByte(c, b, 500)) { okLen = false; break; } len += (b & 127) * mul; mul *= 128; } while (b & 128);
      if (!okLen || len > 2048) { c.stop(); break; }
      in.assign(len, '\0');
      size_t got = 0; const uint32_t t0 = millis();
      while (got < len && millis() - t0 < 1500) { int n = c.read(reinterpret_cast<uint8_t*>(&in[got]), len - got); if (n > 0) got += n; else delay(2); }
      if (got < len) { c.stop(); break; }
      lastRx = millis();
      if ((h >> 4) == 3 && len >= 2) {
        const size_t tl = (static_cast<uint8_t>(in[0]) << 8) | static_cast<uint8_t>(in[1]);
        if (2 + tl <= len) {
          size_t off = 2 + tl; if (h & 6) off += 2;          // QoS>0 — есть номер пакета
          xSemaphoreTake(mu, portMAX_DELAY);
          if (inQ.size() < 20 && off <= len) { inQ.push_back({in.substr(2, tl), in.substr(off), false}); ++nIn; }
          xSemaphoreGive(mu);
        }
      }
    }
    if (c.connected() && millis() - lastPing > 15000) { static const char ping[2] = {char(0xC0), 0}; c.write(reinterpret_cast<const uint8_t*>(ping), 2); lastPing = millis(); }
    if (c.connected() && millis() - lastRx > 70000) { jr::log("MQTT: брокер молчит, переподключаюсь"); c.stop(); }
    if (!c.connected() && up) { up = false; jr::log("MQTT: соединение потеряно"); }
    delay(25);
  }
}

// ---------- команды (loop) ----------
void runCmd(const std::string& path, const std::string& body) {
  api::Request r; r.method = "POST"; r.path = path; r.body = body; r.trusted = true;
  api::handle(r);
}

void onCommand(const std::string& topic, const std::string& payload) {
  const std::string pre = baseT + "/set/";
  if (topic.compare(0, pre.size(), pre) != 0) return;
  const std::string k = topic.substr(pre.size());
  const bool on = payload == "ON" || payload == "on" || payload == "1" || payload == "true";
  const int n = atoi(payload.c_str());
  char b[80];
  if (k == "light") {
    JsonDocument d; if (deserializeJson(d, payload)) return;
    const char* s = d["state"] | "";
    if (!strcmp(s, "OFF")) { runCmd("/api/light/off", "{}"); return; }
    if (d["brightness"].is<int>()) { snprintf(b, sizeof b, "{\"on\":true,\"level\":%d}", std::max(1, std::min(20, d["brightness"].as<int>()))); runCmd("/api/light", b); }
    else runCmd("/api/light", "{\"on\":true}");
  }
  else if (k == "sound") runCmd("/api/sound", on ? "{\"on\":true}" : "{\"on\":false}");
  else if (k == "board_led") runCmd("/api/settings", on ? "{\"boardLed\":true}" : "{\"boardLed\":false}");
  else if (k == "bt_confirm") runCmd("/api/settings", on ? "{\"btConfirm\":true}" : "{\"btConfirm\":false}");
  else if (k == "volume") { snprintf(b, sizeof b, "{\"v\":%d}", std::max(0, std::min(20, n))); runCmd("/api/volume", b); }
  else if (k == "output_gain") { snprintf(b, sizeof b, "{\"outputGain\":%d}", std::max(10, std::min(100, n))); runCmd("/api/settings", b); }
  else if (k == "dusk_minutes") { snprintf(b, sizeof b, "{\"minutes\":%d}", std::max(5, std::min(60, n))); runCmd("/api/dusk", b); }
  else if (payload == "PRESS") {
    if (k == "dusk_start") runCmd("/api/dusk/start", "{}");
    else if (k == "dusk_stop") runCmd("/api/dusk/stop", "{\"off\":true}");
    else if (k == "alarm_stop") runCmd("/api/alarm/stop", "{}");
    else if (k == "alarm_snooze") runCmd("/api/alarm/snooze", "{}");
    else if (k == "light_off") runCmd("/api/light/off", "{}");
  }
  jr::log("MQTT: команда %s = %s", k.c_str(), payload.substr(0, 40).c_str());
}

void publishState(bool force) {
  static uint32_t lastRev = 0xFFFFFFFF, lastAt = 0;
  if (!up) { lastRev = 0xFFFFFFFF; return; }
  const uint32_t rv = api::rev();
  if (!force && rv == lastRev && millis() - lastAt < 60000) return;
  if (!force && millis() - lastAt < 1000) return;                 // не чаще раза в секунду
  lastRev = rv; lastAt = millis();
  api::Request r; r.method = "GET"; r.path = "/api/state"; r.trusted = true;
  const api::Response res = api::handle(r);
  JsonDocument s; if (deserializeJson(s, res.body)) return;
  JsonDocument d;
  const char* mode = s["mode"] | "idle";
  d["mode"] = mode; d["ringing"] = !strcmp(mode, "ringing"); d["link"] = s["device"]["connected"] | false;
  d["sound"] = s["clock"]["soundOn"] | false; d["vol"] = s["volume"] | 0;
  d["gain"] = s["settings"]["outputGain"] | 50; d["duskMin"] = s["dusk"]["minutes"] | 15;
  d["boardLed"] = s["settings"]["boardLed"] | false; d["btConfirm"] = s["settings"]["btConfirm"] | true;
  d["rssi"] = s["net"]["rssi"] | 0; d["heap"] = (uint32_t)ESP.getFreeHeap(); d["up"] = millis() / 1000; d["fw"] = s["device"]["fw"] | "";
  if (s["next"].is<JsonObjectConst>()) {
    const time_t t = s["next"]["when"] | 0; struct tm tmv; gmtime_r(&t, &tmv); char f[24]; strftime(f, sizeof f, "%Y-%m-%d %H:%M", &tmv); d["next"] = f;
  } else d["next"] = "—";
  std::string out; serializeJson(d, out); put(baseT + "/state", out, false);
  JsonDocument l; const bool lon = s["clock"]["lightOn"] | false;
  l["state"] = lon ? "ON" : "OFF"; l["brightness"] = s["clock"]["lightLevel"] | 1;
  out.clear(); serializeJson(l, out); put(baseT + "/light", out, false);
}
}  // namespace

void loop() {
  load();
  if (!cfg.enabled || cfg.host.empty()) return;
  if (!mu) mu = xSemaphoreCreateMutex();
  if (!task && netmgr::wifiUp()) {
    xTaskCreatePinnedToCore(netTask, "mqtt", 8192, nullptr, 1, &task, 0);
  }
  if (!task) return;
  for (int i = 0; i < 4; ++i) {                                   // команды из брокера
    Msg m; bool have = false;
    xSemaphoreTake(mu, portMAX_DELAY);
    if (!inQ.empty()) { m = inQ.front(); inQ.pop_front(); have = true; }
    xSemaphoreGive(mu);
    if (!have) break;
    onCommand(m.topic, m.payload);
  }
  static bool wasUp = false;
  const bool nowUp = up; const bool fresh = nowUp && !wasUp; wasUp = nowUp;
  publishState(fresh);
}

std::string status() {
  load();
  char b[320];
  snprintf(b, sizeof b, "{\"enabled\":%s,\"host\":\"%s\",\"port\":%u,\"user\":\"%s\",\"prefix\":\"%s\",\"hasPass\":%s,\"connected\":%s,\"connects\":%u,\"fails\":%u,\"sent\":%u,\"received\":%u,\"lastRc\":%u,\"id\":\"%s\"}",
           cfg.enabled ? "true" : "false", cfg.host.c_str(), (unsigned)cfg.port, cfg.user.c_str(), cfg.prefix.c_str(), cfg.pass.empty() ? "false" : "true",
           up ? "true" : "false", (unsigned)nConn, (unsigned)nFail, (unsigned)nOut, (unsigned)nIn, (unsigned)lastRc, deviceId().c_str());
  return b;
}

std::string configure(JsonObjectConst b) {
  load();
  Cfg n = cfg;
  if (b["host"].is<const char*>()) n.host = b["host"].as<const char*>();
  if (b["port"].is<int>()) { const int p = b["port"]; if (p < 1 || p > 65535) return "port: 1..65535"; n.port = static_cast<uint16_t>(p); }
  if (b["user"].is<const char*>()) n.user = b["user"].as<const char*>();
  if (b["pass"].is<const char*>()) n.pass = b["pass"].as<const char*>();
  if (b["prefix"].is<const char*>()) { n.prefix = b["prefix"].as<const char*>(); if (n.prefix.empty() || n.prefix.find_first_of("#+ ") != std::string::npos) return "prefix: без пробелов, # и +"; }
  if (b["enabled"].is<bool>()) n.enabled = b["enabled"];
  if (n.enabled && n.host.empty()) return "укажите host";
  if (n.host.size() > 63 || n.user.size() > 63 || n.pass.size() > 63) return "слишком длинное значение";
  Preferences p; p.begin("mqtt", false);
  p.putString("host", n.host.c_str()); p.putString("user", n.user.c_str()); p.putString("pass", n.pass.c_str());
  p.putString("prefix", n.prefix.c_str()); p.putUShort("port", n.port); p.putBool("en", n.enabled);
  p.end();
  const bool changed = n.host != cfg.host || n.port != cfg.port || n.user != cfg.user || n.pass != cfg.pass || n.prefix != cfg.prefix || n.enabled != cfg.enabled;
  xSemaphoreTake(mu, portMAX_DELAY);
  cfg = n; ++cfgGen;
  xSemaphoreGive(mu);
  (void)changed;
  return "";
}

}  // namespace mqtt
