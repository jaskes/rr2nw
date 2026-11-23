"""Bind the committed geometry gallery into a searchable, bookmarked PDF."""
import argparse
from collections import defaultdict
from pathlib import Path
import re
from tempfile import TemporaryDirectory

from reportlab import rl_config
from reportlab.lib.colors import HexColor
from reportlab.lib.utils import ImageReader
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen.canvas import Canvas


def read_gallery(folder):
    sections = defaultdict(list)
    section = None
    for line in (folder / 'README.md').read_text(encoding='utf-8').splitlines():
        if line.startswith('### Level.'):
            section = line.removeprefix('### Level.')
        elif line.startswith('| ['):
            row = re.fullmatch(r'\| \[([\w.-]+)\]\(plates/([\w.-]+\.png)\) \| ([\w, ]+) \| ([^|]+) \|', line)
            if not section or not row or row[2] != row[1] + '.png':
                raise ValueError(f'Invalid gallery entry: {line}')
            sections[section].append(row.groups())
    listed = [plate for rows in sections.values() for _, plate, _, _ in rows]
    available = {p.name for p in (folder / 'plates').glob('*.png')}
    if not listed or len(set(listed)) != len(listed) or set(listed) != available:
        raise ValueError('Catalogue and plate files disagree')
    return sections


def register_fonts():
    for regular, bold in [('C:/Windows/Fonts/segoeui.ttf', 'C:/Windows/Fonts/segoeuib.ttf'),
                          ('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf',
                           '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf')]:
        if Path(regular).is_file() and Path(bold).is_file():
            pdfmetrics.registerFont(TTFont('Atlas', regular))
            pdfmetrics.registerFont(TTFont('AtlasBold', bold))
            return
    raise ValueError('Install Segoe UI or DejaVu Sans with its bold face')


def build(folder, destination):
    sections = read_gallery(folder)
    register_fonts()
    rl_config.useA85 = False
    width, height = 840, 456
    ink, muted, ochre = '#20313b', '#52636e', '#98652d'
    page_bg = '#f5f6f7'
    pdf = Canvas(str(destination), pagesize=(width, height), invariant=1, pageCompression=1)
    pdf.setTitle('Атлас геометрии • Русская рулетка II')
    pdf.setAuthor('Logos — оригинальные модели. RR2NW — проекции и атлас.')
    pdf.setCreator('RR2NW')
    pdf.setSubject('Модели кампании, ортографические проекции, габариты и ходовая часть')

    def text(x, y, label, size=11, bold=False, colour=ink, right=False):
        pdf.setFillColor(HexColor(colour))
        pdf.setFont('AtlasBold' if bold else 'Atlas', size)
        (pdf.drawRightString if right else pdf.drawString)(x, y, label)

    def background():
        pdf.setFillColor(HexColor(page_bg))
        pdf.rect(0, 0, width, height, fill=1, stroke=0)

    def rule(x1, y, x2):
        pdf.setStrokeColor(HexColor('#b4c0c6'))
        pdf.line(x1, y, x2, y)

    def bookmark(key, title, depth=0):
        pdf.bookmarkPage(key)
        pdf.addOutlineEntry(title, key, level=depth, closed=True)

    def contents_link(x, y):
        text(x, y, 'Оглавление', colour=ochre)
        pdf.linkRect('', 'contents', (x, y-4, x+72, y+14), relative=0)

    plates = sum(map(len, sections.values()))
    levels = {level for rows in sections.values() for _, _, maps, _ in rows for level in maps.split(', ')}
    background()
    bookmark('cover', 'Обложка')
    text(30, 415, 'RR2NW   /   РУССКАЯ РУЛЕТКА II', 11, bold=True, colour=ochre)
    rule(30, 396, 810)
    text(30, 297, 'Атлас', 46, bold=True)
    text(30, 245, 'геометрии', 46, bold=True)
    text(32, 197, 'Закрытые планеты', 18)
    text(32, 163, f'{plates} моделей кампании', 12, colour=muted)
    pdf.drawImage(ImageReader(str(folder / 'overview.png')), 302, 97, width=508, height=508*650/1200)
    rule(30, 67, 810)
    text(30, 39, 'Оригинальные модели студии Logos. Проекции и измерения проекта RR2NW.', colour=muted)
    contents_link(740, 39)
    pdf.showPage()

    background()
    bookmark('contents', 'Оглавление')
    text(30, 402, 'Оглавление', 30, bold=True)
    text(30, 373, 'Карта', 11, colour=muted)
    text(170, 373, 'Листов', 11, colour=muted)
    text(271, 373, 'Стр.', 11, colour=muted, right=True)
    page = 3
    y = 333
    for section, rows in sections.items():
        text(31, y, f'Level.{section}', 15, bold=True)
        text(170, y, str(len(rows)), 12, colour=muted)
        text(271, y, str(page), 13, colour=ochre, right=True)
        pdf.linkRect('', f'map-{section}', (27, y-8, 277, y+17), relative=0)
        rule(30, y-11, 272)
        y -= 33
        page += len(rows)
    shared_maps = sorted(levels - sections.keys())
    if shared_maps:
        text(31, y, f'{", ".join(shared_maps)} — в списках карт на листах.', 10, colour=muted)
    pdf.drawImage(ImageReader(str(folder / 'mission-models.png')), 308, 139, width=500, height=500*650/1200)
    text(314, 111, 'Как читать чертёж', 15, bold=True)
    text(314, 86, 'Три проекции модели даны в одном масштабе. Размеры указаны в метрах.', 11)
    text(314, 67, 'Крест обозначает начало координат модели. Охрой выделена ходовая часть', 11)
    text(314, 49, 'на листах с разобранными колёсами, барабанами или стопами.', 11)
    pdf.showPage()

    page = 3
    for section, rows in sections.items():
        for i, (model, plate, maps, pose) in enumerate(rows):
            background()
            if i == 0:
                bookmark(f'map-{section}', f'Level.{section}')
            bookmark(model, model, 1)
            text(25, 422, model, 21, bold=True)
            text(815, 424, pose, 11, colour=muted, right=True)
            rule(25, 407, 815)
            # The sheet's model title is already typeset above as searchable text.
            pdf.saveState()
            clip = pdf.beginPath()
            clip.rect(12, 60, 816, 816*(510-34)/1260)
            pdf.clipPath(clip, stroke=0)
            pdf.drawImage(ImageReader(str(folder / 'plates' / plate)), 12, 60, width=816, height=816*510/1260)
            pdf.restoreState()
            rule(25, 47, 815)
            text(25, 26, f'Карты    {maps}', 11, colour=muted)
            contents_link(690, 26)
            text(815, 26, str(page), 11, colour=muted, right=True)
            pdf.showPage()
            page += 1
    pdf.save()


def write_book(gallery):
    target = gallery / 'RR2NW-Geometry-Atlas.pdf'
    with TemporaryDirectory(dir=target.parent) as temporary:
        draft = Path(temporary) / target.name
        build(gallery, draft)
        draft.replace(target)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('gallery', type=Path)
    write_book(cli.parse_args().gallery)
