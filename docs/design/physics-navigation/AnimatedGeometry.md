# Анимированная геометрия: контракт адаптера

Реализованы описание частей механизма, чистое вычисление их позы по времени,
экспорт в physics owner и coordinator принятой фазы. Проверка координатора на геометрии 01D/05D прошла. При запуске с `--new-movement` городской сеанс использует тот же предел скорости механизма, что и проверка, 100 м/с. На каждом подшаге дальность опережающего контакта твёрдых тел учитывает фактическое движение механизма рядом с участником. Это сохраняет устойчивость машин под неподвижными балками и на удалённых участках дороги. Время прохождения и работа механизмов на протяжении всей миссии требуют отдельной проверки.

## Владение и координаты

[RecoveredStaticMechanismRuntime](../../../src/runtime/RecoveredStaticMechanismRuntime.cpp)
содержит единственный набор формул анимации — `ApplyPose(binding, time)`.
Рисование применяет его к настоящим модификаторам. Sampler применяет ту же
функцию и прежнюю арифметику `CViewBaseModifier` к собственной копии вершин.
Scratch-модификаторы владеют своими массивами указателей и исходных координат;
списки figures/clusters у них пусты. Они не обращаются к renderer caches,
не записывают `Session::m_viewTime` и не зависят от видимости объекта.

Исходные координаты и membership модификаторов снимаются один раз при binding
и разделяются между размещениями модели. Перекрывающиеся модификаторы обязаны
иметь одинаковую исходную координату общей вершины. Все семь семейств формул
сохранены при рефакторинге; время стало явным аргументом. Скорость и фазовый
сдвиг остаются прежними детерминированными параметрами каждого размещения.

[LegacyAnimatedGeometry](../../../src/runtime/LegacyAnimatedGeometry.h) выдаёт:

- ключ `{scene placement, base set, body}` в порядке декодирования данной версии
  карты; указатель процесса идентификатором не служит;
- общие исходные вершины, face topology и индексы вершин тела в LOD 0;
- остаточную матрицу placement после `ApplyModelUsage`;
- для rigid — model-space delta к исходным вершинам; world pose получается
  последующим применением placement;
- для изменяемого box — центр, ортонормированные правые оси и half extents
  в той же базе модели, включая явное состояние `empty`;
- для флага — исходную топологию и вычисленные вершины листа.

Адаптер живёт не дольше сцены и её mechanism bindings. Неизвестный callback,
неподдержанный morph, диапазон collision faces или неконечные координаты
отклоняются. `PortalCallback` допускается как известный callback без движения.
Участие флагов в collision не меняется самим фактом их классификации.

## Доказанные классы

| Класс | Условие допуска |
| --- | --- |
| Fixed | Ни один модификатор не меняет вершины тела |
| Rigid | Каждый затрагивающий модификатор действует на все вершины тела; его операции — rigid transforms |
| ResizingBox | Восемь различных углов, шесть quad-граней с четырьмя различными вершинами, полная замкнутая граница box; один ограниченный перенос двигает ровно одну крышку вдоль её нормали |
| CosmeticFlag | Известное семейство flag, две противоположно ориентированные грани одного исходно плоского листа; это явное описание, не разрешение молча удалить collision |

Для box проверяются все вершины, ортогональность рёбер, incidence граней,
membership крышки и полный диапазон формулы переноса. Sampling дополнительно
проверяет каждую вершину rigid/box против полученной позы с допуском `1e-7`
legacy units. Несколько удачно выбранных времён не служат доказательством
неизменяемости формы на всём цикле.

| Retail-модель / body, индексы с нуля | Фактическая деформация | Полная высота по исходной Y |
| --- | --- | --- |
| `pol_03`, body 5 | Четыре нижние вершины Door: `y=7+9s`; верхние остаются на `y=16` | `[0, 9]` |
| `wtr_f04`, body 2 | Tube: верхние четыре вершины смещаются на `0.02 × axis5 × sin(35t)` | `[7.2083571055, 7.3474624303]` |
| `wtr_f04`, body 14 | Porsh2T: нижние четыре вершины смещаются на `0.4 × axis5 × (1−sin(speed×t+1.57))` | `[1.1028490295, 3.8849555268]` |
| `wtr_f04`, body 15 | Porsh1T: нижние четыре вершины смещаются на `0.34 × axis5 × (−1+sin(speed×t+1.57))` | `[1.1128425989, 3.4776331216]` |

