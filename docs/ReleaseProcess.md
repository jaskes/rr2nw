# Release process

## Ветки

- `master` — ветка по умолчанию на GitHub. Она обновляется только при выпуске версий.
- `develop` — ветка разработки. Изменения кода, инструментов, документации
  и оформления проекта сначала попадают сюда.

Для очередного выпуска владелец проверяет кандидата из `develop` и после
приёмки переносит его в `master` отдельным коммитом слияния. Затем ставит
тег и публикует выпуск. Для этого слияния публичный pull request не нужен.

Remotes должны иметь однозначные роли:

- `origin` должен указывать на `jaskes/rr2nw`;
- `upstream` должен указывать на `Marisa-Chan/rr2nw`.

В `upstream` проект никогда не выполняет push. Permanent branches и
опубликованные tags не force-push и не переписываются.

## Тестовая сборка для игроков

Для предварительной версии укажите новый тег вида `v0.1.0-preview.3` в
`packaging/windows/preview-tag.txt` и обновите ссылки в обоих README и
`packaging/windows/preview-notes.md`. Сначала внесите изменения в `develop`.
Переносите в `master` только согласованный состав выпуска.

В `develop` задача Windows собирает клиент без данных. Для автономного выпуска
подготовьте на Windows 64-разрядный клиент и входной архив из проверенных
данных Logos. Папка `$data` содержит чистое дерево с диска, `$nav` содержит
подкаталог `02N` с двумя файлами `.navpack`, `.turn` и `.walk` из принятой
сборки. В `$cockpitSource` нужны `panels.json`, `mounts.json`, `checks.json` и
каталог `png` с 27 утверждёнными фонами. Сборщик проверяет исходные PNL и
готовит по одному файлу на каждый уникальный фон. Одинаковые PNL продолжают
загружать прицелы со своей карты. В `$masters` укажите каталог с 16
проверенными MP4 без звука и надписей. У каждого файла сохраняется число
кадров исходного FLC, 1920×1440, 15 кадров/с, BT.709. Проверка читает
исходный FLC и его пару по отпечаткам в `nw/GRAPH/FlicSet.inc`. Она также
проверяет возврат к оригиналу при отсутствии файла, изменении исходника,
ошибке целостности и пропуске кадра. На чистой Windows без Media Foundation
клиент использует FLC. Для подготовки и независимой проверки материалов
нужны Python 3.11 или новее с Pillow и NumPy, FFmpeg и FFprobe. Выберите
новый выходной каталог. В игре эти инструменты не требуются.
Для проверки уже собранного клиента используйте
[протокол съёмки кабин и проверки брифингов](PresentationChecks.md).

```powershell
$tag = (Get-Content packaging/windows/preview-tag.txt -Raw).Trim()
$out = "build/publish-$tag"
python -B tools/release/build_preview.py --output $out
python -B tools/release/pack_cockpits.py $data $cockpitSource "$out/cockpits-qhd"
cmake --build build/windows-msvc-x64 --config Release --target flic_picture_check
python -B tools/release/check_flic_hd.py $data $masters build/windows-msvc-x64/Release/flic_picture_check.exe "$out/movie-qa"
if ($LASTEXITCODE) { throw 'check_flic_hd' }
python -B tools/release/preview_content.py pack $data $nav $out --cockpits "$out/cockpits-qhd" --movies $masters
python -B tools/release/preview_content.py assemble "$out/RR2NW-Client-x64.zip" "$out/campaign-input.zip" $out (git rev-parse HEAD)
```

Проверьте новую игру и продолжение из распакованной папки. До слияния в
`master` поместите входной архив в черновик выпуска. Тег создаётся при
публикации. Не переносите и не перезаписывайте существующие теги.

```powershell
gh release create $tag "$out/campaign-input.zip" --repo jaskes/rr2nw --draft --prerelease --target master --title "RR2NW · $tag" --notes-file packaging/windows/preview-notes.md
```

После успешных проверок Debug и Release x86 и x64 задача `publish-preview`
собирает автономный ZIP из нового клиента `master` и черновика. Она проверяет
SHA-256 дерева имён и содержимого отдельно для данных и подготовленной кампании,
проверяет ревизию, лицензии и файлы клиента. При изменении комплекта обновите
эталонные суммы `preview_content.py` после проверки происхождения и состава.
В черновике на замену временному входному архиву поступают ZIP и SHA-256.
Только после этого GitHub публикует предварительный выпуск. Скачайте ZIP,
проверьте SHA-256, выполните `python -B tools/release/preview_content.py verify
<архив> <полный-хеш-мастера>` и проверьте запуск с чистым профилем.

Для обычного выпуска удалите `preview-tag.txt` в ходе подготовки версии
и пройдите процедуру приёмки ниже.

## Versioning

Используется SemVer `vMAJOR.MINOR.PATCH`.

- MINOR до 1.0 закрывает законченный roadmap milestone.
- PATCH исправляет совместимую ошибку уже опубликованного milestone.
- `v1.0.0` резервируется для принятого Windows core roadmap.
- Build metadata включает revision, compiler и dirty marker для local builds.

Рекомендуемые checkpoints:

- `v0.0.1` — automated evidence/manifests;
- `v0.1.0` — first public modern Windows x64 release with documented limits;
- `v0.2.0` — SDL platform/stability;
- `v0.5.0` — retail parity;
- `v0.7.0` — save/replay/VFS;
- `v0.9.0` — mods and beta;
- `v1.0.0-rc.N` — exact release candidates;
- `v1.0.0` — accepted Windows release.

Номера могут меняться до публикации, но tag и project version должны совпадать.

