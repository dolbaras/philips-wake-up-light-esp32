#include <cassert>
#include <cstdio>
#include "tx_queue.h"
using namespace wul;

static Frame set(uint8_t prop, std::vector<uint8_t> v) { return setProperty(prop, std::move(v)); }
static bool is(const Frame* f, uint8_t prop, std::vector<uint8_t> v) { return f && f->cmd == 0x14 && f->payload[0] == prop && f->value() == v; }

int main() {
  // классы
  assert(classify(audioStop()) == Prio::Urgent);
  assert(classify(set(0x58, {1})) == Prio::Audio && classify(set(0x58, {2})) == Prio::Audio);
  assert(classify(set(0x00, {0, 9})) == Prio::Volume);
  assert(classify(set(0x4C, {0, 0})) == Prio::Urgent);
  assert(classify(set(0x4C, {0, 7})) == Prio::Light);
  assert(classify(lightOff()) == Prio::Urgent);
  assert(classify(getProperty(0)) == Prio::Bulk);

  { // порядок: Urgent > Audio > Volume > Light > Bulk, внутри класса — FIFO
    TxQueue q; uint32_t t = 0;
    q.push(getProperty(0x00), t); q.push(set(0x42, {3}), t); q.push(set(0x43, {5}), t);
    q.push(set(0x00, {0, 8}), t); q.push(set(0x58, {2}), t); q.push(lightOff(), t);
    assert(q.size() == 6);
    assert(is(q.head(), 0x4F, {0}));                                      // «погасить» первым
    q.popSent(t); assert(is(q.head(), 0x58, {2}));                        // потом «58»
    q.popSent(t); assert(is(q.head(), 0x00, {0, 8}));                     // громкость
    q.popSent(t); assert(is(q.head(), 0x42, {3}));                        // свет/настройки по порядку
    q.popSent(t); assert(is(q.head(), 0x43, {5}));
    q.popSent(t); assert(q.head()->cmd == 0x12);                          // чтение — последним
    q.popSent(t); assert(q.empty() && q.head() == nullptr);
  }
  { // склейка громкости и «58», уровня лампы
    TxQueue q;
    q.push(set(0x00, {0, 1}), 0); q.push(set(0x00, {0, 2}), 5); q.push(set(0x00, {0, 3}), 9);
    assert(q.size() == 1 && is(q.head(), 0x00, {0, 3}) && q.stats().coalesced == 2);
    q.clear();
    q.push(set(0x58, {2}), 0); q.push(set(0x58, {2}), 1); assert(q.size() == 1);
    q.pushFront(set(0x58, {1}), 2); assert(q.size() == 1 && is(q.head(), 0x58, {1}));   // «58 01» заменил ждущий «58 02»
    q.clear();
    q.push(set(0x4C, {0, 5}), 0); q.push(set(0x42, {1}), 0); q.push(set(0x4C, {0, 9}), 0);
    assert(q.size() == 2 && is(q.head(), 0x4C, {0, 9}));                  // свежий уровень на месте старого
  }
  { // «погасить» вытесняет устаревший «зажечь» и уровни лампы
    TxQueue q;
    q.push(lightOn(), 0); q.push(set(0x4C, {0, 12}), 0); q.push(set(0x42, {2}), 0);
    q.push(lightOff(), 1);
    assert(q.size() == 2);                                                // остались «погасить» и несвязанная настройка
    assert(is(q.head(), 0x4F, {0}));
    q.popSent(2); assert(is(q.head(), 0x42, {2}));
    q.clear();
    q.push(set(0x58, {1}), 0); q.push(audioStop(), 1);
    assert(q.size() == 1 && is(q.head(), 0x58, {0}));                     // «58 01» не должен пережить «58 00»
  }
  { // лимит: обычные кадры отбрасываются, Urgent — нет
    TxQueue q(4);
    for (int i = 0; i < 4; ++i) assert(q.push(set(0x40 + i, {1}), 0));
    assert(!q.push(set(0x50, {1}), 0) && q.stats().dropped == 1);
    assert(q.push(audioStop(), 0) && q.size() == 5);
    assert(q.head()->payload[1] == 0);
  }
  { // ожидание по классам
    TxQueue q;
    q.push(set(0x42, {1}), 100); q.push(audioStop(), 150);
    q.popSent(160); q.popSent(400);
    assert(q.stats().maxWait[static_cast<int>(Prio::Urgent)] == 10);
    assert(q.stats().maxWait[static_cast<int>(Prio::Light)] == 300);
  }
  puts("ОЧЕРЕДЬ: приоритеты, склейка, вытеснение, лимит — ок");
}
