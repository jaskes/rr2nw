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
}

COVER = (
    ('sk.taxi.vhl_roll', 'Каток'), ('sk.taxi.srg_ghop', 'Кузнечик'),
    ('sk.taxi.wtr_t06', 'Черепаха'), ('sk.taxi.anl_00', 'Динозавр'),
    ('sk.taxi.anl_01', 'Цыплёнок'), ('sk.ship.vhl_shp', 'Парусник'),
)


def make_cover(folder, sheets):
    image = Image.new('RGB', (1200, 650), '#f5f6f7')
    draw = ImageDraw.Draw(image)
    for index, (model, label) in enumerate(COVER):
        x, y = (index % 3) * 400, (index // 3) * 325
        # The centre panel has the same side projection in every source sheet.
        with Image.open(folder / sheets[model]) as sheet:
            side = sheet.crop((433, 105, 837, 453))
            side.thumbnail((332, 245), Image.Resampling.LANCZOS)
            image.paste(side, (x + (400 - side.width) // 2, y + 5))
        draw.line((x + 26, y + 252, x + 374, y + 252), fill='#bec8cd')
        draw.text((x + 26, y + 258), label, fill='#23303b', font=font(24))
        draw.text((x + 26, y + 290), model, fill='#52616d', font=font(15))
    image.save(folder / 'overview.png', optimize=True)


def render(root, folder):
    records = defaultdict(list)
    for path in sorted(root.rglob('manifest.json')):
        manifest = json.loads(path.read_text(encoding='utf-8'))
        require(manifest['schema'] == 1 and manifest['continuation_unchanged'] and
                manifest['profiles_unchanged'], f'unverified export {path}')
        level = Path(manifest['level']).name
        for entry in manifest['models']:
            records[entry['model']].append((manifest['frames'], level, path.parent, entry))
    require(records and all(model in records for model, _ in COVER), 'incomplete gallery sources')
    (folder / 'plates').mkdir(parents=True, exist_ok=True)
    sheets = {}
    sections = defaultdict(list)
    for model, observations in sorted(records.items(), key=lambda item: item[0].lower()):
        require(model.isascii() and all(c.isalnum() or c in '._-' for c in model), 'invalid plate name')
        sheet = Path('plates') / (model + '.png')
        frames, level, run, entry = min(observations, key=lambda item: (item[0], item[1]))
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
        levels = ', '.join(sorted({item[1].removeprefix('Level.') for item in observations}))
        sections[level].append(f'| [{model}]({sheet.as_posix()}) | {levels} | {frames} |')
    make_cover(folder, sheets)
    n = sum(len(group) for group in records.values())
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
             'зависят от позы, нагрузки и рельефа.', '',
             '## Каталог', '',
             f'Число уникальных имён моделей — {len(records)}. Всего собрано {n} наблюдений на {len(set(item[1] for obs in records.values() for item in obs))} уровнях. '
             'Каждая ссылка открывает полноразмерный лист. Для каждого имени выбран самый ранний '
             'доступный тик, при совпадении — первый уровень по порядку. Варианты People и Taxi '
             'сохраняют исходные имена.', '']
    for level, rows in sorted(sections.items()):
        lines.extend([f'### {level}', '', '| Лист | Уровни с этой моделью | Тик листа |',
                      '| --- | --- | ---: |', *rows, ''])
    lines.extend(['## Воспроизведение', '',
                  'Получите локальные экспорты по [инструкции физического атласа]'
                  '(../design/physics-navigation/LegacyIntegration.md#просмотр-настоящих-моделей). '
                  'Из корня репозитория выполните команду с Python и Pillow.', '',
                  '```text', 'python tools/render_geometry_gallery.py '
                  'build/physics-admission/unit-models docs/geometry-atlas', '```', '',
                  '[Происхождение исходных материалов](../DataProvenance.md)', ''])
    (folder / 'README.md').write_text('\n'.join(lines), encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('export_root', type=Path)
    parser.add_argument('gallery', type=Path)
    args = parser.parse_args()
    render(args.export_root, args.gallery)
