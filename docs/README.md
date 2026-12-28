# Документация RR2NW

Документация отделяет исторические материалы, подтвержденные эталоны и планы
современного продолжения игры. Исходный код и тесты остаются главным источником
истины для реализованного поведения; документы фиксируют продуктовые решения,
доказательства и критерии приемки.

## Основные документы

- [Кадры из игры](screenshots/README.md) — шесть карт и три кабины в 2560×1440.
- [Атлас геометрии юнитов](geometry-atlas/README.md) — листы моделей в трёх проекциях и разбор ходовой части.
- [Новая физика и навигация: architecture/design](design/physics-navigation/README.md) —
  текущее решение, требования, аркадная модель на Jolt, маршрутные запросы
  Recast/Detour, этапы замены и критерии приёмки. Пройденные игровые
  сценарии и открытые дефекты перечислены в [журнале реализации](design/physics-navigation/Progress.md).
- [NavigationAndCampaignPlan.md](NavigationAndCampaignPlan.md) — текущие
  приоритеты: новая физика и навигация всех типов юнитов, затем кампания и боевой ИИ;
  незакрытые игровые дефекты и критерии приёмки.
- [DevelopmentCheckpoint.md](DevelopmentCheckpoint.md) — проверенный
  технический checkpoint, результаты ревью и текущий порядок продолжения.
- [Roadmap.md](Roadmap.md) — Windows-first план до версии 1.0.
- [Architecture.md](Architecture.md) — общая архитектура модернизации и ссылка
  на действующий design замены физики/движения.
- [BuildPortAudit.md](BuildPortAudit.md) — измеренный legacy build graph,
  compiler blockers и порядок подключения модулей к CMake.
- [RetailParity.md](RetailParity.md) — измеренный разрыв между январским
  snapshot и официальным retail-диском.
- [CompatibilityLedger.md](CompatibilityLedger.md) — живой реестр странностей
  legacy-кода, retail-данных и сериализаторов с доказательствами, текущей
  обработкой и условиями пересмотра.
- [PlayerVehicleReadiness.md](PlayerVehicleReadiness.md) — current evidence,
  ownership gaps and the shortest gated path from the recovery observer to a
  real drivable `Vehicle.Default`.
- [ManualAcceptance.md](ManualAcceptance.md) — commands and evidence contract
  for selecting, automatically sweeping and manually checking all retail
  Levels on Windows.
- [Modding.md](Modding.md) documents the admitted schema-1 data-pack manifest,
  exact-target VFS, deterministic stacks, derived Levels,
  Vehicle/projectile/People/Tank tuning, bounded semantic startup events,
  save/content identity and deliberately deferred Lua/native APIs.
- [ModProfiles.md](ModProfiles.md) documents the bounded per-user profile
  catalog, in-frame selector, restart-only apply boundary, safe mode and CLI
  precedence.
- [WindowsPackage.md](WindowsPackage.md) documents the standalone production-
  parser mod validator, deterministic Windows ZIP/SHA-256 gate and package-
  bound Win10/Win11 manual campaign ledger.
- [DebugMenu.md](DebugMenu.md) documents the in-frame Developer catalog and the
  separately opt-in native Windows diagnostic fallback, including real
  Level-local Vehicle spawning and closed-frame rollback.
- [BehaviorDecisions.md](BehaviorDecisions.md) — принятые решения там, где
  исторические источники или возможные реализации расходятся.

## Эталоны и происхождение данных

- [ReferenceBuild.md](ReferenceBuild.md) — воспроизводимые reference-артефакты,
  автоматические проверки и необязательная legacy-сборка.
- [DataProvenance.md](DataProvenance.md) — происхождение диска, локальной
  установки, исходников и границы публикации данных.
- [../reference/reports/README.md](../reference/reports/README.md) — принятые
  агрегированные результаты M0 без retail payload и локальных путей.

## Выпуск

- [ReleaseProcess.md](ReleaseProcess.md) — ветки, версии, release gate,
  публикация и hotfix-процесс.
- [../CHANGELOG.md](../CHANGELOG.md) — уже выполненные изменения современного
  продолжения.

Локальный `WINDOWS_AGENT_HANDOFF.md` предназначен для текущего состояния
рабочей машины и не является публичной историей проекта. Диагностика, дампы,
приватные retail-данные и сохранения также не должны попадать в релизный Git.

## Replay journal

- [ReplayJournal.md](ReplayJournal.md) documents the CTJ1
  normalized-control format, focus/held-action semantics, checkpoint contract,
  local Vehicle replay proof and current limits.
- [LevelContinuation.md](LevelContinuation.md) documents the LCN1 container,
  stable capture boundary, fresh-session transactional restore, whole-world
  recapture proof and resumed Vehicle control journal.
- [SaveSlots.md](SaveSlots.md) documents the eight fixed RR2SLOT1 files,
  bounded metadata/preview envelope, in-frame broker plus optional native
  diagnostic adapter, per-user save root, atomic replacement and destroyed-Level
  disk-load proof.
