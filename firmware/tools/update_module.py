#!/usr/bin/env python3
"""Безопасное обновление модуля по Wi-Fi: копия расписания → сборка и OTA → ожидание подтверждения → проверка.

  update_module.py [--ui] [--skip-build]

1. Читает /api/hello (версия до обновления) и сохраняет копию расписания и настроек в backups/wul-<время>.json (нужен WUL_TOKEN).
2. `--ui` — перед прошивкой заливает панель во внешнюю флеш (upload_ui.py).
3. `pio run -e ota -t upload` (WUL_OTA_PASS — пароль OTA; у не присвоенного модуля — wakeuplight).
4. Ждёт, пока модуль вернётся и подтвердит прошивку (~45 с), печатает версию до и после. Не вернулся за 3 мин — прошивка откатится
   сама (загрузчик вернёт прошлую); тогда смотреть журнал: GET /api/journal.
Окружение: WUL_HOST (по умолчанию wul.local), WUL_TOKEN, WUL_OTA_PASS.
"""
import json, os, subprocess, sys, time, urllib.request

HOST = os.environ.get("WUL_HOST", "wul.local")
TOKEN = os.environ.get("WUL_TOKEN", "")
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def call(path, body=None, timeout=8):
    h = {"Content-Type": "application/json"}
    if TOKEN: h["Authorization"] = "Bearer " + TOKEN
    req = urllib.request.Request(f"http://{HOST}{path}", data=None if body is None else json.dumps(body).encode(), headers=h)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read() or b"{}")


def hello():
    try: return call("/api/hello", timeout=4)
    except Exception: return None


def main():
    before = hello()
    if not before: sys.exit(f"{HOST} не отвечает (режим колонки? сначала вернуть Wi-Fi)")
    print("до обновления:", before.get("version", "?"), before.get("build", ""))
    if TOKEN or not before.get("auth"):
        try:
            data = call("/api/backup", {})
            os.makedirs(os.path.join(ROOT, "backups"), exist_ok=True)
            name = os.path.join(ROOT, "backups", time.strftime("wul-%Y%m%d-%H%M%S.json"))
            json.dump(data, open(name, "w"), ensure_ascii=False, indent=1)
            print(f"копия расписания: {name} (будильников: {len(data.get('alarms', []))})")
        except Exception as e:
            sys.exit(f"копию снять не удалось ({e}) — обновление остановлено; нужен WUL_TOKEN")
    if "--ui" in sys.argv:
        subprocess.check_call([sys.executable, os.path.join(HERE, "upload_ui.py")])
    if "--skip-build" not in sys.argv:
        subprocess.check_call(["pio", "run", "-e", "ota", "-t", "upload", "--upload-port", HOST], cwd=ROOT)
    print("жду возвращения модуля…")
    time.sleep(15)
    t0 = time.time(); after = None
    while time.time() - t0 < 180 and not after:
        after = hello(); time.sleep(3)
    if not after: sys.exit("модуль не вернулся за 3 минуты: если прошивка упала, загрузчик откатит её сам; смотрите /api/journal")
    print("модуль вернулся:", after.get("version", "?"), after.get("build", ""))
    time.sleep(50)                      # окно «на проверке»: ~45 с, питание не отключать
    last = hello()
    ok = bool(last)
    print("подтверждение:", "ок, модуль на связи" if ok else "модуль пропал (возможен откат)")
    sys.exit(0 if ok else 1)


main()
