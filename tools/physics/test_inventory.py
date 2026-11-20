"""Malformed resource and source-scanner checks for the read-only P0 catalog."""
import math
from pathlib import Path
import struct
import tempfile
import unittest

import inventory_retail as catalog


def chunk(tag, payload, version=0, flags=0):
    return struct.pack('<4sHHI', tag, version, flags, len(payload)) + payload


def model(points, debug=False, count=None, duplicate_header=False):
    def field(fmt, *values):
        data = struct.pack(fmt, *values)
        return (struct.pack('<I', len(data)) if debug else b'') + data
    header = chunk(b'VOBH', b''.join(field('<i', n) for n in
                    [0, 0, len(points) if count is None else count]), 1, 3 if debug else 1)
    vertices = chunk(b'VOBV', b''.join(field('<ddd', *p) for p in points), 0, 3 if debug else 1)
    return chunk(b'TFBF', chunk(b'VBC_', chunk(b'VOB_', header +
        (header if duplicate_header else b'') + vertices, 2)), 1)


class CatalogTests(unittest.TestCase):
    def bounds(self, data):
        with tempfile.TemporaryDirectory(prefix='rr2nw-inventory-') as folder:
            path = Path(folder)/'fixture.vbc'
            path.write_bytes(data)
            return catalog.model_bounds(path)

    def test_plain_and_debug_formats_have_same_geometry(self):
        points = [(1.25,-2,3),(-4,5,-6),(0,0,0)]
        for debug in [False,True]:
            with self.subTest(debug=debug):
                bounds = self.bounds(model(points,debug))
                self.assertEqual(bounds['min'],[-4,-2,-6])
                self.assertEqual(bounds['max'],[1.25,5,3])
                self.assertEqual(bounds['size'],[5.25,7,9])
                self.assertEqual(bounds['vertex_count_all_bases'],3)

    def test_truncation_parent_overrun_and_duplicate_headers_rejected(self):
        valid = model([(0,1,2)])
        invalid = [valid[:11],valid[:-1],valid+b'\0',
                   model([(0,1,2)],count=2),model([(0,1,2)],duplicate_header=True)]
        for data in invalid:
            with self.subTest(size=len(data)):
                with self.assertRaises(ValueError): self.bounds(data)

    def test_bad_counts_and_nonfinite_vertices_rejected(self):
        for count in [-1,65537]:
            with self.assertRaises(ValueError): self.bounds(model([],count=count))
        for value in [math.nan,math.inf,-math.inf,1e8]:
            with self.assertRaises(ValueError): self.bounds(model([(value,0,0)]))

    def test_debug_size_is_checked_before_reading_value(self):
        data = struct.pack('<Id',4,2.0)
        with self.assertRaises(ValueError): catalog.Fields(data,0,len(data),True).read('<d')
        with self.assertRaises(ValueError): catalog.Fields(b'\0',0,1,True).read('<i')

    def test_unknown_flags_and_excessive_depth_rejected(self):
        for flags in [4,8]:
            with self.assertRaises(ValueError): list(catalog.chunks(chunk(b'TEST',b'',flags=flags)))
        data = chunk(b'LAST',b'',flags=1)
        for _ in range(66): data = chunk(b'WRAP',data)
        with self.assertRaises(ValueError): self.bounds(chunk(b'TFBF',data,1))

    def test_comments_do_not_create_calls_or_destroy_strings_and_line_numbers(self):
        source = '// LoadSkin(a,"fake.vbc","fake");\n/* ignored\nLoadSkin(a,"bad.vbc","bad"); */\nLoadSkin(a,"dir//body.vbc","real");\n'
        with tempfile.TemporaryDirectory(prefix='rr2nw-scanner-') as folder:
            path = Path(folder)/'skin.sci'
            path.write_bytes(source.encode('cp1251'))
            result = list(catalog.calls(catalog.source_text(path),'LoadSkin'))
        self.assertEqual(result,[(['a','dir//body.vbc','real'],4)])


if __name__ == '__main__': unittest.main()
