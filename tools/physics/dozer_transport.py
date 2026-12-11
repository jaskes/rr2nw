"""Bake a transport pose in the installed rigid bulldozer model for the local overlay."""

from decimal import Decimal, localcontext
import hashlib
import struct

from inventory_retail import Fields, chunks, model_vertices


def _dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def _sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def _normal(a, b, c):
    x, y, z = _sub(b, a)
    u, v, w = _sub(c, a)
    n = y * w - z * v, z * u - x * w, x * v - y * u
    # The skin catalog hashes every bit. Python's hypot changed rounding
    # between versions, so round the norm to binary64 only after the root.
    with localcontext() as ctx:
        ctx.prec = 80
        size = float(sum(v * v for v in map(Decimal.from_float, n)).sqrt())
    return tuple(t / size for t in n)


def transport_pose(data: bytes) -> bytes:
    # Part identities, face layout and order tree below belong to this one
    # base. Do not reinterpret community models or other retail revisions.
    if hashlib.sha256(data).hexdigest() != "feb6a0b7acdf444cf0bf4504e46578b6246681f7b352f9b2708053e22012ab38":
        raise ValueError("unrecognized car_buld.vbc")
    points, _ = model_vertices(data)
    result = bytearray(data)
    vertices, parts, faces, splits = [], [], [], []

    def read_order(start, end):
        header, *children = chunks(data, start, end)
        fields = Fields(data, header[3], header[4], True)
        kind, _, _ = (fields.read("<i")[0] for _ in range(3))
        if kind:  # VOT_BODY
            return {fields.read("<i")[0]}
        point = fields.read("<ddd")
        origin = fields.cursor - 24
        fields.read("<i")
        axis = fields.read("<ddd")
        normal = fields.cursor - 24
        left, right = (read_order(c[3], c[4]) for c in children)
        splits.append((left, right, origin, normal, point, axis))
        return left | right

    def read(start, end):
        for tag, _, flags, pos, stop in chunks(data, start, end):
            fields = Fields(data, pos, stop, bool(flags & 2))
            if tag == b"VOBV":
                for _ in points:
                    fields.read("<ddd")
                    vertices.append(fields.cursor - 24)
            elif tag == b"BODY":
                parts.append(set())
            elif tag == b"FIGH":
                _, _, _, count, _ = (fields.read("<i")[0] for _ in range(5))
                fields.read("<ddd")
                offset = fields.cursor - 24
                ids = [fields.read("<i")[0] for _ in range(count)]
                parts[-1].update(ids)
                faces.append((offset, ids))
            elif tag == b"ORDR" and flags & 2:
                read_order(pos, stop)
                continue
            if not flags & 1:
                read(pos, stop)

    read(0, len(data))
    moved = points.copy()
    # 25 degrees about local X. Fixed coefficients keep the runtime vertex
    # fingerprint stable. All pieces sharing a seam use the same vertex IDs.
    def lift(assembly, mounts, sign):
        ids = set.union(*(parts[i] for i in assembly))
        joint = ids & set.union(*(parts[i] for i in mounts))
        _, y0, z0 = max((points[i] for i in joint), key=lambda p: p[1])
        sine, cosine = sign * 0.42261826174069944, 0.9063077870366499

        def rotate(p, y0=y0, z0=z0):
            x, y, z = p
            return (x, y0 + (y - y0) * cosine - (z - z0) * sine,
                    z0 + (y - y0) * sine + (z - z0) * cosine)

        for i in ids:
            moved[i] = rotate(points[i])
            struct.pack_into("<ddd", result, vertices[i], *moved[i])
        # Rotate the draw-order planes at the linkage seams and where the
        # blade meets the arms. Texture coordinates stay with the vertices.
        for left, right, origin, normal, point, axis in splits:
            if left <= assembly or right <= assembly:
                struct.pack_into("<ddd", result, origin, *rotate(point))
                struct.pack_into("<ddd", result, normal, *rotate(axis, 0, 0))

    lift({5, 11, 15}, {2, 8}, 1)
    lift({17, 18}, {16}, -1)
    for offset, ids in faces:
        if any(moved[i] != points[i] for i in ids):
            a, b, c = (moved[i] for i in ids[:3])
            n = _normal(a, b, c)
            if any(abs(_dot(n, _sub(moved[i], a))) > 1e-6 for i in ids):
                raise ValueError("nonplanar implement face")
            struct.pack_into("<ddd", result, offset, *n)
    for left, right, origin, normal, old_point, old_axis in splits:
        point = struct.unpack_from("<ddd", result, origin)
        axis = struct.unpack_from("<ddd", result, normal)
        for group, sign in ((left, 1), (right, -1)):
            # The original splits have submillimetre seam overlap. Allow
            # 0.01 mm for moving a seam along a slightly skewed side plane.
            ids = set.union(*(parts[i] for i in group))
            before = min(sign * _dot(old_axis, _sub(points[i], old_point)) for i in ids)
            after = min(sign * _dot(axis, _sub(moved[i], point)) for i in ids)
            if after < min(0, before) - 1e-5:
                raise ValueError("implement crossed a draw-order plane")
    # The native skin catalog authenticates the entire file including
    # normals and draw-order planes. Reject numerical drift before packaging.
    if hashlib.sha256(result).hexdigest() != "2637005c6e1cc5db72b540c7a38f6e4ae492f35a96cbd727ee270ad00c9b6b47":
        raise ValueError("transport pose differs from the validated skin catalog")
    return bytes(result)
