# Реализация: текущий checkpoint

Активная цель пользователя: готовое проверенное решение P0–P5. Ветка:
`codex/physics-navigation`; исходный runtime commit `4e6b282f104a`.
Дата начала: 2026-11-20. CTI/skirmish не входят в цель.

| Этап | Статус | Доказательства |
| --- | --- | --- |
| P0 | IN PROGRESS | Win32 backend build; synthetic contacts/restore; весь terrain и static geometry девяти Levels импортированы в Jolt и проверены лучами |
| P1–P4 | NOT ACCEPTED | Новая физика ещё не включена в игровую симуляцию |
| P5 | NOT ACCEPTED | Боевой AI ещё не заменён |

PHY-01, NAV-01…04, COMBAT-01 остаются открытыми. Нет нового принятого игрового
билда. Исторический `build/rc-20260906` не изменяется и не переиспользуется как
доказательство новой реализации.

## Полученные результаты

- Jolt 5.7.0 и Recast 1.6.0 закреплены по commit и SHA-256; Win32
  Debug/Release/RelWithDebInfo собираются. License notices сохранены.
  Команды повторения — в [tools/physics](../../../tools/physics/README.md).
- Стенд проверяет опору тела, CCD через стену 5 cm, встречных CharacterVirtual
  без налезания, движение шасси с четырьмя опорами и restore. Для тела и
  персонажей продолжение после restore сравнивается побитово через 2000
  подшагов, для chassis/controller — через 160 подшагов.
- Recast/Detour отличает достижимую цель от частичного пути между двумя
  разобщёнными островами. Это ещё не игровая навигация.
- C++ decoder terrain отклоняет семь вариантов повреждения/некорректных
  значений; проверяются rigid transforms, scale/reflection/NaN и нормали terrain.
- Каталог девяти Levels: 153 декларации People, 60 Vehicle, 288 записей
  model bounds; все найденные модели прочитаны. Это исходные декларации,
  не effective runtime profiles после скриптов.
- Полный импорт static + 262144 terrain cells на каждом из девяти Levels:
  367–7170 тел, 1212–28424 static rays; максимальное расхождение с геометрией
  placement менее 0.00005. Конструкция сцены около 0.6 s в RelWithDebInfo на
  этом ПК. Это не benchmark simulation tick и не доказательство игрового FPS.
- Правила импорта, отличия от legacy и оставшиеся границы:
  [GeometryImport.md](GeometryImport.md).
- Live-каталог после 40 фиксированных ticks снят для девяти Levels: 0–170
  объектов People, 0–93 Taxi, по одному Vehicle; Tank при запуске отсутствует
  и должен проверяться через миссионный spawn. Каталог включает ещё не созданных
  сценарных People (`uncreated=1`), поэтому его размер не равен активной нагрузке.
- Static-only backend добавляет около 28–31 MiB private committed memory;
  свободное VA в этих Win32 процессах более 1.9 GiB. Это замер после построения,
  не пик полной игры с navigation/actors. Пока основания для x64 не обнаружены.
- Общая RelWithDebInfo сборка успешна. Из 77 CTest 76 прошли в первом запуске;
  `windows-package-hermetic` прошёл отдельно после устранения некорректной
  унаследованной `GIT_CONFIG_COUNT` для дочернего процесса. Исходный сбой и
  повторный результат сохранены отдельно. Python decoder/scanner: 6/6.

## Обнаруженные ограничения старого запуска

`RecoveredGameServicesRuntime::InitializeSession` безусловно вызывает
`TaxiSubjectState_ProbeVehicleTransition`; probe удаляет настоящее Taxi и
восстанавливает payload в новом объекте `Taxi.VehicleTransition.Rollback`.
Это видно в live-каталоге. Совпадение payload fingerprint не означает сохранение
сценарного имени/ID. В P4 проверки такого рода нужно отделить от обычного запуска;
эта проблема пока не исправлена. Live-каталог отражает текущий runtime с его
проверками, а не заведомо чистую реконструкцию retail-сценария.

Локальные доказательства: `build/physics-admission/retail-inventory.json`,
`backend-debug.log`, `backend-release.log`, `backend-relwithdebinfo.log`, `scene-Level.*.log`, `live-Level.*.log`,
`ctest-playtest.log`, `ctest-package-retry.log`, `build-*.log`.
Каталог содержит hashes исходников; retail assets в Git не добавляются.

## Следующее

Завершить P0: live-каталог профилей и изменений геометрии, испытание всех
семейств движения на реальном участке, измерения памяти/нагрузки и проверка
полной регрессии. Затем физический owner, транзакционный spawn и сохранение
состояния P1. Старое игровое движение этим checkpoint ещё не заменено.
