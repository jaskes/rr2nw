# Реализация: текущий checkpoint

Активная цель пользователя: готовое проверенное решение P0–P5. Ветка:
`codex/physics-navigation`; исходный runtime commit `4e6b282f104a`.
Дата начала: 2026-11-20. CTI/skirmish не входят в цель.

| Этап | Статус | Доказательства |
| --- | --- | --- |
| P0 | IN PROGRESS | Win32 backend build; synthetic contacts/restore; весь terrain и static geometry девяти Levels импортированы в Jolt и проверены лучами |
| P1 | IN PROGRESS, NOT ACCEPTED | Owner API, транзакционный rigid spawn и exact topology restore; связи с gameplay пока нет |
| P2–P4 | NOT ACCEPTED | Новая физика ещё не включена в игровую симуляцию |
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
- Дополнительно: tracked controller проходит движение/раздельный привод и
  exact restore; flying body — тягу, hover и контакт со стеной с restore.
  Синтетическая часть повторно прошла Debug/Release/RelWithDebInfo.
- На полном static-мире 03N выполнен `--motion`: пять семейств в обоих режимах
  (1×25 ms и 2×12.5 ms). Проверенный пустой коридор: x=128, ground y=318.75,
  start z=-158, ширина 12, длина 100. Пехота/шагатель проходят 24 m,
  колёсное шасси 17.3–17.8 m, гусеничное 27.5 m, air 27.0 m. Для ground
  controllers проверено точное повторение после restore. Это один ровный
  участок, не NAV-приёмка и не финальные параметры поведения техники.
- Все девять live-сцен проверены в семи позах animation callbacks. Изменяемые
  вершины есть в 01D/01N/05D. В 01D полотно `pol_03` укорачивается снизу
  вверх на 9 m: его нельзя считать одним rigid body по `CViewBody`. Также
  деформируются флаги и `wtr_f04`; политика их коллизий ещё требует реализации.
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

## Первое ядро физического мира

Начато ядро P1, пока оставшиеся проверки P0 не закрыты. Это не принятие этапа
и не включение в игру. [PhysicsOwner.md](PhysicsOwner.md) описывает фактическую
границу API. На аналитических сценах прошли отказ без изменения мира,
выбор ground/bridge, footprint, потолок, slope, stale handles, restore состава
мира и продолжение 2000 ticks. Состояние включает историю свободных body IDs:
последующие spawn после restore тоже повторяются. На полной геометрии 03N
209/418 активных rigid bodies прошли 400 ticks и exact restore;
p95 около 0.67/1.05 ms, p99 0.77/1.57 ms. Это нижний базовый замер solver,
не смешанная нагрузка CharacterVirtual/VehicleConstraint/navigation.
Owner-тесты прошли Debug/Release/RelWithDebInfo. После переноса общих physics
targets в `src/physics` общая RelWithDebInfo сборка и все 78 CTest прошли
одним запуском; для package test использована описанная выше изоляция Git env.
Логи: `physics-owner*.log`, `build-owner-full.log`, `ctest-owner-full.log`.

В owner добавлен CharacterVirtual: общие inner bodies для запросов,
горизонтальная команда скорости, acceleration/gravity/step и отдельный state.
Debug/Release/RelWithDebInfo проверки: встречное движение без налезания, низкий Unit не
становится ступенью, движение назад, ступени 0.2/0.7 m, удаление соседа в
контакте и exact continuation 2000 ticks. После измеренного превышения бюджета
полный перебор персонажей заменён выборкой через существующий broadphase и
точным upstream checker на найденных соседях. На 03N при 167/334 персонажах
и 42/84 rigid boxes p95 снизился с 9.3/34.2 до 2.4/5.0 ms. Это ещё без
подвесок и навигации; финальная нагрузка остаётся открытой.

Live-каталог теперь содержит effective `vessel-profile` после чтения defaults:
скорость/разгон/торможение/поворот, slope/step, suspension, swim и hover/plane.
Во всех девяти Levels прогон успешен. Нельзя ограничиться hover: реальные
VehicleAttr ссылаются на plane в 01D/01N/04D/05D. Water PeopleAttr присутствуют
в 02D/02N/04D/05D, а 05D также использует два swimming vehicle profiles.

В owner включены колёсный и гусеничный controllers. В Debug/Release/RelWithDebInfo
прошли спавн по подвеске, данные колёс до первого tick без изменения состояния,
стоянка, разгон/торможение/задний ход/поворот, склон 0.4 rad, разворот на месте,
встречные машины, низкий Unit, выезд из контакта и restore нескольких constraints
после изменения состава. Колёса не выбирают Unit опорой; занятое место под колесом
отклоняется ещё до публикации. Эти проверки относятся к отдельному owner, не игре.

