"""Verify the two authored sections against the whole transporter and the runtime export."""
import argparse
import json
import math
from pathlib import Path

from inventory_retail import model_vertices, read_model


def single_base(path):
    points, bases = model_vertices(read_model(path))
    if bases != 1:
        raise ValueError(f'{path} has {bases} bases, expected one')
    return points


def check(level, exported, sections):
    model = json.loads(exported.read_text(encoding='utf-8'))
    if model['model'] != 'sk.car.car_tral' or len(model['bases']) != 1:
        raise ValueError('Expected a complete transporter export')
    base = model['bases'][0]
    whole = single_base(level / 'car_tral.vbc')
    if whole != [tuple(p) for p in base['vertices']]:
        raise ValueError('Vertex order or coordinates differ from the runtime export')
    bodies = {body['body']: {whole[i] for face in body['faces'] if face['view'] for i in face['vertices']}
              for body in base['bodies']}
    if set(bodies) != set(range(23)):
        raise ValueError('Unexpected transporter part list')

    for name, offset, indices in [('car_trl1.vbc', 0, range(12)), ('car_trl2.vbc', 26, range(12, 23))]:
        section = {(x, y, z + offset) for x, y, z in single_base(sections / name)}
        expected = set.union(*(bodies[i] for i in indices))
        other = set.union(*(points for i, points in bodies.items() if i not in indices))
        # Compare in both directions. A visual part cannot be silently omitted
        # or assigned to both sections. The rear skin has a translated origin.
        error = max(max(min(math.dist(p, q) for q in expected) for p in section),
                    max(min(math.dist(p, q) for q in section) for p in expected))
        if error > 1e-8 or any(math.dist(p, q) <= 1e-8 for p in other for q in section):
            raise ValueError(f'{name} does not match the assigned parts (error {error:g} m)')
        print(f'{name}: parts {indices.start}..{indices.stop - 1}, {len(section)} distinct vertices, '
              f'origin Z +{offset} m, maximum error {error:.3g} m')
    return base


def draw_profile(base, destination):
    from PIL import Image, ImageDraw, ImageFont

    image = Image.new('RGB', (1100, 320), '#f5f6f7')
    draw = ImageDraw.Draw(image)
    # The atlas uses the source model's forward direction (-Z) and vertical (+Y).
    # The two sections share the origin of the complete model.
    scale = 18.5
    def project(p):
        return round(882 - p[2] * scale), round(228 - p[1] * scale)

    faces = [(body['body'], face) for body in base['bodies'] for face in body['faces'] if face['view']]
    def points(face):
        return [base['vertices'][i] for i in face['vertices']]

    for part, face in sorted(faces, key=lambda item: sum(p[0] for p in points(item[1])) / len(item[1]['vertices'])):
        normal = face['normal']
        length = math.hypot(*normal)
        shade = .76 + .24 * abs(sum(n * light for n, light in zip(normal, (.8, .5, -.3)))) / length if length else .8
        color = (70, 125, 160) if part < 12 else (187, 126, 72)
        draw.polygon([project(p) for p in points(face)], fill=tuple(round(c * shade) for c in color),
                     outline='#394852')
    # The labels sit below their respective axle groups. Tick marks use the same metre scale.
    try:
        label_font = ImageFont.truetype('DejaVuSans.ttf', 22)
    except OSError:
        label_font = ImageFont.truetype('arial.ttf', 22)
    draw.text((52, 18), 'sk.car.car_tral', font=label_font, fill='#23303b')
    for z, name in [(0, 'car_trl1.vbc'), (26, 'car_trl2.vbc')]:
        x, y = project((0, 0, z))
        draw.line((x, y + 4, x, y + 15), fill='#394852', width=2)
        draw.text((x, y + 20), name, font=label_font, anchor='mt', fill='#23303b')
    x, y = 52, 290
    end = x + round(10 * scale)
    draw.line((x, y, end, y), fill='#394852', width=2)
    for tick in (x, end):
        draw.line((tick, y - 5, tick, y + 5), fill='#394852', width=2)
    draw.text((end + 12, y), '10 m', anchor='lm', fill='#394852', font=label_font)
    image.save(destination)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('level', type=Path)
    parser.add_argument('model_json', type=Path)
    parser.add_argument('--sections-from', type=Path, help='level containing the separate skins (defaults to level)')
    parser.add_argument('--diagram', type=Path, help='write the verified side projection as a PNG (requires Pillow)')
    args = parser.parse_args()
    base = check(args.level, args.model_json, args.sections_from or args.level)
    if args.diagram:
        draw_profile(base, args.diagram)
