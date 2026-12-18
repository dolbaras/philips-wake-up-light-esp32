// MQTT + Home Assistant Discovery (этап 5 плана). Минимальный клиент MQTT 3.1.1, QoS 0, без внешних библиотек.
// Сеть — в отдельной задаче (подключение к брокеру может блокировать на секунды, а цикл loop() держит звук часов);
// всё, что трогает движок (состояние, команды), выполняется в loop(). Включается настройкой брокера (/api/mqtt), по умолчанию выключен.
#pragma once
#include <string>
#include <ArduinoJson.h>

namespace mqtt {
void loop();                                            // из loop(): публикация состояния, разбор команд; сама поднимает задачу, когда Wi-Fi есть и MQTT включён
std::string status();                                   // JSON: настройки (без пароля), подключён ли, счётчики
std::string configure(JsonObjectConst b);               // {"host","port","user","pass","enabled","prefix"}; "" — принято, иначе причина отказа
}
