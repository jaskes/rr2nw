"""Build the GitHub Markdown gallery from completed rr2nw_unit_model_export runs."""
import argparse
from collections import defaultdict
import json
from pathlib import Path

from PIL import Image, ImageDraw

from render_unit_model_atlas import draw_sheet, font, load_model, require


# Original visible mesh bodies in the first base of each fingerprinted pose.
# These colour the parts themselves. Runtime wheel contacts move with suspension.
BEARING_PARTS = {
    'sk.taxi.vhl_roll': ('1302390176287153327', (6, 7)),
    'sk.taxi.anl_00': ('10289159385741350429', (15, 19)),
    'sk.taxi.anl_01': ('6861117359811191554', (2, 17)),
    'sk.taxi.srg_ghop': ('15757807155503050852', (9, 12, 15, 21, 24, 27)),
    'sk.taxi.wtr_t06': ('17018068936141242371', (4, 5, 6, 7)),
    'sk.Tank.cln_f09': ('2825221652020484133', (6, 8, 16, 19, 28)),
    'sk.car.car_tral': ('15109698294197855846', (0, 1, 2, 3, 4, 5, 14, 15, 16, 17, 18, 19)),
}

COVER = (
    ('sk.taxi.vhl_roll', 'Каток'), ('sk.taxi.srg_ghop', 'Кузнечик'),
    ('sk.taxi.wtr_t06', 'Черепаха'), ('sk.taxi.anl_00', 'Динозавр'),
    ('sk.taxi.anl_01', 'Цыплёнок'), ('sk.ship.vhl_shp', 'Парусник'),
)


MISSION_MODELS = (
    ('sk.Tank.cln_f09', 'Паровой толкач'), ('sk.car.car_tral', 'Транспортёр'),
    ('sk.htk.robot.small', 'Малый робот'), ('sk.peop.war_t02', 'Тяжёлый шагатель'),
    ('sk.rat', 'Летучая мышь'), ('sk.peop.kozly', 'Гоночное ограждение'),
)


