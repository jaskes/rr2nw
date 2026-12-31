"""Build the local campaign placement overlay from the installed retail data."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
import struct
from pathlib import Path

from build_03n_placement_pack import placement_03n, write_pack
from dozer_transport import transport_pose
from inventory_retail import Fields, chunks, model_vertices


def verified_bytes(path: Path, expected: str) -> bytes:
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f"unrecognized retail file {path}")
    return data


def bridge_clearance(level: Path) -> dict[str, bytes]:
    # These two retail boxes share an underside 3 m above the lower road.
    # Raise that face in the local asset, not the road above or the wagon.
    # Both the renderer and the static collision importer read these vertices.
    wagon, _ = model_vertices((level / "VHL_WAG.VBC").read_bytes())
    height = max(p[1] for p in wagon) - min(p[1] for p in wagon)
    clearance = 3.5
    if not 0 < height <= clearance - .25:
        raise ValueError(f"incompatible wagon height {height} m on {level}")
    models = {}
    for name, digest, base in (
        ("BRG_DRGD.VBC", "fc8dd39625743af000a5a243648a7f0d4bf50187583e58e5ab022688c9dc5e8b", 0.),
        ("BRG_DRGB.VBC", "8a752a9fc4e6e3db451ef7f9bf44b79125940cd947b78e9c6b883743b72541b7", 3.),
    ):
        raw = verified_bytes(level / name, digest)
        points, count = model_vertices(raw)
        if count != 1 or [y for _, y, _ in points] != [base]*4 + [base + 1]*4:
            raise ValueError(f"unexpected bridge cross section in {name}")
        # One axis-aligned prism, one body, no BSP split. All normals and
        # texture coordinates stay valid. Keep the original conservative bounds.
        start, end = 0, len(raw)
        for child in (b"TFBF", b"VBC_", b"VBS_", b"VOB_", b"VOBV"):
            (entry,) = (c for c in chunks(raw, start, end) if c[0] == child)
            _, _, flags, start, end = entry
        fields = Fields(raw, start, end, bool(flags & 2))
        baked = bytearray(raw)
        for point in points[:4]:
            if fields.read("<ddd") != point:
                raise ValueError(f"incorrect lower face in {name}")
            struct.pack_into("<d", baked, fields.cursor - 16, base + clearance - 3.)
        models[name] = bytes(baked)
    return models


def city_briefing(level: Path) -> bytes:
    data = verified_bytes(level / "SCINC/BRIEF.SCI",
                          "af6e1c4fe6402055685227c13ae6f4492bd4ca970eafe1657bcec829b9a6a12f")
    # These setup scripts never create the named enemies. Retail tests isExist on
    # up to ten IDs, in reverse script order. Dropping missing names before the
    # cutoff would promote other enemies into the player's victory conditions.
    for function, setup, digest, absent in (
        (b"Miss_Fly_04", "Pwr_Mis.F04/fly_04.sc", "f260835111a4ab3d476b407b0980be91f96fd5e0d817b8d1a4e0bc6c79198ddb",
         {b"Hwz_Robot_Chaingun02", b"Hwz_Robot_Chaingun04", b"Hwz_Robot_Chaingun05"}),
        (b"Miss_Tnk_09", "Pwr_Mis.T09/tnk_09.sc", "af7bd415b87ccaf3a5e000b7aa33f445c195b48b4946499ea6d355524b3c17ba",
         {b"Hwz_Flyer_Cannon137", b"Hwz_Robot_Chaingun91", b"T09.Taxi.Falcon.13"}),
    ):
        verified_bytes(level / "BRIEF" / setup, digest)
        start = data.index(b"func void " + function + b"()")
        end = data.index(b"\n}", start)
        lines = data[start:end].splitlines(keepends=True)
        goals = []
        for index, line in enumerate(lines):
            match = re.fullmatch(rb'\s*nNode := p_AddSuccessKill\s*\(nNode,"([^"]+)"\);\s*', line)
            if match:
                goals.append((index, match[1]))
        retained = goals[-10:]
        if not absent.issubset(name for _, name in retained) or len(retained) != 10:
            raise ValueError(f"unexpected retail objectives in {function!r}")
        keep = {index for index, name in retained if name not in absent}
        for index, _ in goals:
            if index not in keep:
                lines[index] = b"//" + lines[index]
        data = data[:start] + b"".join(lines) + data[end:]
    return data


def incline_01n_rail_frame(route: bytes) -> tuple[bytes, bytes]:
    # Placement 1829 uses a local origin below the centre of the opening.
    # Keep that opening fixed while aligning local +Z with the ascending track.
    nodes = route.splitlines()[2:]
    start, end = ([float(v) for v in line.strip(b"[]").split(b",")] for line in nodes[126:128])
    dx, dy, dz = (b - a for a, b in zip(start, end))
    yaw = math.atan2(dx, dz)
    pitch = math.atan2(dy, math.hypot(dx, dz))
    x = (math.cos(yaw), 0, -math.sin(yaw))
    y = (-math.sin(yaw) * math.sin(pitch), math.cos(pitch), -math.cos(yaw) * math.sin(pitch))
    z = (math.sin(yaw) * math.cos(pitch), math.sin(pitch), math.cos(yaw) * math.cos(pitch))
    pivot = (515, 187.223, -1235)
    original = struct.pack("<12d", 1, 0, 0, 515, 0, 1, 0, 183.125, 0, 0, 1, -1235)
    rows = [(x[i], y[i], z[i], pivot[i] - y[i] * (pivot[1] - 183.125)) for i in range(3)]
    return original, struct.pack("<12d", *(value for row in rows for value in row))


def write_campaign(root: Path, manifest: dict, files: dict[str, bytes]) -> None:
    """Stage an installed campaign, including the engine's content pin."""
    if manifest["id"] != "rr2nw.campaign-placement":
        raise ValueError("test fixtures are not distribution content")
    if sorted(row["source"] for row in manifest["files"]) != sorted(files):
        raise ValueError("campaign entries must have unique sources and cover every file")
    paths = {**files, "mod.json": (json.dumps(manifest, indent=2) + "\n").encode()}
    rows = "".join(f"{hashlib.sha256(data).hexdigest()}  placement/{name}\n"
                   for name, data in sorted(paths.items()))
    digest = hashlib.sha256(rows.encode()).hexdigest().encode("ascii")
    pin = root / "engine" / "campaign.sha256"
    if pin.exists() and pin.read_bytes() != digest:
        raise FileExistsError(f"different campaign already installed in {root}")
    write_pack(root / "placement", manifest, files)
    pin.parent.mkdir(parents=True, exist_ok=True)
    if not pin.exists():
        with pin.open("xb") as out:
            out.write(digest)