У WTR `axis5.y = −3.4776331216116367`; остальные компоненты нулевые с точностью
хранения. Интервалы следуют из `sin ∈ [−1,1]`, независимо от скорости/фазы.
У Door период 60 s: открывание 10–10.5 s, открыто 10.5–39.5 s, закрывание
39.5–40 s; вне этого окна `s=0`. Полностью открытая дверь имеет нулевой объём.
`empty` определяется нулевым normal separation четырёх пар крышки вдоль
authored translation axis и всегда сопровождается ровно нулевым half extent.
Положительное малое раскрытие не округляется до пустоты. В retail-вершинах
есть tangential Z-шум порядка `4e-30`, поэтому полное побитовое совпадение XYZ
не является условием схлопывания по нормали.
Её движущаяся крышка проходит 18 units/s, центр — 9 units/s: velocity центра
не описывает скорость деформируемой поверхности.

По всем размещениям `pol_03` на 01D/01N и `wtr_f04` на 05D повороты различаются,
поэтому `ClaimModelUsage` не запекает общий поворот этих двух моделей: приведённая
Y совпадает с decoded base. Общий алгоритм всё равно выводит оси из декодированных
рёбер и использует действующий `GetDir`, как описано в [GeometryImport](GeometryImport.md).
SHA-256 проверенных ресурсов:

| Ресурс | SHA-256 |
| --- | --- |
| `Level.01D/POL_03.VBC`, идентичен 01N | `7103f8c326f81dae6897998619f51a695d642c781792f1c4e08d9bf08b853bfb` |
| `Level.05D/WTR_F04.VBC` | `e4bd8da8c91a2a972609744ee4c21450e3841be3366c9f19442f3f086e2a5935` |

## Проверка и граница готовности

[Descriptor admission](../../../src/movement_lab/AnimatedGeometryDescriptorAdmission.cpp)
проверяет переходы двери, отрицательное время, большой конечный timestamp,
независимость от порядка вызовов, сохранение caller clock, вершин и доступных
face caches. Отдельный parity helper сравнивает чистую выборку со всеми вершинами
после уже вызванного renderer callback в одноразовом admission-процессе;
допуск parity — `1e-10`.

Проверено 21.11.2026 на всех девяти retail Levels, включая canonical `empty`,
near-open положительную толщину и центрирование физических частей:

| Level | Placements | Fixed | Rigid | Box | Flag sheets | Max vertex error |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 01D | 97 | 535 | 250 | 3 | 12 | `1.43e-14` |
| 01N | 97 | 535 | 250 | 3 | 12 | `1.43e-14` |
| 05D | 13 | 165 | 92 | 24 | 8 | `1.59e-14` |
| 02D, 02N, 03N, 04D, 06N, 07N | 0 | 0 | 0 | 0 | 0 | 0 |

Логи: `build/physics-admission/animated-descriptors-Level.*.log`; все девять
завершаются `live-catalog PASS` и содержат `animation-world PASS`.
Полная регрессия проекта фиксируется отдельно в [Progress](Progress.md).

Новый [LegacyAnimatedWorld](../../../src/runtime/LegacyAnimatedWorld.h) экспортирует
начальную сцену: заменяет animated aggregate на fixed/rigid части и box surfaces,
уплотняет список моделей и хранит отображение исходных ключей в новые индексы.
Mesh каждого fixed/rigid тела центрируется по его AABB; центр хранится в mapping
и компенсируется в initial pose и каждом следующем target. Это сохраняет все
world-space вершины и даёт физическому телу собственную систему координат:
радиус вращения не должен включать расстояние детали до общего origin всей
модели. При допуске проверяется каждая world-space вершина с допуском `1e-7`.
Проверенные листы можно исключить только явной политикой
`DecorativeNonColliding`; poles и остальные тела сохраняются. Матрицы превращает
в `Pose` общий `PoseForPlacement`. `ProposeLegacyAnimatedPlacement` выдаёт один
предлагаемый batch, ничего не фиксируя. Lookup использует индекс, построенный
при export, а не пересобирает таблицу всей карты на каждый placement.

