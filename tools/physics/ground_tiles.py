"""Pack the immutable Detour output of a private, single-level cook."""
from pathlib import Path
import struct

_HEADER = struct.Struct("<4Q4I")
_PACK = struct.Struct("<4sIQQ")
_LIMIT = 64 * 1024 * 1024  # per overlay file
_RECORDS = 65536


def pack_ground_tiles(tiles: list[Path], destination: Path) -> int:
    """Keep each v1 record intact, sorted by profile and tile, never across worlds."""
    index = {}
    geometry = None
    for path in tiles:
        with path.open("rb") as source:
            magic, world, profile, checksum, x, z, size, version = _HEADER.unpack(source.read(_HEADER.size))
        if geometry is None:
            geometry = world
        if (magic != 0x31454C4954574E52 or world != geometry or
                path.name != f"{profile}-{x}-{z}.nav" or size > 8 * 1024 * 1024 or
                path.stat().st_size != _HEADER.size + size):
            raise ValueError(f"invalid tile or mixed level geometry: {path}")
        key = profile, z, x
        if key in index:
            raise ValueError(f"duplicate navigation tile: {path}")
        index[key] = path

    part = 0
    batch = []
    length = _PACK.size

    def write_chunk():
        with (destination / f"ground-{part:04d}.navpack").open("xb") as output:
            output.write(bytes(_PACK.size))
            index_hash = 14695981039346656037
            for tile in batch:
                record = tile.read_bytes()
                for byte in record[:_HEADER.size]:
                    index_hash = ((index_hash ^ byte) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
                output.write(record)
            if output.tell() != length:
                raise ValueError("navigation changed during packaging")
            output.seek(0)
            output.write(_PACK.pack(b"NWP1", len(batch), geometry, index_hash))

    for key in sorted(index):
        path = index[key]
        size = path.stat().st_size
        if length + size > _LIMIT or len(batch) == _RECORDS:
            write_chunk()
            batch.clear()
            length = _PACK.size
            part += 1
        batch.append(path)
        length += size
    if batch:
        write_chunk()
    return len(index)
