# Фактическая реализация PhysicsWorld

`src/physics/PhysicsWorld.h/.cpp` — первый owner P1. Он ещё не подключён к
игровым объектам. Общая целевая схема остаётся в [Architecture.md](Architecture.md),
статус и результаты — в [Progress.md](Progress.md).

## Ответственность и границы

Мир хранит immutable geometry, таблицу `UnitId → body`, закрытые Jolt IDs,
контактную симуляцию и номер фиксированного tick. Внешний код получает
`BodyHandle {unit, generation}` и подтверждённые pose/velocities. Свободного
`SetPosition` нет. После удаления/восстановления старые handles отклоняются;
адаптер заново разрешает сохранённый UnitId через `Find`.

Сейчас поддержаны dynamic box/capsule, CharacterVirtual с отдельным inner body,
колёсные/гусеничные chassis, статические модели и terrain. Trigger, moving platform,
animated colliders, воздушные/водные режимы, навигация, gameplay events и disk save
slots этим increment не реализованы. Это ещё не принятые P1/P2.

`MoveCharacter` принимает желаемую горизонтальную скорость; controller ограничивает
скорость/ускорение и применяет gravity/step-up/down. Перед step-up проверяются
соседние Unit: обычный юнит не становится ступенью. Ходьба не вызывает legacy
переносы позы. Отдельно проверяются встречные персонажи, низкий Unit, возврат
назад, разрешённая/запрещённая ступень и удаление соседа во время контакта.

Character-vs-character берёт кандидатов из существующего broadphase по inner
bodies, затем вызывает точный upstream checker. Общий список всех персонажей
не перебирается для каждого запроса; второй spatial index не создаётся.
Swept bounds включают padding, separation distance и округление float bounds.
Кандидаты сортируются по стабильному CharacterID, который задан из backend ID.

## Спавн

`SpawnRequest` задаёт режим, форму и габариты, массу, позу, ограниченный диапазон
поиска опоры и при необходимости конкретную поверхность. Grounded игнорирует
высоту маркера при выборе опорной позы. Выбранная плоскость задаёт наклон;
проверяются slope, все опорные углы box / нижняя точка capsule, полный объём,
потолок, другие тела и границы. Луч сверху за пределами заданного диапазона
не выбирает мост вместо земли под ним. Character остаётся вертикальным;
наклонённая входная поза отклоняется также для Airborne.

Chassis размещается по опорам подвески. Жёсткость рассчитывается из массы,
числа колёс и заданного rest compression; начальное сжатие учитывает нормальную
составляющую веса на склоне. Проверяются корпус, каждый wheel cylinder и опора
каждого колеса. Оси упорядочены, разделены, симметричны и центрированы относительно
массы. До первого tick `ReadWheels` использует тот же native collision tester:
первый кадр получает настоящие контакты/длины подвески без скрытого шага мира.
Номер создания тела сохраняется, поэтому это работает и после раннего restore.

Отказ возвращает `Invalid`, `DuplicateUnit`, `NoSupport`, `Occupied`,
`OutOfBounds` или `Capacity` без публикации тела. Registry node резервируется
до backend insertion. Никакие миссионные ticks для подготовки спавна не идут.
Обязательная связь этого отказа с mission transaction пока относится к P4.

## Chassis controller

`ChassisMotion` владеет VehicleConstraint и его step listener через RAII;
тело принадлежит миру. При удалении сначала отсоединяется controller.
`Drive` задаёт signed speed и steering. Колёса поворачивают переднюю ось;
гусеницы меняют отношение скоростей бортов и могут поворачиваться на месте.
Скорость разворота ограничена `pivotTurnRate`. Ручная передача ±1, постоянная
кривая момента и регулятор скорости не вводят игровое переключение передач.
Положительный steering при движении вперёд поворачивает +Z к +X.

Колёсные запросы используют только static support. Перед движением проверяется
полный габарит корпуса/подвески против Unit с запасом двух тормозных путей;
обнаруженный сосед вызывает торможение. Выезд из контакта разрешён по настоящей
оси проникновения, а не условной нормали cast. Для разворота на месте проверяется
консервативный круговой габарит. Это защита контакта, не обход и не planner.

Текущее сухое покрытие имеет явный friction 0.8. Боковое сцепление гусениц
выделено в profile, чтобы skid turn не блокировался настройками тяжёлого
реалистичного танка. Эти параметры — инженерный baseline: совпадение с retail
разгоном, сцеплением, камерой и управлением ещё не принято. Регулятор скорости
на уклоне допускает снижение фактической скорости; профиль не обещает её
жёсткого поддержания. Проверки пока не закрывают все препятствия и карты.

Использованные upstream контракты закреплены версией Jolt 5.7.0:
[VehicleConstraint](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Vehicle/VehicleConstraint.cpp),
[tracked drive](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Vehicle/TrackedVehicleController.cpp),
[shape cast settings](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Collision/ShapeCast.h).

## Время и восстановление

`Tick()` исполняет два подшага по 12.5 ms. Ошибка ёмкости solver останавливает
мир и запрещает capture/продолжение; её нельзя превратить в пропуск контактов.

`WorldSnapshot` — непрозрачный in-memory checkpoint той же immutable geometry.
Содержит semantic body definitions, точные backend IDs, историю свободных
слотов/sequence numbers, номер tick и Jolt stream. Backend stream сам по себе
не восстанавливает topology и историю allocator. Новые тела получают явно
выбранные IDs, поэтому будущий spawn после загрузки воспроизводим.
Для CharacterVirtual дополнительно сохраняются его отдельный stream и команда
желаемой скорости. Его inner body входит в PhysicsSystem stream.
Для chassis сохраняются команды и фактический порядок constraints: после
удаления порядок backend может отличаться от UnitId. Колёса, подвеска и привод
содержатся в native stream; одних pose/velocities для повторения недостаточно.

Restore строит отдельный мир, создаёт сохранённый состав с точными IDs,
восстанавливает backend state и сравнивает повторный stream. Только после
этого меняет owner. На любом отказе старый мир сохраняется. Требуется пиковая
память двух миров; геометрическое описание разделяется, backend shapes пока
строятся заново. Восстановление из другого geometry object и пустой snapshot
отклоняются. Внешний сериализованный save format, его проверка на повреждение
и simulation identity ещё не реализованы; этот API не выдаётся за готовый save.

## Проверки

`physics-world-admission`: ground/bridge, occupied/ceiling/overhang, invalid
inputs, capacity refusal/reuse, slope/footprint, stale handles; изменение
topology и повторение 2000 ticks, два restore подряд, чужой snapshot,
будущие spawn после восстановления свободных IDs.
Chassis: первый кадр, стоянка, drive/brake/reverse/steer, удержание и подъём
по склону 0.4 rad, pivot в обе стороны, встречные машины, низкий Unit,
выезд назад, отказ поворота рядом с соседом и восстановление нескольких
constraints после удаления/создания. Это синтетические упражнения.

`rr2nw_physics_retail_admission`: полный 03N, 209/418 бодрствующих тел; отдельно
режим с примерно 80% CharacterVirtual и 20% rigid boxes; затем режим с теми же
персонажами и колёсными/гусеничными chassis вместо boxes. 400 ticks и повтор
после restore. Навигации, air/water и renderer в этой нагрузке ещё нет.
Команды — в [tools/physics](../../../tools/physics/README.md).
