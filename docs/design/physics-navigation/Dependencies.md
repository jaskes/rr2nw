# Закреплённые зависимости

Источник истины для загрузки: [MovementDependencies.cmake](../../../cmake/MovementDependencies.cmake).
Архивы скачиваются только из upstream и проверяются SHA-256 перед распаковкой.

| Компонент | Версия / commit | SHA-256 архива |
| --- | --- | --- |
| Jolt | 5.7.0 / `cf16769bb0ede9c45d57d06068ff0689e9702f5c` | `f612cdaca369a5ba75bb08819486d2f62703f224a17e0c10d4846e4f4105a549` |
| Recast / Detour | 1.6.0 / `b4554541b658630816dba41466eb1cefb624519e` | `aed8eb0666f9dc1177ad48a0b61b3147c9524897c3f40a3e6a9c06a95b16d5af` |

Параметры допуска: Win32, MSVC 2022, DLL CRT как в основном проекте, C++17
только на новых targets, SSE2 без AVX/SSE4 extensions, double world position,
deterministic FP policy, один поток. GPU compute, upstream examples/editor,
object stream и встроенный debug renderer/profiler выключены. Runtime diagnostics
будут принадлежать игре. Параметры библиотеки не меняют глобальные флаги legacy.

Лицензии: Jolt MIT, Recast/Detour zlib; точные тексты upstream сохранены в
[third_party/notices](../../../third_party/notices).
При включении зависимостей в игровой пакет их license notices должны входить
в пакет. Стенд пока проверяет backend отдельно от gameplay integration.
