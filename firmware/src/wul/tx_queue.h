// Очередь кадров к часам с приоритетами (чистый C++17, без Arduino — проверяется хост-тестами).
//
// Часы берут кадры не быстрее заданного темпа, а оригинальное приложение слало их от 32 мс. Раньше очередь была
// одной FIFO: стоп/снуз/«погасить» вставали за лампой и громкостью, громкость отставала, «58» опаздывала.
// Классы (старший вперёд): Urgent > Audio > Volume > Light > Bulk; внутри класса — по порядку.
//   Urgent  — стоп звука (58 00), погасить (4F 00, 4C 00 00), будильник выкл (0C AA AA)
//   Audio   — «58 01/02»: открыть/держать тракт звука (одна штука в очереди)
//   Volume  — громкость (14 00 00 VV): в очереди всегда один, самый свежий
//   Light   — всё остальное (лампа, настройки, время…); уровень лампы 4C 00 LL — один, самый свежий
//   Bulk    — чтения (12 …) и диагностика
// Urgent вытесняет из очереди устаревшие кадры того же свойства (иначе «4F 00» ушёл бы раньше уже стоявшего «4F EE»).
#pragma once
#include <cstdint>
#include <deque>
#include "wul_frame.h"

namespace wul {

enum class Prio : uint8_t { Urgent = 0, Audio, Volume, Light, Bulk };
constexpr int kPrioCount = 5;
const char* prioName(Prio p);
Prio classify(const Frame& f);

struct TxStats {
  uint32_t pushed = 0, sent = 0, coalesced = 0, purged = 0, dropped = 0;
  uint32_t maxWait[kPrioCount] = {0, 0, 0, 0, 0};   // самое долгое ожидание в очереди по классам, мс
  uint32_t sentBy[kPrioCount] = {0, 0, 0, 0, 0};
  size_t maxDepth = 0;
};

class TxQueue {
 public:
  explicit TxQueue(size_t limit = 64) : limit_(limit) {}

  // false — кадр не принят (очередь полна; Urgent принимается всегда)
  bool push(const Frame& f, uint32_t now);
  // в голову своего класса: «58 01» (открыть тракт) — перед всем, что уже ждёт в Audio
  void pushFront(const Frame& f, uint32_t now);

  bool empty() const { return size_ == 0; }
  size_t size() const { return size_; }
  size_t size(Prio p) const { return q_[static_cast<int>(p)].size(); }
  void clear();

  // следующий к отправке (старший класс); nullptr — пусто. Кадр можно поправить на месте (58 01 → 58 02).
  Frame* head();
  Prio headPrio() const;
  // убрать головной кадр как отправленный; ожидание — в статистику
  void popSent(uint32_t now);

  const TxStats& stats() const { return st_; }
  void resetStats() { st_ = TxStats(); }

 private:
  struct Entry { Frame f; uint32_t at; };
  void purge(Prio p, uint8_t prop);
  void note(Prio p);
  std::deque<Entry> q_[kPrioCount];
  size_t size_ = 0, limit_;
  TxStats st_;
};

}  // namespace wul
