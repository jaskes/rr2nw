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
статические модели и terrain. Trigger, moving platform, animated colliders, водные режимы,
vehicle controllers, навигация, gameplay events и disk save slots этим increment не реализованы.
Спавн chassis по подвеске нельзя подменять ground placement этого rigid box.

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
не выбирает мост вместо земли под ним. Chassis placement будет отдельным
потребителем того же owner с опорными точками подвески.

Отказ возвращает `Invalid`, `DuplicateUnit`, `NoSupport`, `Occupied`,
`OutOfBounds` или `Capacity` без публикации тела. Registry node резервируется
до backend insertion. Никакие миссионные ticks для подготовки спавна не идут.
Обязательная связь этого отказа с mission transaction пока относится к P4.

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

`rr2nw_physics_retail_admission`: полный 03N, 209/418 бодрствующих тел; отдельно
режим с примерно 80% CharacterVirtual и 20% rigid boxes. 400 ticks и повтор
после restore. Подвески/навигации в этой нагрузке ещё нет.
Команды — в [tools/physics](../../../tools/physics/README.md).
