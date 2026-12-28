# Architecture

## Действующее решение по физике и навигации — 2026-11-20

Новая физическая основа и навигация описаны в
[design/physics-navigation](design/physics-navigation/README.md).
Это проект для ревью: Jolt, игровые контроллеры и Recast/Detour с одним
владельцем физической позы. Он заменяет прежний принцип сохранения старых
movement kernels. Требования к renderer, данным и платформенной оболочке
остаются в силе. [Windows x64](design/physics-navigation/Delivery.md#переход-на-windows-x64)
разрабатываем параллельно с пилотом патрулей на 02N. До приёмки обеих веток основной сборкой остаётся x86.

Ниже — общая архитектура модернизации и исторические этапы. Для новой физики,
порядка внедрения, совместимости сохранений и приёмки приоритет имеет связанный
design-комплект. Его целевое поведение пока не реализовано.

## Цели

Архитектура RR2NW 1.0 должна:

- сохранить retail gameplay и renderer behavior до intentional changes;
- собираться современным Windows toolchain;
- работать с включенными защитами ОС;
- отделить read-only game data от user data;
- поддержать versioned saves, replay и mods;
- оставить ясные границы для запланированного перехода на x64, поздней поддержки
  Linux/macOS и authoritative host.

## Не-цели 1.0

- big-bang rewrite;
- новый 3D renderer;
- native Windows x64 любой ценой;
- Lua и native mod ABI;
- multiplayer;
- Linux/macOS packages;
- изменение баланса или дизайна без отдельного decision entry.

## Последовательность осовременивания

### Slice A: современная сборка вокруг существующего Win32

Первый modern EXE может временно использовать существующие window и DirectDraw
paths. Это переходное состояние, позволяющее раньше обнаружить compiler/ABI
проблемы и загрузить retail data.

Правило: временная legacy-зависимость должна иметь владельца, replacement
milestone и тест. Она не может бесконечно оставаться «пока работает».

### Slice B: SDL3 shell вокруг прежнего framebuffer

Старый CPU/software renderer сохраняет геометрию, растеризацию, palette и
scene behavior. SDL3 отвечает за:

- окно и lifecycle;
- input events;
- texture upload/presentation;
- fullscreen/windowed/resize/high DPI;
- timing source;
- audio device и mixing;
- базовые filesystem/user-path операции.

Это отделяет renderer algorithm от DirectDraw, не создавая новый renderer.

### Slice C: authoritative state contracts

После устойчивого запуска выделяются:

- simulation clock;
- gameplay RNG;
- input commands;
- versioned state serialization;
- replay journal;
- content/mod identity;
- Virtual Filesystem.

Именно эти seams будут позднее потреблять replay tools, mods и authoritative
network host. UI, renderer и сеть не должны иметь собственные копии gameplay
rules.

## Целевая структура

```text
src/
  app/
    GameApplication
    CommandLine
  platform/
    Window
    Input
    Audio
    Filesystem
    Timing
    Crash
  render/
    LegacyScene
    LegacyRasterizer
    FramebufferPresenter
  simulation/
    Context
    Events
    Objects
    Missions
    Commands
    Random
  state/
    SaveSchema
    LegacySaveImporter
    ReplayJournal
    StateHash
  content/
    VirtualFilesystem
    RetailData
    ModManifest
    Validation
  tools/
    DataImporter
    ContentValidator
```

Каталоги создаются только тогда, когда появляется реальная реализация. Не
следует добавлять пустые `mods` или `network` namespaces ради будущего вида.

## Build targets

Минимальная матрица до 1.0:

| Target | Compiler | Purpose |
| --- | --- | --- |
| `windows-debug` | MSVC x86 | основной developer build, assertions, PDB |
| `windows-release` | MSVC x86 | точный shipping candidate |
| `windows-asan` | MSVC или clang-cl x86 | memory safety |
| `windows-clang` | clang-cl x86 | независимые warnings и доступный UBSan |

CI конфигурирует, собирает, тестирует и запускает time-bounded smoke. GPU и
интерактивная приемка остаются поздней физической матрицей.

## Типы и ABI

- Disk/network/replay fields используют `std::int*_t` и `std::uint*_t`.
- Pointer arithmetic использует `std::uintptr_t` только на четких границах.
- `long` не используется как обещание 32-bit вне Win32-specific adapter.
- Serialized layout не зависит от `sizeof(class)` или compiler packing.
- Raw struct writes постепенно заменяются named/versioned fields.
- Legacy readers изолированы и никогда не являются current writers.

Для x86 и x64 сохраняем явную ширину полей в новых форматах данных.
Совместимость слотов проверяем в [обеих сборках](design/physics-navigation/Delivery.md#переход-на-windows-x64).

## ASM, ANG и generated code

Каждый legacy routine получает один из статусов:

- `KEEP_TEMPORARILY` — разрешен в раннем x86 vertical slice;
- `PORT_SCALAR_CPP` — переносимая эталонная реализация;
- `PORT_INTRINSICS` — оптимизация после визуального/functional parity;
- `REMOVE_UNUSED` — доказанно не входит в active build;
- `REFERENCE_ONLY` — нужен только для старого toolchain.

Scalar C++ выбирается первым, даже если медленнее. Оптимизация допускается после
image/state comparison.

Generated code никогда не исполняется из обычного heap/data memory. Если
маленький runtime codegen действительно необходим, он использует минимальный
явно выделенный buffer и переход `RW -> RX`, а не постоянный `RWX`.

## Timing

Исходный frame loop зависел от host timer. В текущем порте уже есть
`SimulationCadence`: production tick 25 ms и ограниченное догоняние. Новая
физика использует этот clock owner, а не вводит независимый timer.

Целевая модель:

```text
OS events -> input state -> N fixed simulation ticks -> render interpolation
```

Текущие 40 Hz являются политикой порта, а не измеренным retail tick rate.
Long frame может выполнить ограниченное число catch-up ticks;
spiral-of-death ограничивается и логируется.
Pause, focus loss и alt-tab имеют явные lifecycle transitions.

## In-game shell and settings ownership

The Windows in-frame shell is a command publisher, not a second game runtime.
Opening it releases every held gameplay action and pauses event/simulation
polling. The legacy timer sample is rebased during every paused frame so menu
dwell cannot leak into physics or persisted continuation clocks. Save, Load,
restart and Developer operations still execute through their existing typed
coordinators only after the rendered frame has fully ended and presented.

The renderer continues to own one 640x480 software framebuffer. Windowed,
borderless and exclusive modes scale that buffer into an aspect-correct 4:3
destination and letterbox any remaining client area. This keeps archival
viewport, panel and scene assumptions stable while the platform layer owns
window and display geometry. Video apply captures a last-known-good platform
snapshot and reverts it after 15 seconds unless the player confirms it.

Input settings name actions rather than raw archival dispatch paths. The
catalog covers 26 Player/Vehicle/map actions and retains the exact recovered
defaults. Conflict validation is context-aware: a gameplay and a map action
may share a key, while two actions admitted in the same context fail closed.
Map entry, binding capture and focus transitions neutralize physical and
semantic latches. Persisted mouse X/Y sensitivity and invert-Y use the retail
range and are applied to both the recovered attributes and legacy Hardware
owner. A bounded schema-6 config under `%LOCALAPPDATA%\RR2NW` is written by
atomic replacement; schemas 1 through 5 migrate with new defaults. Schema 6
retains the exact exclusive width, height, bit depth and refresh rate instead
of an unstable enumeration index, plus owned Effects, Player Vehicle and
Briefing/Cinematic volumes. Corrupt or
newer data falls back to safe windowed/audio defaults; `--safe-mode` bypasses
it. Developer mode is a CLI capability and is deliberately absent from the
persisted schema.

The Developer page is a read-only projection of the existing Debug owners. Its
snapshot contains the seven fixed transactions, both views of the active
`TaxiAttr -> VehicleAttr` catalog and the configured Level catalog. A shared
preflight gives every row an explicit ready/blocked state and reason; selection
of a blocked row cannot publish a request. An admitted row calls the same typed
request used by the native fallback and closes the shell before the command is
processed at the frame boundary. With no process capability the snapshot is
not ready and contains zero commands, even if `settings.cfg` is corrupt.

The in-frame shell is also the sole player-facing menu owner. Ordinary launches
and `--developer-mode` launches create no Win32 menu bar. The old `Game`/`Debug`
bar survives only behind the process-local `--native-diagnostic-menu`
capability (`--debug-menu` is a compatibility alias) for bounded automation and
emergency diagnosis. Its `WM_COMMAND` handlers still publish the same typed
requests and are inert when that capability is absent. A terminal command error
returns an ordinary player to the in-frame shell; only the explicit native
diagnostic mode may use the legacy modal error presenter.

The Win32/GDI presentation owner resolves the monitor nearest the game window,
enumerates a bounded set of exact 4:3 `DEVMODE` rows and is the only code that
may call `ChangeDisplaySettingsEx`. Before an exclusive mutation it atomically
writes `settings.cfg.display-recovery`; returning to windowed/borderless or
normal graph teardown restores the desktop mode and removes the marker. A
subsequent startup consumes a valid stale marker before applying persisted
settings; a corrupt marker restores every attached desktop device and is then
removed. UI code only publishes the existing closed-frame video command.

Exclusive focus loss temporarily restores the desktop while retaining the
marker, and focus gain reapplies the exact selected mode. A failed resume falls
back to safe 640x480 windowed presentation. Per-monitor-v2 DPI awareness is
requested before the window is created and `WM_DPICHANGED` owns the suggested
window rectangle. None of these paths changes the archival 640x480 framebuffer
or labels borderless as exclusive fullscreen.

## RNG и replay

- Не использовать libc `rand()` для нового authoritative поведения.
- PRNG algorithm и state являются частью versioned contract.
- Gameplay и cosmetic streams разделены.
- Input journal записывает commands по simulation tick.
- State hash вычисляется на канонически сериализованном authoritative state.
- Renderer, audio и diagnostic timestamps не входят в gameplay hash.

## Saves

Новый save содержит минимум:

- format version;
- engine compatibility version;
- retail/content baseline;
- active mod IDs и versions;
- level identity;
- gameplay RNG state;
- authoritative world state;
- integrity/check information.

Legacy importer читает tagged retail saves в отдельную временную модель,
валидирует ее полностью и только затем создает current state. Ошибка импорта не
должна частично менять текущую сессию.

## Virtual Filesystem

Base retail data read-only. Предлагаемый порядок разрешения:

1. explicit developer override;
2. selected mod и dependencies;
3. official parity patch;
4. normalized retail data.

User saves/config/logs не являются VFS content и находятся в user data path.
Filesystem layer нормализует separators и case policy, но сохраняет исходное
имя для diagnostics.

Schema-1 уже добавляет один безопасный каталог поверх retail `game.cfg`:
derived Level объявляет новый ID и один из девяти retail Level как физическую
базу. Legacy code продолжает работать в существующем read-only каталоге, но
VFS сначала ищет exact target под derived ID, затем под base ID. Активный ID
передается в save/LCN1 независимо от физического basename. Несколько пакетов
компонуются до Level construction: exact dependencies, active conflicts и
`load_after`/`overrides` образуют детерминированный topological mount order.
Одинаковый target требует owner-specific override; `game.cfg` не становится
записываемым или заменяемым состоянием.

## Crash and diagnostics

Release crash bundle должен содержать:

- minidump;
- symbolizable stack;
- build version/revision/compiler;
- OS and architecture;
- level/content/mod identity;
- recent input/gameplay breadcrumbs;
- последний save/replay checkpoint, если безопасно;
- sanitized settings.

Personal paths, retail media, full saves и credentials не прикладываются без
явного действия пользователя.

The maintained Windows boundary is documented in `CrashDiagnostics.md`.
Unhandled SEH is process-owned after the startup log opens; ordinary runtime
errors keep their typed error/rollback paths. A crash commits only
`crash.dmp` plus a bounded sanitized manifest under the diagnostics root. The
manifest identifies the exact PE and embedded CodeView record without storing
the embedded absolute PDB path. Dumps are local diagnostic material and are
never uploaded or included in packages automatically.

The archival `RTCHECK`/assert implementation keeps its cleanup and textual
reporting, then calls one maintained fatal observer before its original
`ExitProcess` fallback. That observer copies only bounded assertion/runtime
context, reduces a source path to its basename and raises noncontinuable
`0xE0425253`, so the same process owner writes the dump and manifest without a
modal or `getch` wait. Typed runtime errors never enter this observer. Direct
CRT abort/assert, unrelated explicit exits and debug-break-only tools remain
separate debt until their real production reachability is proven.

## Data delivery

Консервативный shipping model 1.0:

- публичный engine/tools package;
- read-only selector, принимающий полный data root оригинального CD или
  существующей установки после строгой проверки каталога;
- retail data остается на месте и не копируется в package или normalized pack;
- third-party DirectX/RSX installers не импортируются.

Нормализующий CD importer отложен: для 1.0 он не нужен и потребовал бы новый
provenance, storage, interruption/rollback и update contract. Legacy save
detector и доказанный subset `CONFIG.CFG` import остаются отдельными владельцами
и не превращают выбранное retail-дерево в writable installation.

Standalone data package возможен после отдельного подтверждения лицензии и
provenance каждого включенного семейства файлов.
