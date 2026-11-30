"""Read-only P0 catalog. Source declarations are not claimed as live state.

VBC bounds cover every stored LOD/base, before animation. They are evidence for
profile authoring, not automatically generated gameplay collision shapes.
"""
from __future__ import annotations

import argparse
import configparser
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import struct


def chunks(data: bytes, begin: int = 0, end: int | None = None, depth: int = 0):
    end = len(data) if end is None else end
    if depth > 64:
        raise ValueError("tag nesting limit")
    cursor = begin
    while cursor < end:
        if end - cursor < 12:
            raise ValueError("truncated chunk header")
        tag, version, flags, size = struct.unpack_from("<4sHHI", data, cursor)
        if flags & ~7:
            raise ValueError("unknown chunk flags")
        payload = cursor + 12
        # Long names are supported by the engine. This narrow evidence reader
        # rejects them explicitly instead of misinterpreting their length.
        if flags & 4:
            raise ValueError("long-name chunk requires runtime inventory")
        stop = payload + size
        if stop > end:
            raise ValueError("chunk exceeds parent")
        yield tag, version, flags, payload, stop
        cursor = stop


class Fields:
    def __init__(self, data: bytes, start: int, end: int, debug: bool):
        self.data, self.cursor, self.end, self.debug = data, start, end, debug

    def read(self, fmt: str):
        size = struct.calcsize(fmt)
        if self.debug:
            if self.cursor + 4 > self.end:
                raise ValueError("missing debug field size")
            declared, = struct.unpack_from("<I", self.data, self.cursor)
            self.cursor += 4
            if declared != size:
                raise ValueError("debug field size differs from requested type")
        if self.cursor + size > self.end:
            raise ValueError("truncated field")
        result = struct.unpack_from(fmt, self.data, self.cursor)
        self.cursor += size
        return result


def model_vertices(data: bytes) -> tuple[list[tuple[float, float, float]], int]:
    """Return the stored vertices in decoder order and the number of bases."""
    root = list(chunks(data))
    if len(root) != 1 or root[0][:3] != (b"TFBF", 1, 0):
        raise ValueError("unsupported model container")
    points: list[tuple[float, float, float]] = []
    bases = 0

    def visit(start: int, end: int, depth: int = 0):
        nonlocal bases
        for tag, version, flags, payload, stop in chunks(data, start, end, depth):
            if tag == b"VOB_":
                if version != 2 or flags & 1:
                    raise ValueError("unsupported VOB format")
                children = list(chunks(data, payload, stop, depth + 1))
                headers = [c for c in children if c[0] == b"VOBH"]
                vertices = [c for c in children if c[0] == b"VOBV"]
                if len(headers) != 1 or len(vertices) != 1:
                    raise ValueError("ambiguous VOB header/vertices")
                _, hv, hf, hs, he = headers[0]
                _, vv, vf, vs, ve = vertices[0]
                if hv != 1 or vv != 0 or not(hf & 1 and vf & 1):
                    raise ValueError("unsupported VOB fields")
                header = Fields(data, hs, he, bool(hf & 2))
                kind, = header.read("<i")
                body_count, = header.read("<i")
                vertex_count, = header.read("<i")
                if kind != 0 or body_count < 0 or not 0 <= vertex_count <= 65536:
                    raise ValueError("invalid model counts")
                source = Fields(data, vs, ve, bool(vf & 2))
                for _ in range(vertex_count):
                    p = source.read("<ddd")
                    if not all(math.isfinite(v) and abs(v) <= 1e7 for v in p):
                        raise ValueError("invalid model vertex")
                    points.append(p)
                    if len(points) > 1000000:
                        raise ValueError("total model vertex limit")
                bases += 1
            elif not flags & 1:
                visit(payload, stop, depth + 1)

    visit(0, len(data))
    if not points:
        raise ValueError("no model vertices")
    return points, bases


def read_model(path: Path) -> bytes:
    if path.stat().st_size > 64 * 1024 * 1024:
        raise ValueError("model size limit")
    return path.read_bytes()


def model_bounds(path: Path) -> dict:
    data = read_model(path)
    points, bases = model_vertices(data)
    low = [min(p[axis] for p in points) for axis in range(3)]
    high = [max(p[axis] for p in points) for axis in range(3)]
    return {"sha256": hashlib.sha256(data).hexdigest(), "bases": bases,
            "vertex_count_all_bases": len(points), "min": low, "max": high,
            "size": [hi-lo for lo, hi in zip(low, high)]}


def source_text(path: Path) -> str:
    text = path.read_bytes().decode("cp1251")
    # Keep strings and line boundaries; comments must not create fake profiles.
    pattern = r'"[^"\r\n]*"|//[^\r\n]*|/\*[\s\S]*?\*/'
    return re.sub(pattern, lambda m: m[0] if m[0].startswith('"') else
                  re.sub(r'[^\r\n]', ' ', m[0]), text)


