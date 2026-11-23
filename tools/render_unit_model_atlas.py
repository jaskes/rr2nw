"""Validate decoded model exports and draw neutral orthographic inspection sheets.

Usage: python tools/render_unit_model_atlas.py build/physics-admission/unit-models
Requires Pillow only. Reads the exporter JSON, never the retail model format.
"""
import argparse
import hashlib
import html
import json
import math
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


def require(ok, message):
    if not ok:
        raise ValueError(message)


def vector(value):
    require(isinstance(value, list) and len(value) == 3 and
            all(isinstance(x, (float, int)) and math.isfinite(x) for x in value),
            'invalid mesh coordinate')
    return value


def load_model(path, entry):
    data = json.loads(path.read_text(encoding='utf-8'))
    require(data['schema'] == 1 and data['model'] == entry['model'], 'model identity mismatch')
    total_vertices = total_faces = view_faces = 0
    visible = []
    for base_index, base in enumerate(data['bases']):
        require(base['base_set'] == base_index and base['reduction'] == 0, 'unexpected exported reduction')
        points = [vector(v) for v in base['vertices']]
        total_vertices += len(points)
        for body in base['bodies']:
            require(0 <= body['view_count'] <= len(body['faces']), 'invalid view face count')
            for index, face in enumerate(body['faces']):
                require(face['index'] == index and face['view'] == (index < body['view_count']),
                        'inconsistent face visibility')
                corners = face['vertices']
                require(len(corners) >= 3 and all(isinstance(v, int) and 0 <= v < len(points)
                                                for v in corners), 'invalid polygon index')
                normal = vector(face['normal'])
                total_faces += 1
                if face['view']:
                    view_faces += 1
                    visible.append(([points[v] for v in corners], normal, (base_index, body['body'])))
        for group in base['named_vertices']:
            require(len(group['members']) == group['count'], 'named vertex group count mismatch')
            for reference in group['members']:
                if reference is not None:
                    check_reference(data, reference)
    for modifier in data['animation']['modifiers']:
        if not modifier['used']:
            continue
        for reference in modifier['members']:
            check_reference(data, reference)
        originals = modifier['original_vertices']
        if originals is not None:
            require(len(originals) == len(modifier['members']), 'baseline modifier length mismatch')
            for point in originals:
                vector(point)
    counts = data['counts']
    require((total_vertices, total_faces, view_faces) ==
            (counts['vertices'], counts['faces'], counts['view_faces']), 'model counts mismatch')
    require(total_vertices == entry['vertices'] and total_faces == entry['faces'], 'manifest counts mismatch')
    require(total_vertices > 0 and visible, 'model has no drawable geometry')
    # Independently verify exported OBJ topology against each base/body/face.
    obj = path.with_suffix('.obj').read_text(encoding='ascii')
    obj_vertices = [list(map(float, row.split()[1:])) for row in obj.splitlines() if row.startswith('v ')]
    obj_faces = [list(map(int, row.split()[1:])) for row in obj.splitlines() if row.startswith('f ')]
    expected_vertices = []
    expected_faces = []
    for base in data['bases']:
        offset = len(expected_vertices) + 1
        expected_vertices.extend(base['vertices'])
        expected_faces.extend([[offset + v for v in face['vertices']]
                              for body in base['bodies'] for face in body['faces']])
    require(obj_vertices == expected_vertices and obj_faces == expected_faces, 'OBJ and JSON geometry disagree')
    for axis in range(3):
        require(min(p[axis] for p in expected_vertices) == data['bounds']['min'][axis] and
                max(p[axis] for p in expected_vertices) == data['bounds']['max'][axis],
                'profile bounds disagree with mesh')
    return data, visible


def check_reference(data, reference):
    require(isinstance(reference, list) and len(reference) == 2 and
            all(isinstance(x, int) for x in reference), 'invalid vertex reference')
    base, vertex = reference
    require(0 <= base < len(data['bases']) and 0 <= vertex < len(data['bases'][base]['vertices']),
            'vertex reference outside exported mesh')


