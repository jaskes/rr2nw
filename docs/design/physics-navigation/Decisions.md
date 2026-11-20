# Решения, исходники и референсы

Дата проверки публичных источников: 2026-11-20. Ссылки на upstream `master/main`
ниже объясняют подход, но **не фиксируют версии будущей зависимости**. Точные SHA,
параметры сборки и лицензии войдут в manifest этапа P0. Статус всей реализации —
[проект для ревью](README.md).

## D01. Аркадное управление и готовое физическое ядро

Выбран Jolt. Он предоставляет collision shapes/queries, rigid-body solver,
character и vehicle components. Нам нужны эти примитивы, поверх которых
остаётся небольшая игровая логика. Поддержка Windows x86 и C++17 прямо указана
в [официальном репозитории Jolt](https://github.com/jrouwe/JoltPhysics).
Переход на x64 из этого выбора не следует автоматически.

| Вариант | Оценка применительно к задаче |
| --- | --- |
| Новый полностью собственный physics engine | Можно сделать узкий motor коротким; полноценные контакты разных тел, вращение, CCD, опора и повторяемое состояние быстро расширяют ответственность. Сейчас слишком большой риск повторить нестабильность |
| Только sweep-and-slide motor поверх collision library | Подходит пешеходам; единый такой motor для тяжёлого корпуса, опор и полёта потребует значительной собственной физики. Используем готовый character там, где он подходит |
| Jolt + игровые контроллеры | Выбран: готовые низкоуровневые механизмы и ограниченный объём своей логики. Допуск по реальному benchmark обязателен |
| Bullet | Реальная резервная C++-альтернатива, не второй одновременно поддерживаемый backend. Возвращаемся к сравнению, если P0 выявит конкретный блокер Jolt |
| Новый игровой движок / полный перенос renderer | Не требуется для поставленной задачи и резко увеличивает объём миграции |

Возможности Bullet подтверждаются его [официальным репозиторием](https://github.com/bulletphysics/bullet3).
Таблица — инженерный выбор для RR2NW, **не результат сравнительного benchmark**.
Ни Jolt, ни Bullet здесь не объявляются автоматически более быстрыми.

Тяжесть решения определяется активной сценой, частотой обновлений, количеством
контактов, памятью и стоимостью запросов. Неиспользуемые виды симуляции не
создаются; editor, GPU compute, cloth, ragdoll, отдельные звенья и разрушаемые
составные машины не входят в первую реализацию. Это решение о составе нашей
системы, а не утверждение, что размер библиотечного исходника равен нулю.

## D02. Разделение цели, маршрута и исполнения

Разделение выбора поведения, steering и locomotion описано в первичной работе
[Craig Reynolds, Steering Behaviors for Autonomous Characters](https://www.red3d.com/cwr/steer/gdc99/).
В RR2NW добавляется жёсткая граница: окончательное движение принимает PhysicsWorld.
Маршрут может запросить новый курс, но не присвоить координату.

Для наземной топологии выбраны Recast и Detour. Параметры размеров, уклона и
ступени заданы в [rcConfig](https://recastnav.com/structrcConfig.html), а path
queries и ограниченное по итерациям исполнение — в
[dtNavMeshQuery](https://recastnav.com/classdtNavMeshQuery.html).
Настройки выводятся из capability profile; библиотека не знает сама, как
поворачивает наша машина.

DetourCrowd не принимается владельцем движения: его стандартный режим сам
обновляет позицию агента, как описано в [Crowd documentation](https://recastnav.com/group__crowd.html).
Для нашей интеграции это создало бы ещё одного владельца позы. Сначала используем
Detour queries и собственное ограниченное управление, не переписывая A* для ground.

Дополнительные биты результата в
[DetourStatus.h](https://github.com/recastnavigation/recastnavigation/blob/main/Detour/Include/DetourStatus.h)
подтверждают, почему недостаточно проверить только `DT_SUCCESS`.
Объёмный полёт и ориентационно-зависимые манёвры не выдаются за возможности
обычного поиска по наземным полигонам.

Если машина действительно требует последовательности forward/reverse манёвров,
ориентир — [Dolgov et al., Practical Search Techniques in Path Planning for Autonomous Driving](https://ai.stanford.edu/~ddolgov/papers/dolgov_gpp_stair08.pdf).
Из работы берётся принцип поиска с кинематическим состоянием; её результаты,
скорости и полнота не переносятся автоматически на нашу реализацию. Такой поиск
добавляется по обязательному не прошедшему сценарию, а не ради универсальности.

## D03. Один фиксированный шаг и физическая поза

[Glenn Fiedler, Fix Your Timestep!](https://gafferongames.com/post/fix_your_timestep/)
обосновывает отделение simulation dt от render cadence и ограничение догоняния.
В RR2NW такой clock уже есть; проект использует его, а не добавляет второй timer.
Выбор 40 Hz — текущее решение порта, не доказательство retail tick rate.

Различия static/dynamic/kinematic тел, callback-порядок и ограничения
детерминизма описаны в [Jolt Architecture](https://github.com/jrouwe/JoltPhysics/blob/master/Docs/Architecture.md).
Из этого следует наш контракт: стабильный порядок команд, контроль FP,
сортировка результатов и явное восстановление topology. Одна галочка
deterministic build не доказывает детерминизм миссий и AI.

## D04. Использовать компоненты с учётом их границ

| Первичный источник | Что проверено и что требуется от RR2NW |
| --- | --- |
| [CharacterVirtual.h](https://github.com/jrouwe/JoltPhysics/blob/master/Jolt/Physics/Character/CharacterVirtual.h) | Character не является обычным телом мира; inner body, character-vs-character и отдельный SaveState должны быть подключены явно |
| [CharacterVirtualTest.cpp](https://github.com/jrouwe/JoltPhysics/blob/master/Samples/Tests/Character/CharacterVirtualTest.cpp) | Upstream пример подключения; используется как отправная точка порядка обновления, а не как доказательство готовности нашей игры |
| [VehicleCollisionTester.h](https://github.com/jrouwe/JoltPhysics/blob/master/Jolt/Physics/Vehicle/VehicleCollisionTester.h) | Опорные запросы имеют фильтры и self body; эти фильтры надо согласовать с запретом опоры на Unit |
| [TrackedVehicleController.h](https://github.com/jrouwe/JoltPhysics/blob/master/Jolt/Physics/Vehicle/TrackedVehicleController.h) | Есть готовый привод гусеничной модели; не нужно моделировать физическую цепь |
| [PhysicsSystem.h](https://github.com/jrouwe/JoltPhysics/blob/master/Jolt/Physics/PhysicsSystem.h) | Лимиты contact pairs/constraints имеют реальные последствия; переполнение не должно превращаться в тихую потерю контактов |
| [Build README](https://github.com/jrouwe/JoltPhysics/blob/master/Build/README.md) | Precision, SIMD, FP и build defines фиксируются согласованно для backend и адаптера |

Это существенные условия интеграции, которые библиотека за нас не решает.

## D05. Простой C++ и явная совместимость

[C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines)
используются для конкретных правил: RAII (R.1), явные интерфейсы (I.1), управление
ownership и локальная ответственность. Это не повод вводить framework, глубокую
иерархию наследования или шаблонный универсальный physics API.

Решение проекта: несколько concrete components, значения/handles на границах,
один backend, private C++17 targets, отсутствие backend pointers в сохранениях.
Новый movement identity отделяет несовместимое состояние. Exact rollback и
загрузка проверяются до допуска нового Level, а не откладываются до релиза.

## Подтверждённая исходная архитектура RR2NW

Ссылки ниже относятся к проверенной исходной точке; номера строк со временем
изменятся. Это наблюдения по исходникам, не установленные причины всех жалоб.

| Место | Наблюдение | Следствие для нового проекта |
| --- | --- | --- |
| [CMakeLists.txt](../../../CMakeLists.txt), начало | Только Windows, обязательный 32-bit toolchain, существующие C++14 targets | Проверить новую зависимость на Win32, не менять ABI молча |
| [PEOPLE.CPP](../../../nw/ARENA/OBASE/People/PEOPLE.CPP), `pe_EVC_MOVE`, `setRoutePosition` | Разные m_onLand ветки; собственные записи позы; часть support обработки внутри проверки видимости | Убрать физику из event/camera-dependent исполнения при миграции |
| [PeopleRouteMotion.cpp](../../../nw/ARENA/OBASE/People/PeopleRouteMotion.cpp), `CorrectToCorridor` | Коррекция положения по авторскому коридору | Маршрут больше не имеет права перемещать физическое тело |
| [Nearai.cpp](../../../nw/ARENA/OBASE/Tank/Nearai.cpp), `GetStaticObstacleDist` | Статическая проверка закомментирована, возвращается viewDist | Это не готовый общий planner; не использовать как основу нового obstacle query |
| [VS_ZAV.H](../../../nw/ARENA/OBASE/Vehicle/VS_ZAV.H) | Отдельные параметры наземной/летающей модели | Извлечь паспорт поведения; не выводить механику из внешнего вида |
| [OBJMAP.H](../../../nw/INCLUDE/OBJMAP.H), `_CViewTerrain` | Есть GetHeightMap, CellSize, GetPlane | Источник импорта terrain существует, готового общего geometry API ещё нет |
| [TERRAIN.CPP](../../../nw/VIEW/TERRAIN.CPP), `GetPlane` | Преобразование landY=-z, треугольные половины ячейки, wrapped height indices | Проверять ориентацию, диагонали и границы импортёра |
| [RecoveredSceneOrderRuntime.cpp](../../../src/runtime/RecoveredSceneOrderRuntime.cpp) | Декодирование scene graph и land pieces | Использовать actual placements, не только heightmap |
| [SimulationCadence.h](../../../src/runtime/SimulationCadence.h) и [RecoveredGameServicesRuntime.cpp](../../../src/runtime/RecoveredGameServicesRuntime.cpp), `ProductionCadenceConfig` | Фиксированный tick уже 0.025 s, catch-up до 4 | Сохранить clock owner и заменить внутреннее исполнение движения |
| [LevelContinuation.md](../../LevelContinuation.md) и [SaveSlots.md](../../SaveSlots.md) | Транзакционная загрузка, fingerprints и отдельная slot envelope | Расширить owner/schema; не обещать совместимость новой физики без миграции |

## Отменённые ограничения прежнего плана

BD-150 предписывал сохранить May movement kernels и чинить видимые ошибки в
минимальной границе прежде замены. Пользователь теперь прямо потребовал новую
физическую основу. В этой части BD-150 **заменён данным проектом**. Сохранение
сценарных идентичностей, оружейной логики и проверка транзакций остаются полезными
ограничениями; старое движение не является обязательной архитектурой будущего.

Ни один источник не обещает отсутствия багов в RR2NW. Документы обосновывают
выбор, а фактическую пригодность устанавливают этапы и доказательства в
[Delivery.md](Delivery.md).
