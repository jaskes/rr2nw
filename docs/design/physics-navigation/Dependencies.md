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

## Гусеничный привод с разными радиусами

После распаковки Jolt configure применяет единственную исходную коррекцию:
[jolt-tracked-radius.patch](../../../third_party/patches/jolt-tracked-radius.patch).
[ApplyJoltPatch.cmake](../../../cmake/ApplyJoltPatch.cmake) проверяет точные SHA-256
до и после, повторный configure не меняет уже исправленный файл, постороннее
изменение останавливает configure без записи. Script, patch и исправляемый source
зарегистрированы как configure dependencies: обычный build также вызывает эту
проверку при их изменении в заполненном cache. Архив и его исходный hash остаются
прежними.

Штатные angular velocity, inertia и brake torque track заданы относительно
ведущего колеса. Однако longitudinal solver пересчитывал контактный импульс
через радиус текущего контактного колеса. При разных радиусах это создавало
взаимно противоположные силы даже при точном качении без проскальзывания:
за секунду выбега скорость падала с 6 до 3.77 m/s. Распределение тормозного
момента также зависело от радиусов неведущих колёс и отклонялось на ±25%.
Коррекция использует радиус ведущего колеса в обеих операциях. Для одинаковых
радиусов записанные результаты исходной и исправленной версии совпали точно.

Компактный `tracked-radius-admission` проверяет 16 сочетаний радиусов,
направлений и выбега/торможения, реальные контактные импульсы, импульс корпуса
и баланс механической энергии. Исходная версия проваливает выбег, коррекция
только качения — торможение; полная версия проходит Debug/Release/RelWithDebInfo.
Публичный ABI, steering и настройки Jolt не изменены, дополнительной памяти
или прохода по колёсам нет. Формулы, hashes и воспроизведение — в
[third_party/patches/README.md](../../../third_party/patches/README.md).
Это проверка backend; она не подтверждает поведение настоящего Roller в игре.

## Граница преобразований и MSVC Win32

[PhysicsTransform.h](../../../src/physics/PhysicsTransform.h) строит внутренние
rotation/rigid matrices для запросов, bounds и погружённого объёма. Три rotation
columns обязаны иметь homogeneous `W=0`. После преобразования quaternion
применяется побитовая маска `ffffffff,ffffffff,ffffffff,00000000`: XYZ остаются
побитово прежними, double translation не меняется. Все наши вызовы этой границы
используют helper, включая первоначальный cylinder cast колёс.

Причина явного инварианта — воспроизведённая ошибка генерации кода MSVC
19.40 / toolset 14.40.33807, Win32, SSE2, `/O2 /Ob2 /fp:precise`. При встраивании
double quaternion в scalar-ветку Jolt `Mat44::sRotation` упаковка `Vec4(...,0)`
сохраняла старшие 32 бита double-компонента в W. На неизменённом падающем Release
exe debugger подтвердил: для `q.z=0.7165327668190002` первая колонка получила
`W=1.8041331768035889`, побитово равный старшей половине этого double как float.
Occupancy сообщил ложное проникновение `0.2821418046951294` м. Добавление даже
неисполняемой диагностической ветки меняло register allocation и скрывало ошибку;
поэтому PASS инструментированной сборки не был принят как исправление.

В исправленном `/Ob2` disassembly маски сохранены. Проверка
[GroundFitAdmission.cpp](../../../src/movement_lab/GroundFitAdmission.cpp)
контролирует W, quaternion-derived XYZ basis и double translation; неровная
опора и submerged placement дополнительно проходят через настоящие queries.
Глобальные FP/ISA/оптимизационные флаги, допуски столкновений и Jolt source
ради этой ошибки не изменены. Upstream математический контракт:
[Mat44.inl](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Math/Mat44.inl),
[Vec4.inl](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Math/Vec4.inl).

Лицензии: Jolt MIT, Recast/Detour zlib; точные тексты upstream сохранены в
[third_party/notices](../../../third_party/notices).
При включении зависимостей в игровой пакет их license notices должны входить
в пакет. Стенд пока проверяет backend отдельно от gameplay integration.