На полной 03N смешанная группа 167 characters + 42 wheeled/tracked chassis:
p95 3.02 ms, p99 3.51 ms; удвоенная группа 334 + 84: p95 6.97 ms, p99 7.50 ms.
Каждый прогон — 400 ticks и точное повторение после restore. Время удвоенной
группы превышает обычный целевой p95 6.25 ms; это стрессовая, не измеренная
реальная популяция. Навигация/air/water/render ещё не включены в нагрузку,
поэтому полный бюджет и игровые профили остаются открытыми.
Логи: `physics-owner-{debug,release,playtest}.log`, `physics-owner-retail.log`.
После этого increment общая RelWithDebInfo сборка и все 78 CTest прошли одним
запуском (`build-chassis-full.log`, `ctest-chassis-full.log`). Старый игровой
runtime пока не использует эти controllers.

Добавлен `FlightMotion` для hover/plane и отдельный `flight-admission`.
В трёх конфигурациях прошли зависание, climb/brake/reverse/attitude, отсутствие
hover у plane при нулевой/малой скорости, выключение тяги, контакт со стеной,
импульс до 500 m/s, встречные корпуса и exact restore. Встречный случай выявил
проникновение 0.166 m из-за порога включения CCD. После отключения порога
проверка проходит с допуском 0.005 m; наземные проверки также прошли.

Новая нагрузка на 03N после изменения CCD (209 / 418 единиц): character +
chassis p95 3.77 / 6.13 ms, p99 4.07 / 6.51 ms; mixed с частью hover/plane
p95 2.25 / 5.18 ms, p99 2.33 / 6.50 ms. Во всех режимах 400 ticks и exact
restore. Airborne участники стартуют на высоте 1000 m; это измерение owner
и контроллеров на полной сцене, не доказательство маршрута около рельефа.
Результаты: `ctest-flight-{debug,release,playtest}.log`,
`physics-owner-flight-retail.log`. Flight tuning по retail, air navigation
и видимая игровая проверка остаются открытыми.
Общая RelWithDebInfo сборка и 79/79 CTest прошли (`build-flight-full.log`,
`ctest-flight-full.log`); это технический checkpoint, не игровая приёмка.

Добавлено надводное семейство: фактический waterline, `Waterborne` spawn по
осадке/глубине, read-only `CheckPlacement`, объёмная плавучесть Jolt, тяга и
поворот. В трёх конфигурациях проходят boat tests и предыдущие movement tests.
На реальных 02D/02N/04D/05D общий тестовый корпус прошёл 42.08 m за 400 ticks
с отклонением высоты менее 0.05 m и exact restore. Уровень воды 37.5 m,
на 04D — 39.375 m. Коридор выбирает стенд; это не миссионный маршрут и не
проверка визуального placement настоящей модели корабля.
Логи: `water-retail-Level.*.log`, `ctest-water-{debug,release,playtest}.log`.
Общая RelWithDebInfo сборка и 80/80 CTest прошли (`build-water-full.log`,
`ctest-water-full.log`).

В следующем increment добавлен нейтральный подводный режим и автоматические
переходы берег/вода для Character/Wheeled/Tracked. В синтетическом стенде
прошли подводный spawn, удержание глубины, вертикальная тяга, встречные тела,
выход на сушу/возврат без скачка позиции и restore непосредственно на переходе.
На настоящей Level.02N выбран участок x=4480, z=-760 длиной 80 m, water=37.5 m.
Три тестовых профиля завершили путь в обе стороны за 1766/1727/1684 ticks;
повтор с исходного snapshot полностью совпал. Участок выбирает стенд;
это ещё не навигация до заданной цели и не проверка настоящих игровых моделей.
Логи: `swim-retail-Level.02N.log`, `ctest-swim-{debug,release,playtest}.log`.
Owner/flight/water проходят Debug и Release; общая RelWithDebInfo сборка и
80/80 CTest прошли одним запуском. Новый модуль всё ещё не подключён к игре.

## Подвижные опоры

Перед игровой интеграцией добавлены kinematic surfaces в standalone owner:
скорость опоры, ограниченные targets, перенос пассажиров, остановка и restore.
Синтетические проверки обнаружили и устранили два случая пропуска контакта:
floor constraint персонажа мешал ответу на приближающуюся стену; dynamic body
не видел быстрое kinematic движение вне speculative contact band. Скорость
поверхности теперь определяет необходимую дальность предварительного поиска.
Повороты через занятое пространство отклоняются по swept bounds; взаимодействие
с Unit, входящим в дугу после принятия команды, ещё требует проверки/решения.