def calls(source: str, name: str):
    for match in re.finditer(r'\b' + re.escape(name) + r'\s*\(([^()]*)\)\s*;', source, re.I):
        args = next(csv.reader([match[1].replace('\n', ' ').replace('\r', ' ')], skipinitialspace=True))
        yield [s.strip() for s in args], source.count('\n', 0, match.start()) + 1


def inventory(root: Path) -> dict:
    root = root.resolve(strict=True)
    cfg = configparser.ConfigParser()
    cfg.read(root / "game.cfg", encoding="cp1251")
    levels = [v for _, v in sorted(cfg.items("Levels"), key=lambda row: int(row[0]))]
    result = {"schema": 1, "scope": "source declarations and stored model bounds; not live runtime profiles",
              "retail_root": str(root), "game_cfg_sha256": hashlib.sha256((root/'game.cfg').read_bytes()).hexdigest(),
              "levels": []}
    for name in levels:
        level = (root / name).resolve(strict=True)
        if not level.is_relative_to(root):
            raise ValueError("Level outside retail root")
        skin_file = level / "Scinc" / "skin.sci"
        skins = {}
        if skin_file.exists():
            for args, line in calls(source_text(skin_file), "LoadSkin"):
                if len(args) == 3:
                    skins[args[2].lower()] = {"file": args[1], "source_line": line}
        models = {}
        failures = []
        for skin in skins.values():
            model_name = skin["file"]
            if not model_name.lower().endswith('.vbc') or model_name in models:
                continue
            path = (level / model_name).resolve()
            if not path.is_relative_to(root):
                raise ValueError("model outside retail root")
            try:
                models[model_name] = model_bounds(path)
            except (ValueError, OSError) as error:
                failures.append({"file": model_name, "error": str(error)})
        profiles = []
        people_file = level / "Scinc" / "PEOPLE.SCI"
        if people_file.exists():
            people_source = source_text(people_file)
            signature = re.search(r'func\s+void\s+CreatePeopleAttr\s*\(([^()]*)\)', people_source, re.I)
            parameters = re.findall(r'\b(?:int|str|float)\s+(\w+)', signature[1]) if signature else []
            for args, line in calls(people_source, "CreatePeopleAttr"):
                if len(args) != len(parameters) or len(args) < 8:
                    failures.append({"file": "Scinc/PEOPLE.SCI", "line": line, "error": "unexpected CreatePeopleAttr signature"})
                    continue
                profiles.append({"id": args[1], "route": args[2], "domain_expression": args[3],
                    "skin": args[4], "speed_expression": args[5], "turn_expression": args[6],
                    "center_height_expression": args[7], "source_line": line,
                    "declared_arguments": dict(zip(parameters, args))})
        vehicles = []
        vehicle_file = level / "Scinc" / "VEHICLE.SCI"
        if vehicle_file.exists():
            source = source_text(vehicle_file)
            for function in re.finditer(r'func\s+void\s+(CreateVehicleAttr\w*)\s*\([^)]*\)[\s\S]*?\{([\s\S]*?)\n\}', source, re.I):
                fields = {}
                names = list(calls(function[2], "New"))
                for setter in ("SetAttribute_s", "SetAttribute_i", "SetAttribute_f"):
                    for args, _ in calls(function[2], setter):
                        if len(args) == 4: fields[args[2]] = args[3]
                vehicles.append({"function": function[1], "id": names[0][0][1] if names else None,
                                 "declared_fields": fields})
        vessel = configparser.ConfigParser(strict=False)
        vessel.optionxform = str
        vessel.read(level / 'vessels.cfg', encoding='cp1251')
        scene = level / "1.sce"
        with scene.open('rb') as source: prefix = source.read(68)
        if len(prefix) != 68 or prefix[24:28] != b'SCEH':
            raise ValueError(f'{name}: unsupported scene header')
        named, direct, references, cell_size, height_ratio, reductions = struct.unpack_from('<iiiddi', prefix, 36)
        result['levels'].append({"level": name, "scene_header": {"named_bases": named,
            "direct_bases": direct, "references": references, "cell_size": cell_size,
            "height_ratio": height_ratio, "reductions": reductions},
            "people_declarations": profiles, "vehicle_declarations": vehicles,
            "skins": skins, "model_bounds": models,
            "source_hashes": {str(p.relative_to(level)): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in [scene, level/'covh7.spr', skin_file, people_file, vehicle_file, level/'vessels.cfg']
                if p.exists()},
            "literal_vessel_sections": {s: dict(vessel.items(s)) for s in vessel.sections()},
            "unresolved": failures})
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--retail-root', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    root = args.retail_root.resolve(strict=True)
    destination = args.output.resolve()
    if destination.is_relative_to(root):
        parser.error('output must be outside the read-only retail installation')
    result = inventory(root)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    for level in result['levels']:
        print(level['level'], 'people',len(level['people_declarations']),
              'vehicle',len(level['vehicle_declarations']), 'models',len(level['model_bounds']),
              'unresolved',len(level['unresolved']))
    print(destination)
    return 1 if any(row['unresolved'] for row in result['levels']) else 0


if __name__ == '__main__':
    raise SystemExit(main())