def font(size):
    for candidate in ('C:/Windows/Fonts/consola.ttf', 'DejaVuSans.ttf'):
        try:
            return ImageFont.truetype(candidate, size)
        except OSError:
            pass
    return ImageFont.load_default(size=size)


def draw_sheet(data, polygons, path, highlighted=()):
    scale = 2
    width, height = 1260, 510
    image = Image.new('RGB', (width * scale, height * scale), '#f5f6f7')
    draw = ImageDraw.Draw(image)
    title_font, label_font, small_font = font(20*scale), font(15*scale), font(12*scale)

    def text(x, y, value, face=label_font, color='#23303b'):
        draw.text((x*scale, y*scale), value, fill=color, font=face)

    low, high = data['bounds']['min'], data['bounds']['max']
    spans = [high[i]-low[i] for i in range(3)]
    text(20, 12, data['model'], title_font)
    pose = 'attribute rest pose' if data.get('references') and all(
        ref.get('source') == 'attribute' for ref in data['references']) else f"tick {data['frames']}"
    text(20, 41, f"{Path(data['level']).name} | {pose} | "
         f"X {spans[0]:.5g}  Y {spans[1]:.5g}  Z {spans[2]:.5g} | source coordinates", small_font)
    # Direct coordinate projections, explicitly labelled; no orientation guessed.
    views = [('Front: X / Y (depth Z)', 0, 1, 1, 1, 2, True),
             ('Side: -Z / Y (depth X)', 2, -1, 1, 1, 0, False),
             ('Top: X / -Z (depth Y)', 0, 1, 2, -1, 1, False)]
    max_span = max(spans)
    require(max_span > 0, 'zero-size model')
    pixels = 315 / max_span  # Same scale in all three views.
    lowest_points = []
    for part in sorted(highlighted):
        vertices = {tuple(v) for face, _, body in polygons if body == part for v in face}
        low_y = min(v[1] for v in vertices)
        sole = [v for v in sorted(vertices) if v[1] <= low_y + .001]
        lowest_points.append([sum(axis)/len(sole) for axis in zip(*sole)])
    for view_index, (label, horizontal, hs, vertical, vs, depth, reverse) in enumerate(views):
        left = 10 + 420*view_index
        text(left+12, 74, label)
        center_x, center_y = left+205, 280
        middle_h = hs*(low[horizontal]+high[horizontal])/2
        middle_v = vs*(low[vertical]+high[vertical])/2

        def project(point):
            return ((center_x+(hs*point[horizontal]-middle_h)*pixels)*scale,
                    (center_y-(vs*point[vertical]-middle_v)*pixels)*scale)

        draw.rectangle((left*scale, 102*scale, (left+410)*scale, 456*scale), outline='#c5cbd0', width=scale)
        for points, normal, part in sorted(polygons, key=lambda p: sum(v[depth] for v in p[0])/len(p[0]), reverse=reverse):
            norm = math.sqrt(sum(value*value for value in normal))
            # Neutral two-sided shading; no false color/material classification.
            intensity = 0.6 if norm == 0 else .48+.32*abs(sum(a*b for a, b in zip(normal, (.35,.8,-.48)))/norm)
            gray = int(max(95, min(220, 255*intensity)))
            fill = (gray, gray, gray)
            if part in highlighted:
                fill = (min(255, gray + 55), int(gray * .78), int(gray * .38))
            draw.polygon([project(point) for point in points], fill=fill,
                         outline='#46525c', width=scale)
        if view_index > 0:
            for site in lowest_points:
                px, py = project(site)
                radius = 5 * scale
                draw.ellipse((px-radius, py-radius, px+radius, py+radius), outline='#ab4b0d', width=scale)
        # Model-origin cross, separate from its current bounding-box centre.
        ox, oy = project([0, 0, 0])
        if left*scale <= ox <= (left+410)*scale and 102*scale <= oy <= 456*scale:
            draw.line((ox-5*scale, oy, ox+5*scale, oy), fill='#aa4141', width=scale)
            draw.line((ox, oy-5*scale, ox, oy+5*scale), fill='#aa4141', width=scale)
    legend = ' | ochre = bearing parts | ring = lowest mesh points' if highlighted else ''
    text(20, 473, f"{data['counts']['vertices']} vertices | {data['counts']['view_faces']} view polygons | "
         'red cross = model origin | single pose' + legend, small_font)
    image.resize((width, height), Image.Resampling.LANCZOS).save(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('export_root', type=Path)
    args = parser.parse_args()
    root = args.export_root.resolve()
    manifests = sorted(root.rglob('manifest.json'))
    require(manifests, 'no completed exporter manifest found')
    cards = []
    unique = set()
    for manifest_path in manifests:
        manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
        require(manifest['schema'] == 1 and manifest['continuation_unchanged'] and manifest['profiles_unchanged'],
                f'unverified export {manifest_path}')
        for entry in manifest['models']:
            # Manifest filenames must remain local to their recorded run.
            require(Path(entry['json']).name == entry['json'] and Path(entry['obj']).name == entry['obj'],
                    'nonlocal model filename')
            path = manifest_path.parent/entry['json']
            data, polygons = load_model(path, entry)
            png = path.with_suffix('.png')
            draw_sheet(data, polygons, png)
            unique.add(data['model'])
            groups = [group['name'] for base in data['bases'] for group in base['named_vertices']]
            relative = lambda file: file.relative_to(root).as_posix()
            cards.append({'model': data['model'], 'level': data['level'], 'frames': data['frames'],
                'json': relative(path), 'obj': relative(path.with_suffix('.obj')), 'png': relative(png),
                'groups': groups, 'sha256': hashlib.sha256(path.read_bytes()).hexdigest()})
    cards.sort(key=lambda card: (card['model'], card['level'], card['frames']))
    page = ['<!doctype html><meta charset="utf-8"><title>Decoded unit model atlas</title>',
        '<style>body{font:15px system-ui;background:#eef0f2;margin:24px;color:#24303b}'
        'article{background:white;padding:12px;margin:16px 0;max-width:1260px}'
        'img{display:block;width:100%;height:auto}summary{cursor:pointer}a{margin-right:18px}</style>',
        f'<h1>Decoded unit model atlas</h1><p>{len(unique)} symbolic models; {len(cards)} level/tick observations. '
        'Technical projections of actual decoded meshes. No collider/controller classification is inferred.</p>']
    for card in cards:
        esc = html.escape
        page.extend([f'<article><h2>{esc(card["model"])}</h2>',
            f'<p>{esc(Path(card["level"]).name)}; tick {card["frames"]}. '
            f'<a href="{esc(card["json"])}">JSON mesh and bindings</a>'
            f'<a href="{esc(card["obj"])}">OBJ polygons</a></p>',
            f'<img loading="lazy" src="{esc(card["png"])}" alt="Orthographic views of {esc(card["model"])}">',
            '<details><summary>Original named vertex groups</summary><p>'+
            esc(', '.join(card['groups']) or 'No named vertex groups exposed')+'</p></details></article>'])
    (root/'index.html').write_text('\n'.join(page)+'\n', encoding='utf-8')
    (root/'atlas-validation.json').write_text(json.dumps({'models': len(unique), 'observations': len(cards),
        'obj_json_exact': True, 'mesh_bounds_exact': True, 'cards': cards}, indent=2)+'\n', encoding='utf-8')
    print(f'unit-model-atlas PASS models={len(unique)} observations={len(cards)} obj_json=exact bounds=exact')


if __name__ == '__main__':
    main()