def make_cover(folder, sheets, models, filename, views=None):
    image = Image.new('RGB', (1200, 650), '#f5f6f7')
    draw = ImageDraw.Draw(image)
    for index, (model, label) in enumerate(models):
        x, y = (index % 3) * 400, (index // 3) * 325
        panel = (views or {}).get(model, 1)
        left = 13 + 420 * panel
        with Image.open(folder / sheets[model]) as sheet:
            projection = sheet.crop((left, 105, left + 404, 453))
            projection.thumbnail((332, 245), Image.Resampling.LANCZOS)
            image.paste(projection, (x + (400 - projection.width) // 2, y + 5))
        draw.line((x + 26, y + 252, x + 374, y + 252), fill='#bec8cd')
        draw.text((x + 26, y + 258), label, fill='#23303b', font=font(24))
        draw.text((x + 26, y + 290), model, fill='#52616d', font=font(15))
    image.save(folder / filename, optimize=True)


def render(root, folder, archetypes=None, book=False):
    records = defaultdict(list)
    paths = list(root.rglob('manifest.json'))
    if archetypes is not None:
        additional = list(archetypes.rglob('manifest.json'))
        require(additional, f'no completed archetype exports under {archetypes}')
        paths.extend(additional)
    for path in sorted(paths):
        manifest = json.loads(path.read_text(encoding='utf-8'))
        require(manifest['schema'] == 1 and manifest['continuation_unchanged'] and
                manifest['profiles_unchanged'], f'unverified export {path}')
        level = Path(manifest['level']).name
        for entry in manifest['models']:
            records[entry['model']].append(('attribute_records' in manifest, manifest['frames'], level, path.parent, entry))
    require(records and all(model in records for model, _ in COVER), 'incomplete gallery sources')
    if book:
        require(all(model in records for model, _ in MISSION_MODELS), 'book requires the mission model exports')
    (folder / 'plates').mkdir(parents=True, exist_ok=True)
    sheets = {}
    sections = defaultdict(list)
    for model, observations in sorted(records.items(), key=lambda item: item[0].lower()):
        require(model.isascii() and all(c.isalnum() or c in '._-' for c in model), 'invalid plate name')
        sheet = Path('plates') / (model + '.png')
        declared, frames, level, run, entry = min(observations, key=lambda item: item[:3])
        require(Path(entry['json']).name == entry['json'], 'nonlocal export filename')
        data, faces = load_model(run / entry['json'], entry)
        require(Path(data['level']).name == level and data['frames'] == frames, 'pose source mismatch')
        parts = ()
        if model in BEARING_PARTS:
            fingerprint, parts = BEARING_PARTS[model]
            require(data['vertex_fingerprint'] == fingerprint, f'changed bearings on {model}')
        highlight = {(0, part) for part in parts}
        require(highlight <= {part for _, _, part in faces}, f'missing bearing geometry on {model}')
        draw_sheet(data, faces, folder / sheet, highlighted=highlight)
        sheets[model] = sheet.as_posix()
        levels = ', '.join(sorted({item[2].removeprefix('Level.') for item in observations}))
        pose = 'Исходная модель' if declared else f'Экземпляр, тик {frames}'
        sections[level].append(f'| [{model}]({sheet.as_posix()}) | {levels} | {pose} |')
    make_cover(folder, sheets, COVER, 'overview.png')
    samples = [item for group in records.values() for item in group]
    lines = ['# Атлас геометрии «Русской рулетки II»', '',
             '![Каток, кузнечик, черепаха, динозавр, цыплёнок и парусник](overview.png)', '',
             'Оригинальные модели создала студия Logos. Мы сняли три ортографические проекции '
             'каждой модели в общем для неё масштабе. Крест отмечает начало координат. '
             'В заголовке листа указаны габариты по трём осям в метрах.', '',
             '## Ходовая часть', '',
             f'У [катка]({sheets["sk.taxi.vhl_roll"]}) охрой выделены передний и задний барабаны. '
             'Их радиусы составляют 0,90 и 1,50 м. '
             f'У [динозавра]({sheets["sk.taxi.anl_00"]}) и [цыплёнка]({sheets["sk.taxi.anl_01"]}) '
             'видны две стопы. У обеих моделей длина выделенной части стопы составляет 0,70 м. '
             f'У [кузнечика]({sheets["sk.taxi.srg_ghop"]}) видны шесть небольших площадок на концах ног, '
             f'у [черепахи]({sheets["sk.taxi.wtr_t06"]}) — четыре широкие лапы. '
             'Цвет показывает исходные детали модели. Кольцо на видах сбоку и сверху отмечает '
             'середину самых низких вершин каждой детали в пределах одного миллиметра. Фактические контакты с грунтом '
             'зависят от позы, нагрузки и рельефа.', '']
    if all(model in records for model, _ in MISSION_MODELS):
        make_cover(folder, sheets, MISSION_MODELS, 'mission-models.png', {'sk.rat': 2, 'sk.peop.kozly': 0})
        lines.extend(['## Модели заданий', '',
                      '![Толкач, транспортёр, шагающие роботы, летучая мышь и ограждение](mission-models.png)', '',
                      f'У [парового толкача]({sheets["sk.Tank.cln_f09"]}) видны две задние опоры, '
                      'пара колёс посередине и одно переднее колесо, смещённое вбок. '
                      f'На листе [транспортёра]({sheets["sk.car.car_tral"]}) видны все двенадцать колёс.', ''])
    if (folder / 'transporter-sections.png').is_file():
        lines.extend(['На [боковой проекции транспортёра](transporter-sections.png) синим показан тягач, '
                      'охрой — прицеп. Цвета соответствуют двум отдельным моделям оригинала.', ''])
    lines.extend(['## Каталог', '',
                  f'В атласе {len(records)} имён моделей с {len({item[2] for item in samples})} уровней. '
                  f'Число наблюдений в игровых сеансах — {sum(not item[0] for item in samples)}. '
                  f'Число записей моделей из таблиц типов — {sum(item[0] for item in samples)}. '
                  'Для листа выбран экземпляр на самом раннем доступном тике. Если экземпляр ещё не встречался, '
                  'показана исходная поза из таблицы типов уровня. Имена People и Taxi сохранены.', ''])
    for level, rows in sorted(sections.items()):
        lines.extend([f'### {level}', '', '| Лист | Уровни с этой моделью | Источник позы |',
                      '| --- | --- | --- |', *rows, ''])
    if book:
        lines[2:2] = ['[Скачать атлас в PDF](RR2NW-Geometry-Atlas.pdf) · Оглавление и закладки по моделям.', '']
    lines.extend(['## Воспроизведение', '',
                  'Получите локальные экспорты по [инструкции физического атласа]'
                  '(../design/physics-navigation/LegacyIntegration.md#просмотр-настоящих-моделей). '
                  'Для моделей, которые впервые появляются по сценарию, дополнительно выгрузите таблицы типов. '
                  'Команды выполняются из корня репозитория после сборки Win32 RelWithDebInfo. Для отрисовки нужен Python с Pillow.', '',
                  '```powershell', "$data = 'E:/Games/The Next Worlds'", "$out = 'build/physics-admission'",
                  "$export = './build/windows-msvc-x86/src/movement_lab/RelWithDebInfo/rr2nw_unit_model_export.exe'",
                  "foreach ($level in '01D','01N','02D','02N','03N','04D','05D','06N','07N') {",
                  '  & $export "$data/Level.$level" "$out/unit-archetypes/$level" --archetypes',
                  '  if ($LASTEXITCODE) { throw "Level.$level" }', '}',
                  'python tools/render_geometry_gallery.py "$out/unit-models" docs/geometry-atlas --archetypes "$out/unit-archetypes"' + (' --pdf' if book else ''), '```', ''])
    if book:
        lines.extend(['Для сборки PDF понадобится ReportLab и шрифт Segoe UI или DejaVu Sans. '
                      'Чтобы собрать книгу из готовых листов, выполните '
                      '`python tools/build_geometry_atlas_pdf.py docs/geometry-atlas`.', ''])
    lines.extend(['[Происхождение исходных материалов](../DataProvenance.md)', ''])
    (folder / 'README.md').write_text('\n'.join(lines), encoding='utf-8')
    if book:
        from build_geometry_atlas_pdf import write_book
        write_book(folder)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('export_root', type=Path)
    parser.add_argument('gallery', type=Path)
    parser.add_argument('--archetypes', type=Path, help='include rest models from attribute table exports')
    parser.add_argument('--pdf', action='store_true', help='bind the full gallery with ReportLab')
    args = parser.parse_args()
    render(args.export_root, args.gallery, args.archetypes, args.pdf)
