#include "tx_queue.h"

namespace wul {

const char* prioName(Prio p) {
  switch (p) {
    case Prio::Urgent: return "urgent";
    case Prio::Audio:  return "audio";
    case Prio::Volume: return "volume";
    case Prio::Light:  return "light";
    default:           return "bulk";
  }
}

static bool isSet(const Frame& f) { return f.cmd == 0x14 && !f.payload.empty(); }

Prio classify(const Frame& f) {
  if (f.cmd == 0x12 || f.cmd == 0x10) return Prio::Bulk;             // чтения
  if (!isSet(f)) return Prio::Light;
  const uint8_t p = f.payload[0];
  const size_t n = f.payload.size();
  if (p == 0x58 && n == 2) return f.payload[1] == 0x00 ? Prio::Urgent : Prio::Audio;
  if (p == 0x4F && n == 2 && f.payload[1] == 0x00) return Prio::Urgent;               // погасить кривую
  if (p == 0x4C && n == 3 && f.payload[1] == 0x00 && f.payload[2] == 0x00) return Prio::Urgent;   // лампа 0
  if (p == 0x0C && n == 3 && f.payload[1] == 0xAA && f.payload[2] == 0xAA) return Prio::Urgent;   // будильник выкл
  if (p == 0x00 && n == 3 && f.payload[1] == 0x00) return Prio::Volume;               // 14 00 00 VV
  return Prio::Light;
}

static bool isLampLevel(const Frame& f) { return isSet(f) && f.payload[0] == 0x4C && f.payload.size() == 3; }

void TxQueue::note(Prio p) {
  ++st_.pushed;
  if (size_ > st_.maxDepth) st_.maxDepth = size_;
  (void)p;
}

void TxQueue::purge(Prio p, uint8_t prop) {
  auto& d = q_[static_cast<int>(p)];
  for (auto it = d.begin(); it != d.end();) {
    if (isSet(it->f) && it->f.payload[0] == prop) { it = d.erase(it); --size_; ++st_.purged; }
    else ++it;
  }
}

bool TxQueue::push(const Frame& f, uint32_t now) {
  const Prio p = classify(f);
  auto& d = q_[static_cast<int>(p)];
  if (p == Prio::Urgent) {
    // устаревшее того же свойства ждать не должно: «погасить» не может обогнать уже стоящий «зажечь» и сам же его не отменить
    const uint8_t prop = f.payload[0];
    purge(Prio::Audio, prop); purge(Prio::Volume, prop); purge(Prio::Light, prop);
    if (prop == 0x4F) purge(Prio::Light, 0x4C);              // кривая погашена — уровень лампы до этого не нужен
    d.push_back({f, now}); ++size_; note(p);
    return true;
  }
  if (p == Prio::Volume) {                                   // одна свежая громкость
    if (!d.empty()) { d.front() = {f, d.front().at}; ++st_.coalesced; return true; }
  } else if (p == Prio::Audio) {                             // один «58» в очереди
    if (!d.empty()) { ++st_.coalesced; return true; }
  } else if (p == Prio::Light && isLampLevel(f)) {           // один свежий уровень лампы (на месте — порядок сохраняется)
    for (auto& e : d) if (isLampLevel(e.f)) { e.f = f; ++st_.coalesced; return true; }
  }
  if (size_ >= limit_) { ++st_.dropped; return false; }
  d.push_back({f, now}); ++size_; note(p);
  return true;
}

void TxQueue::pushFront(const Frame& f, uint32_t now) {
  const Prio p = classify(f);
  auto& d = q_[static_cast<int>(p)];
  if (p == Prio::Audio) { st_.purged += d.size(); size_ -= d.size(); d.clear(); }   // «58 01» заменяет ждущие «58»
  d.push_front({f, now}); ++size_; note(p);
}

void TxQueue::clear() { for (auto& d : q_) d.clear(); size_ = 0; }

Frame* TxQueue::head() {
  for (auto& d : q_) if (!d.empty()) return &d.front().f;
  return nullptr;
}

Prio TxQueue::headPrio() const {
  for (int i = 0; i < kPrioCount; ++i) if (!q_[i].empty()) return static_cast<Prio>(i);
  return Prio::Bulk;
}

void TxQueue::popSent(uint32_t now) {
  for (int i = 0; i < kPrioCount; ++i) {
    auto& d = q_[i];
    if (d.empty()) continue;
    const uint32_t w = now - d.front().at;
    if (w > st_.maxWait[i]) st_.maxWait[i] = w;
    ++st_.sentBy[i]; ++st_.sent;
    d.pop_front(); --size_;
    return;
  }
}

}  // namespace wul