[World admission](../../../src/movement_lab/AnimatedWorldAdmission.cpp)
прошёл для полной сцены с terrain: 400 физических тиков, initial-pose parity,
контроль mapping, отказ некорректного mixed batch без частичного commit и точный
replay после restore. Mixed batch проверен на 05D, где у одного WTR placement
есть и rigid, и box части. Он не создаёт gameplay Units. Скорость 100 units/s
в этом допуске — явный предел owner, не доказанная
верхняя граница всех authored движений; отказ сообщает механизм, placement и время.
Параметры окна задаются явно: baseline `(initialTime=0, ticks=400)`, для дверей
дополнительно `(9.5, 40)` и `(39.0, 40)` при fixed step 25 ms. Одно окно 0–10 s
не охватывает открывание или закрывание. Оба дополнительных окна прошли на 01D
и 01N с восстановлением/replay; максимальная ошибка world-space вершин после
смены local origin — `1.02e-12` при допуске `1e-7`.

| Level | Физических placements / boxes | Чистый sampler, mean ms/tick | World baseline p95 / p99, ms |
| --- | ---: | ---: | ---: |
| 01D | 5660 / 3 | 1.340 | 2.555 / 2.841 |
| 01N | 5660 / 3 | 1.262 | 2.971 / 3.398 |
| 05D | 5324 / 24 | 0.392 | 1.147 / 1.425 |

Sampler измерен за 400 проходов всех механизмов. World timing включает proposals,
атомарную передачу поз/размеров и `Tick`. Максимальный p99 среди дополнительных
окон — 4.123 ms на открывании 01N. Это замеры данного ПК без gameplay Units,
а не бюджет нагруженной миссии. Scratch storage пока выделяется на вызов.

Повторить из корня репозитория после конфигурации стенда:

```powershell
cmake --build build/windows-msvc-x86 --config RelWithDebInfo --target rr2nw_live_profile_admission
& .\build\windows-msvc-x86\src\movement_lab\RelWithDebInfo\rr2nw_live_profile_admission.exe "E:\Games\The Next Worlds\Level.01D" --animations
```

Флаг `--animations` включает world-проверку и автоматически добавляет два
окна двери на 01D/01N. Без него выполняется descriptor/callback admission.

## Принятая фаза и renderer

[LegacyAnimatedClock](../../../src/runtime/LegacyAnimatedClock.h) принадлежит
одному Level и живёт меньше его scene, immutable geometry/mapping и physics
owner. Конструктор проверяет начальные physical poses и размеры против
`initialTime` до получения renderer lease. У каждого placement — целое число
принятых шагов; authored time равен `initialTime + acceptedSteps × 1/40`.
Отклонённый из-за `Occupied` mixed batch удерживает всю фазу механизма.
`Invalid`, `SpeedLimit`, `OutOfBounds` — ошибки, а не бессрочное ожидание.

Один fixed tick выполняется как `PrepareTick → PhysicsWorld::Tick → CommitTick`.
Prepare сначала строит все proposals; затем передаёт каждый механизм отдельным
атомарным batch. Между разными механизмами общей атомарности нет: поздняя
ошибка может оставить ранние box updates и rigid targets в physics owner.
Commit публикует все принятые времена только после ровно одного завершённого
physical tick. Callback читает опубликованное время своего binding;
`Session::m_viewTime` не меняется, видимость не участвует в принятии фазы.

**После любого исключения Level обязан прекратить и рисование, и тики до
успешного paired Restore либо teardown.** Во время Prepare/Tick/Commit рисование
также запрещено. Catch вызывает `FailTick`; продолжать кадр нельзя. Сохранённая
предыдущая renderer phase — не rollback физики и не разрешение скрыть ошибку
старой картинкой. Callback не бросает исключение ради этого контроля: draw gate
принадлежит будущему владельцу Level. `Read` возвращает предыдущую committed
phase и в Faulted только для диагностики.

Checkpoint содержит physics snapshot, binding generation/owner, начальное время
и счётчики шагов. Capture разрешён только на committed boundary. Restore сначала
проверяет/выделяет данные и собирает physics replacement, затем публикует времена
без allocation или callback. Snapshot другого owner/generation отклоняется.
Binding reset инвалидирует lease до уничтожения ссылок; stale release/destructor
не снимает нового owner. Без lease тот же callback использует прежний Session clock.