На 03N при одинаковых 209/418 character+chassis p95 без moving surface:
2.90/6.06 ms; с тестовой поверхностью и лимитом 20 m/s: 3.08/6.27 ms,
p99 3.23/6.89 ms. По 400 ticks, exact restore; поверхность над картой,
поэтому это замер цены contact prediction, не настоящих animated mechanisms.
Лог: `surface-retail.log`. Static export пока не разделяет анимированные
модели и не передаёт их callbacks в owner. Деформации, animation/gameplay
clock и безопасное закрытие двери на занятом проходе остаются открытыми.
Movement tests проходят Debug/Release; общая RelWithDebInfo сборка и 81/81
CTest прошли (`build-surface-*.log`, `ctest-surface-*.log`).

Повторное code review закрыл три пропуска прежних тестов. Gravity персонажа
отключается только на `OnGround`, а не на `OnSteepGround`; проверено настоящее
приземление и скольжение по сверхлимитному склону. Плавучесть амфибий теперь
непрерывна по погружённому объёму, grounded spawn решает то же равновесие
подвески. В пяти глубинах для обоих chassis максимальная осадка после spawn
меньше 0.001 m, переключений среды на месте нет, restore точен. Для вращения
исключено ошибочное разрешение по пересечению прежних AABB: пустое место внутри
bounds наклонной стены не разрешает вращать саму стену через Unit.
Новые проверки проходят во всех трёх конфигурациях (`ctest-contact-review-*.log`,
`ctest-reviewed-runtime.log`). Повтор берегового пути 02N после этих изменений:
1764/1726/1684 ticks, точное воспроизведение (`amphibian-equilibrium-retail.log`).
Открытые ограничения вращения/зажатия, названные выше, остаются открытыми.

## Обнаруженные ограничения старого запуска

Выявлено, что `InitializeSession` безусловно запускал destructive probes:
`TaxiSubjectState_ProbeVehicleTransition` удалял настоящее Taxi и создавал
`Taxi.VehicleTransition.Rollback`; Arena также пересоздавала Vehicle.Default,
проверяла damage/death/save/restore и проигрывала будущие animation poses.
Совпадение payload fingerprint не сохраняло сценарное имя/ID.

Обычный запуск теперь отключает эти упражнения. Реальные bootstrap, привязка
анимаций и read-only проверки ресурсов/ссылок сохранены. Diagnostics включаются
явно только в disposable smoke executables и CLI `--runtime-smoke`; обычная
игра и live-каталог их не выполняют. Пропущенные probe counters не выдаются за
успешные проверки, а общая готовность игры не зависит от destructive self-tests.
Настройку нельзя включить уже после инициализации платформы/сессии.

`rr2nw_startup_admission` прошёл все девять настоящих Levels: исходный ID
Vehicle.Default сохранён, замены Taxi нет, diagnostic counters не выполнялись,
переход в loop сохраняет roster/time, затем проходят 40 обычных fixed frames.
Начальные количества юнитов: 193/209/209/177/139/103/74/92/2 для
03N/02D/02N/05D/04D/01D/06N/01N/07N. Arena smoke дополнен двумя обычными
циклами с проверкой исходного ID/имени и чистого teardown; диагностические
циклы smoke сохранены. Логи: `startup-Level.*.log`, `ctest-startup-fixture.log`.
Это исправление старого запуска и техническое доказательство; новые движение
и навигация ещё не заменили игровой runtime, видимая кампания не принята.

Локальные доказательства: `build/physics-admission/retail-inventory.json`,
`backend-debug.log`, `backend-release.log`, `backend-relwithdebinfo.log`, `scene-Level.*.log`, `live-Level.*.log`,
`ctest-playtest.log`, `ctest-package-retry.log`, `build-*.log`.
Прогон реального движения: `motion-Level.03N.log`. Время p95 в нём относится
к одному контроллеру на полной static-сцене, а не ко всему населению/навигации.
Каталог содержит hashes исходников; retail assets в Git не добавляются.

## Следующее

Завершить P0: правила изменяемой геометрии и конкретные численные профили,
нагрузка с настоящими controllers и связанные проверки. Расширить начатый
owner P1 движущимися поверхностями, queries и state; только
затем переходить к игровой интеграции. Старое игровое движение этим checkpoint
ещё не заменено.
