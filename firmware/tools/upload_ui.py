#!/usr/bin/env python3
"""Залить веб-панели во внешнюю флеш модуля — как файлы каталога («ui» — основная панель «/»).

  upload_ui.py [--force]

Панели в прошивку не входят: место в ней нужно под код. Пока файла «ui» нет, «/» показывает страницу-«аварийку» (мастер Wi-Fi).
Каталог внешней флеш только дописывается: повторная заливка занимает новое место (~50–80 КБ), старое не освобождается —
поэтому сначала сравниваем CRC и без изменений не льём (--force — залить всё равно). Нет места — upload_melodies.py --format
(очистка каталога) и залить мелодии и панели заново.
Нужны WUL_HOST (по умолчанию wul.local) и WUL_TOKEN (панель → «Доступ и копия»).
"""
import json, os, subprocess, sys, tempfile, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from embed_ui import main_gz  # noqa: E402

TOKEN = os.environ.get("WUL_TOKEN", "")
AUTH = ["-H", "Authorization: Bearer " + TOKEN] if TOKEN else []
HOST = "http://" + os.environ.get("WUL_HOST", "wul.local")


def post(path, body):
    out = subprocess.run(["curl", "-s", "-m", "20", *AUTH, "-XPOST", "-H", "Content-Type: application/json", HOST + path, "-d", json.dumps(body)],
                         capture_output=True, text=True).stdout
    return json.loads(out)


def put(name, data, force):
    crc = zlib.crc32(data)
    if post("/api/melodies", {"crc": name}).get("crc", 0) == crc and not force:
        print(f"{name}: уже на модуле ({len(data)} байт, CRC {crc:08x}) — не заливаю"); return True
    with tempfile.NamedTemporaryFile(suffix=".gz") as f:
        f.write(data); f.flush()
        out = subprocess.run(["curl", "-s", "-m", "120", *AUTH, "-F", f"f=@{f.name}", f"{HOST}/api/upload?name={name}"],
                             capture_output=True, text=True).stdout
    print(f"{name}: загрузка {out}")
    got = post("/api/melodies", {"crc": name}).get("crc", 0)
    print(f"{name}: CRC на модуле {got:08x}, ожидалось {crc:08x} —", "совпадает" if got == crc else "НЕ СОВПАДАЕТ")
    return got == crc


def main():
    force = "--force" in sys.argv
    ok = True
    ok &= put("ui", main_gz(), force)
    sys.exit(0 if ok else 1)


main()
