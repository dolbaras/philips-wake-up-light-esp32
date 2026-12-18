#include "security.h"
#include <Arduino.h>
#include <Preferences.h>
#include <esp_random.h>
#include "../diag/journal.h"

namespace sec {

static std::string tok_, ota_;
static bool claimed_ = false, auth_ = false;

static std::string random_(size_t n) {
  static const char alpha[] = "abcdefghjkmnpqrstuvwxyz23456789";   // без 0/o/1/l/i: пароль диктуют и переписывают
  std::string s;
  for (size_t i = 0; i < n; ++i) s += alpha[esp_random() % (sizeof alpha - 1)];
  return s;
}

static void store() {
  Preferences p;
  if (!p.begin("sec", false)) return;
  p.putString("tok", tok_.c_str()); p.putString("ota", ota_.c_str());
  p.putBool("claimed", claimed_); p.putBool("auth", auth_);
  p.end();
}

void begin() {
  Preferences p;
  bool ok = false;
  if (p.begin("sec", true)) {
    tok_ = p.getString("tok", "").c_str(); ota_ = p.getString("ota", "").c_str();
    claimed_ = p.getBool("claimed", false); auth_ = p.getBool("auth", false);
    p.end();
    ok = tok_.size() >= 16 && ota_.size() >= 12;
  }
  if (!ok) {
    tok_ = random_(20); ota_ = random_(16); claimed_ = false; auth_ = false;
    store();
    jr::log("доступ: созданы токен и пароль OTA (ждут присвоения)");
  }
}

bool claimable() { return !claimed_; }
bool required() { return auth_; }
void setRequired(bool on) { if (on == auth_) return; auth_ = on; store(); jr::log("доступ: проверка токена %s", on ? "включена" : "выключена"); }
const std::string& token() { return tok_; }
std::string otaPass() { return claimed_ ? ota_ : std::string(kLegacyOta); }

bool check(const std::string& presented) {
  if (presented.size() != tok_.size()) return false;
  uint8_t d = 0;
  for (size_t i = 0; i < tok_.size(); ++i) d |= static_cast<uint8_t>(presented[i] ^ tok_[i]);
  return d == 0;
}

std::string claim(bool enableAuth) {
  if (claimed_) return "";
  claimed_ = true; if (enableAuth) auth_ = true;
  store();
  jr::log("доступ: токен и пароль OTA присвоены (проверка токена %s)", auth_ ? "включена" : "выключена"); jr::urgent();
  return tok_ + "\n" + ota_;
}

void regenerate(bool newToken, bool newOta) {
  if (newToken) tok_ = random_(20);
  if (newOta) ota_ = random_(16);
  store();
  jr::log("доступ: перевыпущено%s%s", newToken ? " токен" : "", newOta ? " пароль OTA" : ""); jr::urgent();
}

void wipe() { Preferences p; if (p.begin("sec", false)) { p.clear(); p.end(); } }

}  // namespace sec
