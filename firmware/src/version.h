// Версия прошивки модуля. Правила (semver): PATCH — исправления; MINOR — новые возможности, API совместим; MAJOR — несовместимое
// изменение API/формата данных. WUL_API растёт только при несовместимом изменении API — приложение и панель сверяют его.
#pragma once
#define WUL_VERSION "2.3.0"
#define WUL_API 1
#define WUL_BUILD (__DATE__ " " __TIME__)