[Clock admission](../../../src/movement_lab/AnimatedClockAdmission.cpp) содержит
реальную дверь с grounded blocker, mixed WTR с blocker, удержание всей фазы,
освобождение и exact replay, сравнение всех физических частей и renderer vertices.
Также проверяются поздний fatal batch после ранних принятых batches, failed publication
после завершённого Tick, invalid last entry без частичной записи, stale lease и
runtime release/reinitialize.

21.11.2026 этот admission прошёл на полной scene/terrain 01D и 05D в
Debug, Release и RelWithDebInfo:

| Level / механизм | Placement | Удержание | Принятая фаза при блокировке | После удаления blocker |
| --- | ---: | ---: | ---: | --- |
| 01D / `pol_03` | 3486 | 45 ticks | 39.875 s | 40 последовательных принятых шагов |
| 05D / `wtr_f04` | 619 | 30 ticks | 0.1 s | 40 последовательных принятых шагов |

В обоих случаях checkpoint восстановлен точно, повторное освобождение/продолжение
дало то же физическое состояние; callback vertices совпали с принятой фазой всех
bindings, caller Session clock не изменился. Protocol cases выше также прошли.
Логи: `build/physics-admission/animation-clock-Level.01D.log` и
`build/physics-admission/animation-clock-Level.05D.log`; оба содержат
`animation-clock-protocol PASS` и завершаются `live-catalog PASS`.
Другие конфигурации: `animation-clock-{Debug,Release}-Level.{01D,05D}.log`
в том же каталоге. Это отдельные запуски собранных исполняемых файлов.

Blockers синтетические: grounded box в проёме реальной двери и маленький airborne
box над реальной крышкой WTR. Это проверка взаимодействия с настоящей геометрией
механизмов в physics owner, не игровой playtest. Проход игрового юнита через дверь,
движение рядом с вращающимися деталями, draw gate полноценного Level и видимая
игровая синхронизация остаются непроверенными. Отдельный benchmark нового
coordinator пока не снят; timings выше относятся к предыдущему world admission.

### Восстановление в новом процессе

Файл `MCK1` объединяет [физический снимок PHW1](PhysicsOwner.md), начало шкалы
времени и число принятых шагов каждого механизма на одном тике. При чтении
координатор сверяет список механизмов, тик, размеры и позы их деталей с
авторской фазой в отдельном физическом мире. Только после совпадения он
заменяет живой мир и публикует фазы через текущего владельца сцены. Проверка
согласованности отклоняет и файл с верной контрольной суммой, если фаза двери
или водяного колеса расходится с коллизией.

В двух отдельных процессах RelWithDebInfo дверь 01D и колесо 05D продолжили
движение после загрузки и удаления блокирующего тела. Через 40 тиков физика
и фазы побайтно совпали с непрерывным прогоном. Вершины из обратного вызова
отрисовки совпали с геометрией принятой фазы. Повторить для каждой карты
можно из корня репозитория.

```powershell
$lab = 'build/windows-msvc-x86/src/movement_lab/RelWithDebInfo/rr2nw_live_profile_admission.exe'
foreach ($level in '01D', '05D') {
    $map = "E:/Games/The Next Worlds/Level.$level"
    $file = "build/physics-admission/$level-held.mck"
    & $lab $map --animation-clock --write-archive $file
    if ($LASTEXITCODE) { throw "Archive write failed for $level" }
    & $lab $map --animation-clock --read-archive $file
    if ($LASTEXITCODE) { throw "Archive restore failed for $level" }
}
```

Для backend достаточно стандартных Jolt shapes: rigid части и точный Box
для доказанных cap morphs. Изменение shape поддерживает
[BodyInterface::SetShape, закреплённый Jolt 5.7](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Body/BodyInterface.h).
Нулевой объём требует явного отсутствия solid shape: нулевой scale запрещён
в [ScaledShape](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Collision/Shape/ScaledShape.h).
Проверку вновь занимаемого объёма выполняет physics owner. В игровом режиме
`--new-movement` сеанс уровня запрашивает перемещение механизма перед
физическим тиком и публикует принятую фазу после него.
[Цикл уровня](../../../src/runtime/LegacyLevelMovement.cpp)
Surface velocity из Jolt нельзя считать решением
нормального движения крышки: она участвует в касательных friction constraints
в [ContactConstraintManager](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Constraints/ContactConstraintManager.cpp).