def build(retail: Path, destination: Path, submarine_shoal: bool = False, damaged_garage: bool = False,
          encounter_s22: str | None = None, four_legged_corner: bool = False, follow_observer: bool = False,
          *, walker_drive: bool = False, pedestrian_traffic: bool = False, mount_yard: bool = False,
          bridge_view: bool = False, navigation: Path | None = None,
          stock: bool = False) -> None:
    manifest, files = placement_03n(retail)
    manifest.update(id="rr2nw.campaign-placement", version="1.22.0")
    for city in ("01D", "01N"):
        target = f"Level.{city}/car_buld.vbc"
        source = f"maps/{city}/car_buld.vbc"
        files[source] = transport_pose((retail / target).read_bytes())
        manifest["files"].append({"source": source, "target": target})
    briefing = "scripts/01D/BRIEF.SCI"
    files[briefing] = city_briefing(retail / "Level.01D")
    manifest["files"].append({"source": briefing, "target": "Level.01D/SCINC/BRIEF.SCI"})

    # Fixed guideway geometry is authored per Level. Each recording has been
    # physically driven by the movement lab against this retail route.
    train_route = retail / "Level.01N/Route/Pwr_Def/train_01.rt"
    route_bytes = train_route.read_bytes()
    if hashlib.sha256(route_bytes).hexdigest() != "b37d47c62b72b3ce97fe244d86177dd3597acdb16a2201251c4b82b2022f7472":
        raise ValueError(f"unrecognized retail route {train_route}")
    recordings = sorted((Path(__file__).parent / "guideways" / "01N").glob("guideway-v2-*.poses"))
    if not recordings:
        raise FileNotFoundError("missing cooked 01N guideway recordings")
    for track in recordings:
        source = f"maps/01N/Navigation/{track.name}"
        files[source] = track.read_text(encoding="ascii").encode("ascii")
        manifest["files"].append({"source": source, "target": f"Level.01N/Navigation/{track.name}"})

    def overlay(target: str, expected: str, moves: tuple, source: str) -> None:
        data = verified_bytes(retail / target, expected)
        for before, after in moves:
            if data.count(before) != 1:
                raise ValueError(f"expected one marker in {target}: {before!r}")
            data = data.replace(before, after)
        files[source] = data
        manifest["files"].append({"source": source, "target": target})

    # The original F06 patrol starts with one tread against a 77-degree bank.
    # Move its first marker onto the adjoining ground, keeping the patrol loop.
    overlay("Level.01D/Route/Pwr_Mis.F06/f06_t_03.rt",
            "11c83615907bd4df8bbcf48093ca7c7aabc31270ed401a6c92470e887e613e2d",
            ((b"[677.877,173.100,-4222.668]", b"[669.627,173.100,-4222.918]"),),
            "maps/01D/Pwr_Mis.F06/f06_t_03.rt")

    # The stop at node 14 anchors the rear contact. Centre the 76.02 m ship
    # chord on the escape zone and give its nose an outbound rail to follow.
    overlay("Level.01D/Route/Pwr_Mis.F06/f06_craft.rt",
            "47b5ff4d4a5a94915f6d380a0ed9c5bd3a4104c5086f8900c695485b8d815462",
            ((b"f06_craft\r\n15\r\n", b"f06_craft\r\n16\r\n"),
             (b"[5050.000000,310.000000,-2700.000000]",
              b"[5011.997693,310.000000,-2699.155748]\r\n[5089.002061,310.000000,-2700.866462]")),
            "maps/01D/Pwr_Mis.F06/f06_craft.rt")

    # The two missions reuse this tank yard. Each row is 7 m from its wall.
    # Allow 8.25 m for either end of the 15.58 m hull, keeping all six bays.
    tank_yard = tuple(
        (f"[{x},{row},111.050]".encode("ascii"), f"[{x},{clear_row},111.050]".encode("ascii"))
        for row, clear_row, bays in (
            ("1930.000", "1928.750", ("549.512", "528.028", "506.081")),
            ("1841.000", "1842.250", ("550.518", "528.830", "507.698")),
        )
        for x in bays
    )
    for number, digest in (
        ("02", "9fd5c0e140d70148a7dbe21b23eae6b015020b4c4543c8fca7be3dfe2fc60a67"),
        ("03", "3de6c4a9346db22f13f719d71341e2e778e474dde31cedae03a9f61610716703"),
    ):
        name = f"Pwr_Mis.F{number}/fly_{number}.sc"
        overlay(f"Level.01D/BRIEF/{name}", digest, tank_yard, f"scripts/01D/{name}")

    # These three Laser City towers have only 5 m under the slab. Park the
    # 6.98 m heavy tanks beside the openings on the same floor and heading.
    overlay("Level.01D/BRIEF/Pwr_Mis.T07/tnk_07.sc",
            "a140e68b21afaa01587fdc9ad716b608bc49dee456064129d31d7723d559599a",
            ((b"[575.885,3287.301,33.000]", b"[559.500,3287.301,33.000]"),
             (b"[773.198,3290.403,33.000]", b"[797.250,3290.403,33.000]"),
             (b"[773.765,3492.535,33.000]", b"[797.250,3492.535,33.000]")),
            "scripts/01D/Pwr_Mis.T07/tnk_07.sc")

    # The T06 is 11.6 m wide at a 10 m courtyard entrance. Translate the
    # three joined sections together on their level foundation. Keep the
    # first turn within the widened lane and the other ten markers in place.
    moves = []
    for x, z, cos_yaw, sin_yaw in ((4377, -2754, 1, 0),
                                   (4357, -2789, 7.044874666267686e-16, -1),
                                   (4397, -2789, 7.044874666267686e-16, -1)):
        original = (cos_yaw, 0, sin_yaw, x, 0, 1, 0, 98.75, -sin_yaw, 0, cos_yaw, z)
        moves.append((struct.pack("<12d", *original), struct.pack("<12d", *original[:-1], z + 3.5)))
    overlay("Level.03N/1.sce", "79b199795fbd1925383253b7f1e57a0b4b858f5f686fda831a7ec65c4432c620",
            tuple(moves), "maps/03N/yard.sce")
    overlay("Level.03N/Route/DEF/rb50.rt", "fe7d65932dbfb5f7d14407f41c60a611623f5b3f3d998303fae689abb34f9a80",
            ((b"[4381.640000,100.550000,-2821.400000]", b"[4381.640000,100.550000,-2818.400000]"),),
            "maps/03N/rb50.rt")
    # The T05 cannot settle at the first A37 marker on the slope.
    # The adjacent footprint half a metre south carries the loaded chassis.
    overlay("Level.03N/Route/A37/erb04.rt", "587f17314fd2e6d79c74d232f43b6c8a39147b38fc0e20110cb1ed4d03b4f887",
            ((b"[3605.670000,85.820000,-1667.670000]", b"[3605.670000,85.820000,-1668.170000]"),),
            "maps/03N/A37/erb04.rt")
    overlay("Level.01N/1.sce", "1c72398e7c84ed6436d7da08ed3e70a66f804de84da1a4e504dcc598df8c4df4",
            (incline_01n_rail_frame(route_bytes),), "maps/01N/1.sce")
    # Mission-only parking. The four original city hulls intersect the level
    # and the helicopter cannot balance on the original terrain footprint.
    overlay("Level.01N/Brief/mission.sc",
            "1bdf7bbe0469fb9db52627a7168e0021311af101ba9e04e36808753f44205005",
            ((b"[3961.029,3125.603,109.550]", b"[3961.029,3136.853,109.550]"),
             (b"[539.271,1929.315,109.550]", b"[539.271,1928.815,109.550]"),
             (b"[494.380,1929.813,109.550]", b"[494.380,1928.813,109.550]"),
             (b"[4305.735,1173.807,113.300]", b"[4305.735,1174.807,113.300]")),
            "scripts/01N/mission.sc")
    # The outbound A13 patrol shares this hillside with the A15 reinforcement.
    # Its fifth and sixth destinations lie on 62 and 81 degree terrain faces.
    # Keep the sequence and elevation markers along the traversable strip below.
    overlay("Level.02N/Route/A13/G00.RT",
            "61af31569384df387ba35ca4f11f21f6d93b20d733f6e583bae4be3289dea7b2",
            ((b"[2963.000000,0.050000,-2966.000000]", b"[2963.000000,0.050000,-2952.000000]"),
             (b"[2995.000000,0.050000,-2951.500000]", b"[2995.000000,0.050000,-2942.000000]")),
            "maps/02N/A13/g00.rt")
    # A19 uses the same hillside. Move its start four metres along the
    # first leg, and keep the two bank destinations on the walkable strip.
    overlay("Level.02N/Route/A19/G00.RT",
            "3fa07e46a604d0987e720495bbae0bf6ac714fc3303741c0b0bb76685a6a1d49",
            ((b"[2793.640000,0.050000,-2965.450000]", b"[2797.538000,0.050000,-2966.346000]"),
             (b"[2968.330000,0.050000,-2960.000000]", b"[2968.330000,0.050000,-2952.000000]"),
             (b"[2995.000000,0.050000,-2951.500000]", b"[2995.000000,0.050000,-2942.000000]")),
            "maps/02N/A19/g00.rt")
    # The A15 reinforcement starts on the bank and its next two markers also
    # lie on the face. Keep the approach in the adjoining walkable strip.
    overlay("Level.02N/Route/A15/G02.RT",
            "6188dea0712cb8d1557c462da4615f425d5e09e336660f8b92520f0607e54a4d",
            ((b"[2989.470000,0.050000,-2954.740000]", b"[2982.000000,0.050000,-2952.000000]"),
             (b"[2937.780000,0.050000,-2977.780000]", b"[2938.000000,0.050000,-2962.000000]"),
             (b"[2910.000000,0.050000,-2982.730000]", b"[2910.000000,0.050000,-2972.000000]")),
            "maps/02N/A15/g02.rt")
    overlay("Level.02N/Brief/br2g03.sc",
            "2310a518ae50b5a85038557d8f25670786e039225974e3586cfd4279db47e977",
            ((b"[3084.251, 2800.139, 52.026]", b"[3084.251, 2800.639, 52.026]"),),
            "scripts/02N/br2g03.sc")
    # Preserve the original release height and route order. Both feet can
    # sustain the initial heading one metre north of the first A20 marker.
    overlay("Level.02D/Route/A20/eg00.rt",
            "17c5f6d284a59843cecaa5d2fce51592d1e39e889c291b73c35eb48283ed67b4",
            ((b"[3285.710000,0.050000,-2469.520000]", b"[3285.710000,0.050000,-2468.520000]"),),
            "maps/02D/A20/eg00.rt")
    # Five robot parking places clip the east wall in both versions of the
    # city. The two additional night markers are under a low roof.
    city = (
        (b"[3848.955,3644.359", b"[3848.205,3644.359"),
        (b"[3848.928,3632.775", b"[3848.428,3632.775"),
        (b"[3848.905,3622.435", b"[3848.405,3622.435"),
        (b"[3848.718,3610.619", b"[3848.218,3610.619"),
        (b"[3848.593,3599.048", b"[3848.343,3599.048"),
    )
    night = (
        (b"[4743.886,4367.943", b"[4743.886,4378.943"),
        (b"[4730.901,4367.686", b"[4730.901,4378.936"),
    )
    for level, parking_hash, moves, people_hash in (
        ("01D", "68a9fc60459a59839158bec5fb9f946a9a856571c2f2395a20041fc71bde1bb1", city,
         "b336b3887cbc5aa75011d9f4dbcc6a4a75e7eeeb0c8337e3becc771988ebe7eb"),
        ("01N", "0fb6ae65eab04478c5ff5f117aecc58459a21d7fc735be32931a76b6b5a46a9f", city + night,
         "9da15948c1e97080327433349dd73985bf9223d04d7794d9d113e673266b4731"),
    ):
        overlay(f"Level.{level}/SCINC/SET_TAXI.SCI", parking_hash, moves, f"scripts/{level}/SET_TAXI.SCI")
        # The four-foot patrol straddles the quarry lip. Move its first
        # footprint 3.5 m west and retain every following waypoint.
        overlay(f"Level.{level}/Route/Pwr_Def/rp_hg_02.rt",
                "5097cbaf3a923bd68a6a48fb7164c4c3fe56632e388ef35b58dba2ce446f8582",
                ((b"[2678.030000,40.530000,-3354.260000]", b"[2674.530000,40.530000,-3354.260000]"),),
                f"maps/{level}/rp_hg_02.rt")
        # The guideway points describe the wagon centre. Use the measured
        # model centre to place its underside inside the station opening.
        overlay(f"Level.{level}/SCINC/PEOPLE.SCI", people_hash,
                ((b'"sk.train.wagon",30,2,-3,500', b'"sk.train.wagon",30,2,-2.173913,500'),),
                f"scripts/{level}/PEOPLE.SCI")
    for level in ("02D", "02N"):
        for model, data in bridge_clearance(retail / f"Level.{level}").items():
            source = f"maps/{level}/{model}"
            files[source] = data
            manifest["files"].append({"source": source, "target": f"Level.{level}/{model}"})
        # The dragon's wing overlaps a building. The helix's tail lifts
        # its belly beyond the stable landing angle on the edge of a slope.
        overlay(f"Level.{level}/SCINC/SET_TAXI.SCI",
                "6ba1bbeedee9dfbd68a9c80aabb23507fa0fa050cef14bc8dec22627ecc4988c",
                ((b"[2289.035,1545.725,80.001]", b"[2289.285,1545.725,80.001]"),
                 (b"[4096.257,1916.923,144.477]", b"[4096.257,1916.423,144.477]")),
                f"scripts/{level}/SET_TAXI.SCI")
        for name, expected, before, after in (
            ("tank20", "3ee096d7fcd089e3c0a27ae5a5b60c80cdbd5610bb1b90b6e03e5d7f13d97a7c",
             b"[3027.170000,67.990000,-2450.440000]", b"[3027.170000,67.990000,-2453.190000]"),
            ("tank34", "ccf337f1ad349a7a04eac0fd3b4956d1a435918ebe04d4fe4683d775815d11d3",
             b"[1098.990000,83.390000,-3118.450000]", b"[1098.990000,83.390000,-3118.200000]"),
        ):
            overlay(f"Level.{level}/Route/{name}.rt", expected, ((before, after),), f"maps/{level}/{name}.rt")
    # Keep the helicopter clear of the scenery and the two parked steam
    # vehicles clear of the lorry's quay and city arrival lanes.
    overlay("Level.04D/SCINC/SET_TAXI.SCI",
            "c6583ebdd346371f933a497df12bbc5f0e4a37b5bc0f7292a9e708fb4fd9e967",
            ((b"[768,2589,105]", b"[769.75,2589,105]"),
             (b"[4327,3391,42.5]", b"[4324,3385,42.5]"),
             (b"[4206,3011,42.5]", b"[4205,3016,42.5]")), "scripts/04D/SET_TAXI.SCI")
    overlay("Level.04D/Route/man37.RT",
            "3b971560bad7182c661d287018f31c2038359364b42d365d88dc52f61f66cfc2",
            ((b"[4130.600000,44.800000,-2989.740000]", b"[4131.670000,44.800000,-2990.791000]"),),
            "maps/04D/man37.rt")
    # The first G0 command-group marker straddles a terrain crease. The
    # adjacent footprint 3.5 m away carries the eight stations of its tank.
    overlay("Level.04D/Route/G00/m1_g0.rt",
            "1f152293844792685131ff687a7ff3a1f35d7160b87b290894ffe40ea5f1268f",
            ((b"[2322.000000,0.050000,-2666.000000]", b"[2318.532022,64.011127,-2666.472368]"),),
            "maps/04D/G00/m1_g0.rt")
    # Three authored arrivals lie on shoals or the shore. Retain their
    # order and altitude, moving the hull into the adjacent channel.
    overlay("Level.04D/Route/SUB1.RT",
            "a0ec45e1a278f897687694a811fbae8b5226292038446a793dbdaa60c23c86b7",
            ((b"[3106.032,39.634,-1655.429]", b"[3114.032,39.634,-1647.429]"),
             (b"[3151.258,39.444,-1678.721]", b"[3151.258,39.444,-1662.721]"),
             (b"[3300.893,39.435,-1788.441]", b"[3295.893,39.435,-1788.441]")),
            "maps/04D/sub1.rt")
    overlay("Level.05D/Route/car6.rt",
            "daaa7d96c4e67cc23638bd12a5eff0b30e441e27fd850bc7ee83e2aad56286e8",
            ((b"[2345.310000,41.050000,-3109.860000]", b"[2343.815505,41.050000,-3109.731609]"),),
            "maps/05D/car6.rt")
    # Three land vehicles straddle a ledge or fixed geometry, and one motorboat
    # overlaps its mooring. An insect has its height and map axis transposed and
    # repeats the next insect when corrected. Park the pair side by side.
    overlay("Level.05D/SCINC/SET_TAXI.SCI",
            "3064a3a559377acf5e96226590ea2d07ab07c7ec997a8dac75549cb38db59618",
            ((b"[4329.270,3266.258,38.613]", b"[4329.270,3265.258,38.613]"),
             (b"[727.669,1597.940,63.251]", b"[727.919,1597.940,63.251]"),
             (b"[703.633,3452.004,99.660]", b"[703.633,3452.754,99.660]"),
             (b"[1628.744,3623.792,46.601]", b"[1628.994,3623.792,46.601]"),
             (b"[1777.475,148.998, -1175.852]", b"[1782.671,1178.852,148.998]")),
            "scripts/05D/SET_TAXI.SCI")
    # Keep the two parallel takeoff lanes a wingspan apart. Both aircraft
    # face the same way, with wings 7.30 m across and centres 8.229 m apart in X.
    overlay("Level.05D/Brief/ma33.sc",
            "786de3efe33ccfe7c2b301c59e737bcc98bd199fbd5f655219b304d32616437e",
            ((b"[2692.898,2598.867,140.959]", b"[2687.398,2598.867,140.959]"),),
            "scripts/05D/ma33.sc")
    # Move the start along its original first leg. Preserve all later nodes,
    # event order, node count, actor attributes and the retail file encoding.
    for name, expected, before, after in (
        ("msl20", "979676d6dc1993448233451b8a8971c449de8eb6908068e95d9f1471c0339ba8",
         b"[3954.262,25.398,-2532.367]", b"[3954.446,26.639,-2534.359]"),
        ("msl23", "1a21229ddb2f448c3396361e3a83f3dc0c2ddad1ea67449835ae570b41e9a194",
         b"[3385.513,97.662,-1026.323]", b"[3390.505,97.078,-1026.038]"),
        ("msl41", "4928c5a81cd715f24bc08db4baa2d86fd32acdc80f0b08322bcbe621b2d20b56",
         b"[1120.757,58.041,-3270.792]", b"[1119.214,62.991,-3263.964]"),
    ):
        overlay(f"Level.06N/Route/CIVIL/{name}.rt", expected, ((before, after),), f"maps/{name}.rt")
    if submarine_shoal:
        route = "maps/04D/sub1.rt"
        name, count, *points = files[route].splitlines()
        if name != b"Route.sub1" or int(count) != len(points) or len(points) != 204:
            raise ValueError("unexpected submarine route")
        segment = points[174:181]
        files[route] = b"\r\n".join([name, str(len(segment)).encode("ascii"), *segment, b""])
        manifest["id"] = "rr2nw.test-submarine-shoal"
    if follow_observer:
        overlay("Level.04D/LEVEL.CFG",
                "e16217c21bb27f65a4512948114370bbddd8e546c34f2aa32434adc7b0b90890",
                ((b"Init=2514.982 64.428 -2296.926", b"Init=4149.000 44.200 -2978.000"),),
                "maps/04D/LEVEL.CFG")
        manifest["id"] = "rr2nw.test-follow-observer"
    if pedestrian_traffic:
        overlay("Level.03N/Brief/ms25.sc",
                "f0c1854d003c2844ba24d8ded74b18ed6294704f3b4f37749c45334235fe6a56",
                ((b"func void main()", b"const int unit_EV_MOVE_TO extern;\r\nfunc void main()\r\n var int owner,slot,ev;"),
                 (b" CreateGroupsS25();", b""" CreateGroupsS25();
 s_SearchObjectID(owner,slot,"i.unit.ms25.mn00");
 ev:=s_OpenEventData(EDO_WRITE);
 s_WriteInt(ev,2);
 s_WriteFloat(ev,2783.0);
 s_WriteFloat(ev,61.25);
 s_WriteFloat(ev,-2670.0);
 s_WriteFloat(ev,0.85);
 s_CloseEventData(ev);
 s_IssueEvent(ev,unit_EV_MOVE_TO,s_GetTime()+1.0,owner,slot);""")),
                "scripts/03N/ms25-order.sc")
        manifest["id"] = "rr2nw.test-pedestrian-traffic"
    if bridge_view:
        # Only move the player's start. Both patrols keep the campaign schedule.
        overlay("Level.02N/LEVEL.CFG",
                "03a116209026cf6bff18dfe8c1e5b46151b1c323307083b94a0bdde8083ddc36",
                ((b"Init=2865.980 130.872 -3157.680", b"Init=1305.5 64.35 -3447"),),
                "maps/02N/LEVEL.CFG")
        manifest["id"] = "rr2nw.bridge-view"
    if mount_yard:
        # Exchange the parked mount and the first A20 rider. Preserve the taxi
        # script call so the rest of the populated level keeps its original IDs.
        parking = "scripts/02D/SET_TAXI.SCI"
        bay = b"[1210.196,3041.285,84.501],140~"
        if files[parking].count(bay) != 1:
            raise ValueError("unexpected 02D dinosaur parking position")
        files[parking] = files[parking].replace(bay, b"[3285.710,2468.520,64.500],270~")
        files["maps/02D/A20/eg00.rt"] = (b"ma20.eg00\r\n2\r\n[1210.196000,82.500000,-3041.285000]\r\n"
                                          b"[1203.768124,82.500000,-3033.624556]\r\n")
        manifest["id"] = "rr2nw.test-mount-yard"
    if walker_drive:
        overlay("Level.06N/LEVEL.CFG",
                "01e0ab0c7287cbdfdbdecd51751b1f3d8debc6d967eb56d9b02c48656129d2da",
                ((b"Init=1428 164.2 -2394.45 0 0", b"Init=619.1 52.4 -2875.77 0 90"),
                 (b"Number=2", b"Number=1")), "maps/06N/mount-start.cfg")
        # The original 06N roster is empty. Use the supported one-taxi roster
        # in this playtest so F1 enters the retail vehicle on the survey slope.
        overlay("Level.06N/Scinc/SET_TAXI.SCI",
                "214274376dcc9b0179f2aab7e06d6dab8bb3a1715833d05d3272b4677893da45",
                ((b'ctID := s_AddClassTable("Taxi",80);',
                  b'ctID := s_AddClassTable("Taxi",20);\r\n'
                  b'   CreateTaxi3D(ctID,[624.307,2875.769,52.327],216~,"Taxi.Attr.vhl_robt");'),),
                "scripts/06N/mount-taxi.sci")
        manifest["id"] = "rr2nw.test-06n-walker-drive"
    if damaged_garage:
        overlay("Level.01N/LEVEL.CFG",
                "b3e71b24adea91a1f2c60273d3d6a8860ca44a71bdd43dca53a3cb0f08c5c179",
                ((b"Init=4411.000 123.050 -3178.690", b"Init=551.271 111.250 -1928.815"),),
                "maps/01N/LEVEL.CFG")
        manifest["id"] = "rr2nw.test-damaged-garage"
    if four_legged_corner:
        target = "Level.03N/Route/DEF/rb45.rt"
        data = (retail / target).read_bytes()
        if hashlib.sha256(data).hexdigest() != "d2241efad6707f2b2b1bfb8c81c7316c45824fb8ec4687880aff66f42c7b9dee":
            raise ValueError(f"unrecognized patrol in {target}")
        name, count, *points = data.splitlines()
        segment = points[22:28]
        if count != b"38" or len(segment) != 6:
            raise ValueError("missing four-legged patrol corner")
        source = "maps/03N/rb45.rt"
        files[source] = b"\r\n".join([name, b"6", *segment, b""])
        manifest["files"].append({"source": source, "target": target})
        manifest["id"] = "rr2nw.test-four-legged-corner"
    if encounter_s22:
        overlay("Level.03N/LEVEL.CFG",
                "088348ed0487ecf4e22f6d6fd36078ce4176cb9fda430c7a04ee78506e6cb52d",
                ((b"Init=2462.448 64.157 -2635.833", b"Init=2197.000 69.000 -2631.000"),),
                "maps/03N/LEVEL.CFG")
        manifest["id"] = f"rr2nw.test-encounter-s22-{encounter_s22}"
    if encounter_s22 in ("open", "guard", "covered"):
        # The open street starts at least 68 m from every authored robot spawn.
        exit_offset = b"[-67.910,20.750,80.300]" if encounter_s22 == "covered" else b"[-192.000,19.000,15.000]"
        overlay("Level.03N/Scinc/RECRCEN.SCI",
                "9eac5741143951c5edfd34a9eda2bdccac08fed8517eda84bbcf9f992a5d624e",
                ((b"SetRCEject(oRCID,oRCCP,[10,1,0])", b"SetRCEject(oRCID,oRCCP," + exit_offset + b")"),),
                "scripts/03N/RECRCEN.SCI")
    if encounter_s22 == "guard":
        # The four mission actors spawn normally. Their first patrol command
        # falls beyond the 20-second encounter so shooting cannot use MOVE.
        header = b"func void CreateGroupsS22()"
        guard = b"""func void CreateS22Guard(str unitName,str road,str file,int delay)
 var int routes,people;
{routes:=s_SearchSeanceClassTable("Route");
 people:=s_SearchSeanceClassTable("People");
 s_LoadRoute(routes,file,road);
 CreateManEx(people,"peop.attr.war_t05",road,delay,unitName,0,1,30);
 s_SetCommander(unitName,"Robots");
}
"""
        changes = [(header, guard.replace(b"\n", b"\r\n") + header)]
        for index in range(4):
            call = f'CreateRobotsRobotThird("r.unit.ms22.rb0{index}"'.encode("ascii")
            changes.append((call, call.replace(b"CreateRobotsRobotThird", b"CreateS22Guard")))
        overlay("Level.03N/Brief/ms22.sc", "a82e738dbf8a38bfbb38807b8e7fae4458b481f925bc3a07dcede8bfaaa8f6af",
                tuple(changes), "scripts/03N/ms22.sc")
    if navigation is not None:
        if not navigation.is_dir():
            raise FileNotFoundError(navigation)
        for level in sorted(navigation.iterdir()):
            if not re.fullmatch(r"[0-9]{2}[DN]", level.name) or not level.is_dir():
                raise ValueError(f"unexpected navigation directory {level}")
            for path in sorted(level.iterdir()):
                if not re.fullmatch(r"(?:patrol\.(?:schedule|motion|walk)|patrol-[0-9]+\.turn|ground-[0-9]{4}\.navpack|[0-9]+-[0-9]+-[0-9]+\.nav)", path.name):
                    raise ValueError(f"unexpected navigation file {path}")
                source = f"maps/{level.name}/Navigation/{path.name}"
                files[source] = path.read_bytes()
                manifest["files"].append({"source": source, "target": f"Level.{level.name}/Navigation/{path.name}"})
        if len(manifest["files"]) > 1024:
            raise ValueError("navigation exceeds the mod file limit")
        if len((json.dumps(manifest, indent=2) + "\n").encode()) > 256 * 1024:
            raise ValueError("navigation exceeds the mod manifest size limit")
    if stock:
        write_campaign(destination, manifest, files)
    else:
        write_pack(destination, manifest, files)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("retail", type=Path)
    parser.add_argument("--navigation", type=Path, help="include the output of cook_campaign_navigation.py")
    parser.add_argument("destination", type=Path)
    parser.add_argument("--stock", action="store_true",
                        help="stage placement/ and engine/campaign.sha256 inside the installation root")
    fixture = parser.add_mutually_exclusive_group()
    fixture.add_argument("--submarine-shoal", action="store_true", help="use 04D route nodes 174 through 180 for the regression")
    fixture.add_argument("--follow-observer", action="store_true", help="watch the two 04D walkers from the quay")
    fixture.add_argument("--walker-drive", action="store_true", help="start on foot beside a rideable 06N biped on a slope")
    fixture.add_argument("--bridge-view", action="store_true", help="start beside the 02N wagon crossing")
    fixture.add_argument("--mount-yard", action="store_true", help="start the A20 dinosaur in the fenced 02D parking bay")
    fixture.add_argument("--pedestrian-traffic", action="store_true", help="order an S25 infantryman from the upper platform to the street")
    fixture.add_argument("--damaged-garage", action="store_true", help="start the 01N player beside the damaged mission tank")
    fixture.add_argument("--encounter-s22", choices=("entry", "open", "guard", "covered"),
                         help="stage a walk into the original 03N centre or an encounter at its scripted exit")
    fixture.add_argument("--four-legged-corner", action="store_true", help="start the 03N patrol at retail nodes 22 through 27")
    arguments = parser.parse_args()
    build(arguments.retail, arguments.destination, arguments.submarine_shoal, arguments.damaged_garage,
          arguments.encounter_s22, arguments.four_legged_corner, arguments.follow_observer,
          walker_drive=arguments.walker_drive, pedestrian_traffic=arguments.pedestrian_traffic, mount_yard=arguments.mount_yard,
          bridge_view=arguments.bridge_view, navigation=arguments.navigation, stock=arguments.stock)
