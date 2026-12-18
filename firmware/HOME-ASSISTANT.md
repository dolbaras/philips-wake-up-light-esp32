# Home Assistant через MQTT

Модуль сам публикует сущности в Home Assistant (MQTT Discovery) и принимает команды. Ничего ставить в HA не нужно:
достаточно MQTT-брокера (Mosquitto) и включённой в HA интеграции MQTT.

## Настройка
1. Брокер должен слушать сеть, не только `127.0.0.1`, и желательно требовать пароль. Пример для Mosquitto 2.x
   (`/etc/mosquitto/mosquitto.conf`; HA и локальные службы остаются на `127.0.0.1:1883` без пароля):

       per_listener_settings true
       listener 1883 127.0.0.1
       allow_anonymous true
       listener 1884 0.0.0.0
       allow_anonymous false
       password_file /etc/mosquitto/wul.passwd

   Пользователь: `mosquitto_passwd -c /etc/mosquitto/wul.passwd wul`, затем перезапуск брокера.
2. Сказать модулю, куда подключаться (нужен токен доступа, см. API.md → «Доступ»):

       curl -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/json' -XPOST http://wul.local/api/mqtt \
         -d '{"host":"192.168.1.10","port":1884,"user":"wul","pass":"…","enabled":true}'

   Настройки лежат в NVS модуля (раздел `mqtt`), не в репозитории; применяются сразу, без перезагрузки.
   `GET /api/mqtt` — состояние (пароль не показывается): `connected`, `connects`, `fails`, `sent`, `received`.
3. В HA (Настройки → Устройства) появится устройство «Wake-up Light» (Philips HF3550 + ESP32).

## Сущности
| Тип | Сущность | Команда/источник |
|---|---|---|
| light | Лампа (яркость 1–20 → шкала HA) | вкл/яркость → `/api/light`, выкл → `/api/light/off` |
| switch | Звук; Индикатор на плате; Подтверждать телефоны | `/api/sound`, `/api/settings` |
| number | Громкость часов 0–20; Усиление сигнала 10–100 %; Длительность заката 5–60 мин | `/api/volume`, `/api/settings`, `/api/dusk` |
| button | Закат: старт / стоп; Будильник: стоп / снуз; Погасить лампу | `/api/dusk/start`, `/api/dusk/stop`, `/api/alarm/stop`, `/api/alarm/snooze`, `/api/light/off` |
| sensor | Режим (idle/sunrise/ringing/snoozed/dusk); Следующий будильник; Сигнал Wi-Fi; Свободная память; Время работы; Версия | `…/state` |
| binary_sensor | Часы на связи; Звонит будильник | `…/state` |

Топики: `wakeuplight/<id>/state` (JSON), `…/light` (JSON-схема лампы), `…/status` (`online`/`offline`, завещание),
`…/set/<имя>` (команды), `homeassistant/<тип>/<id>/<имя>/config` (discovery, retain). `<id>` — `wakeuplight_xxxx` по имени модуля.
Префикс (`wakeuplight`) меняется в настройках (`"prefix"`).

## Нюансы
- **Режим колонки Bluetooth выключает Wi-Fi** (памяти не хватает на оба): сущности уходят в `unavailable`
  (по завещанию), вернутся сами после возврата Wi-Fi.
- Лампу нельзя менять во время рассвета/заката — команда игнорируется.
- Состояние публикуется при изменении (не чаще раза в секунду) и раз в минуту.
- Проверка без брокера: `tools/mqtt_probe.py` — мини-брокер, печатает всё, что публикует модуль, и шлёт команды.
- Память: клиент ≈ 30 КБ флеш, задача 8 КБ ОЗУ; в режиме колонки не запускается.