## Normal development

- Одно изменение поведения или один mechanical refactor на reviewable commit.
- Не смешивать перенос файлов с gameplay change.
- Не создавать абстракцию без ближайшего consumer.
- `win10-stability-fixes` принимается после modern/legacy build evidence и
  targeted tests; опубликованную ветку не требуется переписывать.
- Решение retail/behavior conflict обновляет `RetailParity.md` или
  `BehaviorDecisions.md` в том же change.

Обычный цикл:

```powershell
git switch develop
git pull --ff-only origin develop
# edit, test, commit
git push origin develop
```

Windows CI запускается прямыми pushes в обе постоянные ветки; обязательный PR
для запуска CI не нужен.

## Milestone gate до RC

Каждый milestone требует:

1. Clean Windows configure/build.
2. Focused automated tests.
3. Time-bounded launch smoke, если milestone затрагивает runtime.
4. Отсутствие новых WER events/crash dumps в smoke.
5. Обновленные docs/contracts.
6. `CHANGELOG.md` только для принятого результата.
7. Проверку, что retail data, saves, dumps и handoff не staged.

M0 и M1 не требуют ручного прохождения. Неблокирующий developer smoke можно
выполнять по желанию.

## Release candidate gate

Перед RC scope замораживается. Обязательные автоматические проверки:

1. Clean MSVC Debug, Release и sanitizer builds.
2. Все unit/integration/content tests.
3. Boot smoke всех девяти runtime directories.
4. Save round-trip и legacy importer fixtures.
5. Fixed-seed replay/state-hash verification.
6. Base content и example mod validation.
7. Packaging из clean staging directory.
8. Проверка GUI subsystem и PE mitigations.
9. SHA-256 для каждого публикуемого artifact.
10. Повторный запуск точного unpacked package на clean user profile.

После автоматического gate выполняется ручная матрица из
[Roadmap.md](Roadmap.md). Тестируется package, а не build-tree EXE.

## Packaging contract

The current concrete candidate gate is:

```powershell
& ".\tools\release\New-WindowsPackage.ps1" `
  -DataRoot "E:\Games\The Next Worlds"
```

It stages only an explicit whitelist, emits a file manifest plus deterministic
ZIP/SHA-256, verifies PE subsystem/mitigations, extracts the exact archive and
runs validator plus base/example runtime smokes from the extracted tree. See
[WindowsPackage.md](WindowsPackage.md). A `-dirty` package is evidence only and
cannot be tagged or published.

Schema-2 package identity also binds adjacent PDB/MAP files and the embedded
basename-only CodeView GUID/age for the game and validator. `release_eligible`
is true only when the current tracked source is clean, HEAD matches the known
embedded Release revision and every explicit package source is Git-tracked.
The unpacked gate additionally
proves explicit `--data-dir` precedence, persisted first-run `RR2DATA1` reuse
and noninteractive fail-closed handling of a corrupt selection.

Windows package содержит:

- RR2NW EXE и runtime dependencies;
- read-only existing-install selector and content validator;
- example mod;
- license/credits/changelog;
- symbols отдельно, если размер или приватность требуют отдельного artifact.

По умолчанию package не содержит retail EXE, DirectX/RSX installers, полный CD
data set, user saves или machine-local config.

Starting with 0.1.0, the portable ZIP is the distribution boundary. The
selector accepts a complete mounted-disc root or existing installation only
after strict catalog validation and never copies it. A normalized CD
importer/installer is not claimed; full legacy-world conversion remains
blocked by deferred LCN1 owners.
After packaging, `Test-WindowsFrozenPackage.ps1` consumes the unchanged ZIP and
sidecar, proves exact manifest/PE/symbol/runtime identity and creates an archive-
and-manifest-bound 18-row manual ledger with every result still `PENDING`.

The first public release keeps the existing CMake/project identity `0.1.0`.
Its frozen candidates are identified by exact revision, archive hash and
manifest hash rather than a premature `1.0.0-rc` claim. `v0.1.0` is created
only after all required rows for one unchanged archive pass. The later
`v1.0.0` remains reserved for the complete Windows core roadmap and full
campaign acceptance.

## Tag and publish

После принятия RC полный `develop` напрямую продвигается в `master`. PR для
этого не создается. Для примера ниже публикуется `v0.1.0`:

```powershell
git switch master
git pull --ff-only origin master
git merge --no-ff develop -m "release: v0.1.0"
git push origin master
git tag -a v0.1.0 -m "RR2NW v0.1.0"
git push origin v0.1.0
```

Порядок обязателен: сначала `master`, затем tag. CI релиза должен отклонять
tag, если tagged commit отсутствует в `origin/master` или версия tag не
совпадает с project version.

После публикации независимо скачиваются и проверяются archives и SHA-256,
затем рабочая копия возвращается на `develop`. Если release merge содержит
release-only изменение, `master` сразу reconciled обратно в `develop`.

Публикация считается завершенной только после проверки скачанного artifact.

## Hotfix

Hotfix создается от опубликованного `master` и меняет минимальный scope. Он
проходит affected tests и применимые части полного release gate. После PATCH
release исправление обязательно возвращается в `develop`:

```powershell
git switch develop
git pull --ff-only origin develop
git merge --no-ff master -m "reconcile hotfix v0.1.1"
git push origin develop
```

## Запрещенные release artifacts

- MDF/MDS/ISO и извлеченные retail assets без отдельного решения;
- retail/patch EXE;
- local saves, settings и registry exports;
- crash dumps, WER archives и diagnostics;
- build trees и compiler caches;
- credentials;
- `WINDOWS_AGENT_HANDOFF.md`.
