#include "journal.h"
#include <Arduino.h>
#include <cstdarg>
#include <ctime>
#include <cstring>
#include "../storage/ext_flash.h"

namespace jr {

static const uint32_t kMagic = 0x4A524E31;           // «JRN1»
static const uint32_t kHead = 8;                     // метка + номер сектора
static uint32_t base_ = 0, bootNo_ = 0, seq_ = 0, pos_ = kHead;
static int cur_ = -1;
static bool ok_ = false, urgent_ = false;
static uint32_t lastFlush_ = 0, dropped_ = 0;
static char ram_[3072];
static uint32_t ramLen_ = 0;
static portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;

static uint32_t secAddr(int i) { return base_ + static_cast<uint32_t>(i) * kSector; }

static void startSector(int i, uint32_t seq) {
  xflash::eraseSector(secAddr(i));
  uint32_t h[2] = {kMagic, seq};
  xflash::program(secAddr(i), reinterpret_cast<uint8_t*>(h), 8);
  cur_ = i; seq_ = seq; pos_ = kHead;
}

void begin(uint32_t bootNo) {
  bootNo_ = bootNo;
  const uint32_t sz = xflash::size();
  if (sz < kBytes + 2 * kSector) return;              // нет флеш или она мала
  base_ = sz - kSector - kBytes;                      // последний сектор — самопроверка xflash
  uint32_t best = 0; int bi = -1;
  for (uint32_t i = 0; i < kSectors; ++i) {
    uint32_t h[2]; xflash::read(secAddr(i), reinterpret_cast<uint8_t*>(h), 8);
    if (h[0] == kMagic && h[1] >= best) { best = h[1]; bi = static_cast<int>(i); }
  }
  if (bi < 0) startSector(0, 1);
  else {
    cur_ = bi; seq_ = best; pos_ = kHead;
    uint8_t b[256];
    for (bool end = false; !end && pos_ < kSector;) {   // конец текста — первый 0xFF
      const uint32_t n = std::min<uint32_t>(sizeof b, kSector - pos_);
      xflash::read(secAddr(bi) + pos_, b, n);
      uint32_t k = 0; while (k < n && b[k] != 0xFF) ++k;
      pos_ += k; end = k < n;
    }
  }
  ok_ = true;
}

void log(const char* fmt, ...) {
  char line[400];
  const time_t t = time(nullptr);
  int n = snprintf(line, sizeof line, "#%u %us ", (unsigned)bootNo_, (unsigned)(millis() / 1000));
  if (t > 1700000000) { struct tm lt; localtime_r(&t, &lt); n += snprintf(line + n, sizeof line - n, "%02d.%02d %02d:%02d:%02d ", lt.tm_mday, lt.tm_mon + 1, lt.tm_hour, lt.tm_min, lt.tm_sec); }
  va_list ap; va_start(ap, fmt);
  n += vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
  va_end(ap);
  if (n >= static_cast<int>(sizeof line) - 1) {          // длинная строка: режем по границе буквы UTF-8, а не посередине
    n = sizeof line - 2;
    while (n > 0 && (static_cast<uint8_t>(line[n]) & 0xC0) == 0x80) --n;
  }
  for (int i = 0; i < n; ++i) if (line[i] == '\n' || static_cast<uint8_t>(line[i]) == 0xFF) line[i] = ' ';
  line[n++] = '\n';
  portENTER_CRITICAL(&mux_);
  if (ramLen_ + n <= sizeof ram_) { memcpy(ram_ + ramLen_, line, n); ramLen_ += n; } else ++dropped_;
  portEXIT_CRITICAL(&mux_);
}

void urgent() { urgent_ = true; }

void flush(bool mayBlock) {
  if (!ok_ || !ramLen_) return;
  const bool full = ramLen_ > 2200;
  if (!urgent_ && !full && millis() - lastFlush_ < 8000) return;
  if (!mayBlock && !full) return;
  char buf[sizeof ram_]; uint32_t n;
  portENTER_CRITICAL(&mux_);
  n = ramLen_; memcpy(buf, ram_, n); ramLen_ = 0;
  portEXIT_CRITICAL(&mux_);
  urgent_ = false; lastFlush_ = millis();
  if (pos_ + n > kSector) startSector((cur_ + 1) % kSectors, seq_ + 1);
  xflash::program(secAddr(cur_) + pos_, reinterpret_cast<uint8_t*>(buf), n);
  pos_ += n;
}

std::string tail(uint32_t maxBytes) {
  std::string out;
  if (ok_) {
    int order[kSectors]; uint32_t seqs[kSectors]; int cnt = 0;
    for (uint32_t i = 0; i < kSectors; ++i) {
      uint32_t h[2]; xflash::read(secAddr(i), reinterpret_cast<uint8_t*>(h), 8);
      if (h[0] != kMagic) continue;
      int j = cnt++; while (j > 0 && seqs[j - 1] > h[1]) { seqs[j] = seqs[j - 1]; order[j] = order[j - 1]; --j; }
      seqs[j] = h[1]; order[j] = static_cast<int>(i);
    }
    // с новых секторов к старым, пока хватает maxBytes; один буфер вместо цепочки копий (память в Wi-Fi-режиме в обрез)
    try {
      std::string rev;
      std::string chunk(kSector - kHead, '\0');
      for (int k = cnt - 1; k >= 0 && rev.size() < maxBytes; --k) {
        xflash::read(secAddr(order[k]) + kHead, reinterpret_cast<uint8_t*>(&chunk[0]), chunk.size());
        size_t e = chunk.find('\xFF'); if (e == std::string::npos) e = chunk.size();
        rev.insert(0, chunk, 0, e);
      }
      out.swap(rev);
    } catch (const std::bad_alloc&) { out.clear(); }
  }
  portENTER_CRITICAL(&mux_);
  out.append(ram_, ramLen_);                          // ещё не записанное — тоже видно
  portEXIT_CRITICAL(&mux_);
  for (size_t i = 0; i < out.size();) {                 // битые байты (оборванная буква) → «?», иначе JSON не разобрать
    const uint8_t c = static_cast<uint8_t>(out[i]);
    const size_t need = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    bool good = need && i + need <= out.size();
    for (size_t k = 1; good && k < need; ++k) good = (static_cast<uint8_t>(out[i + k]) & 0xC0) == 0x80;
    if (good) i += need; else { out[i] = '?'; ++i; }
  }
  if (out.size() > maxBytes) { out.erase(0, out.size() - maxBytes); const size_t nl = out.find('\n'); if (nl != std::string::npos) out.erase(0, nl + 1); }
  return out;
}

void clear() {
  if (!ok_) return;
  for (uint32_t i = 0; i < kSectors; ++i) xflash::eraseSector(secAddr(i));
  portENTER_CRITICAL(&mux_); ramLen_ = 0; portEXIT_CRITICAL(&mux_);
  startSector(0, 1);
}

}  // namespace jr
