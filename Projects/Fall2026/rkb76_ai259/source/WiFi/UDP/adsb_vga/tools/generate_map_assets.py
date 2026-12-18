#!/usr/bin/env python3
"""Build offline state, coastline, and lake outlines for the Ithaca map.

Only Python's standard library is required. Normal firmware builds use the
committed header and never download GIS data. Sources are pinned by SHA-256.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
from urllib.request import urlopen
from zipfile import ZipFile

LATITUDE, LONGITUDE = 42.4439, -76.5031
EARTH_RADIUS_MI = 3958.76
HALF_WIDTH_MI = 500
UNITS_PER_MILE = 64
TOLERANCES = (0.03, 0.15, 0.5, 1.5, 4.0)
SOURCES = (
    ("states.zip", 0, "https://www2.census.gov/geo/tiger/GENZ2025/shp/cb_2025_us_state_5m.zip",
     "8a45692bc532dbd38938a1924f445850cef2682ea67d750d7fd2f19cfe836903"),
    ("coastline.zip", 1, "https://naturalearth.s3.amazonaws.com/10m_physical/ne_10m_coastline.zip",
     "bfa04cdbcbef07ef90dfca1dabb48062eca29900a113df0f389303e255484017"),
    ("lakes.zip", 1, "https://naturalearth.s3.amazonaws.com/10m_physical/ne_10m_lakes.zip",
     "0803a06f9c3cb4671d89b68c48b142aad9366ba40f665245e12a913fbc61722a"),
    ("lakes-supplement.zip", 1, "https://naturalearth.s3.amazonaws.com/10m_physical/ne_10m_lakes_north_america.zip",
     "96c824a2f2646ea8b16fe6711f7906ba690788a547f51e391654c8e94271ffba"),
)


def project(latitude, longitude):
    """Same spherical azimuthal-equidistant projection as adsb_relative()."""
    a, b = math.radians(LATITUDE), math.radians(latitude)
    delta = math.radians(longitude - LONGITUDE)
    h = math.sin((b-a)/2)**2 + math.cos(a)*math.cos(b)*math.sin(delta/2)**2
    distance = EARTH_RADIUS_MI*2*math.atan2(math.sqrt(max(0, h)), math.sqrt(max(0, 1-h)))
    bearing = math.atan2(math.sin(delta)*math.cos(b),
                         math.cos(a)*math.sin(b)-math.sin(a)*math.cos(b)*math.cos(delta))
    return distance*math.sin(bearing), distance*math.cos(bearing)


def clip_segment(a, b, limit=HALF_WIDTH_MI):
    """Clip an existing segment; do not manufacture polygon closing edges."""
    lo, hi = 0.0, 1.0
    dx, dy = b[0]-a[0], b[1]-a[1]
    for p, q in ((-dx, a[0]+limit), (dx, limit-a[0]), (-dy, a[1]+limit), (dy, limit-a[1])):
        if p == 0:
            if q < 0:
                return None
        else:
            value = q/p
            if p < 0:
                lo = max(lo, value)
            else:
                hi = min(hi, value)
            if lo > hi:
                return None
    return ((a[0]+lo*dx, a[1]+lo*dy), (a[0]+hi*dx, a[1]+hi*dy))


def clip_path(points):
    paths, current = [], []
    for a, b in zip(points, points[1:]):
        segment = clip_segment(a, b)
        if segment is None:
            if len(current) > 1:
                paths.append(current)
            current = []
            continue
        a, b = segment
        if current and math.dist(current[-1], a) < 1e-7:
            current.append(b)
        else:
            if len(current) > 1:
                paths.append(current)
            current = [a, b]
    if len(current) > 1:
        paths.append(current)
    return paths


def simplify(points, tolerance):
    keep, stack = {0, len(points)-1}, [(0, len(points)-1)]
    while stack:
        start, end = stack.pop()
        a, b = points[start], points[end]
        dx, dy = b[0]-a[0], b[1]-a[1]
        length2 = dx*dx+dy*dy
        best, index = tolerance*tolerance, None
        for i in range(start+1, end):
            p = points[i]
            t = max(0, min(1, ((p[0]-a[0])*dx+(p[1]-a[1])*dy)/length2)) if length2 else 0
            distance2 = (p[0]-a[0]-t*dx)**2+(p[1]-a[1]-t*dy)**2
            if distance2 > best:
                best, index = distance2, i
        if index is not None:
            keep.add(index)
            stack.extend(((start, index), (index, end)))
    return [points[i] for i in sorted(keep)]


def read_shapes(path):
    with ZipFile(path) as archive:
        shp = archive.read(next(n for n in archive.namelist() if n.endswith(".shp")))
        dbf = archive.read(next(n for n in archive.namelist() if n.endswith(".dbf")))
    count, header, size = struct.unpack_from("<IHH", dbf, 4)
    fields = [(dbf[i:i+11].split(b"\0")[0].decode(), dbf[i+16]) for i in range(32, header-1, 32)]
    records = []
    for i in range(count):
        raw = dbf[header+i*size:header+(i+1)*size]
        props, offset = {}, 1
        for name, length in fields:
            props[name] = raw[offset:offset+length].decode("utf-8", errors="replace").strip()
            offset += length
        records.append(props)
    position, index = 100, 0
    while position < len(shp):
        length = struct.unpack_from(">I", shp, position+4)[0]*2
        data = shp[position+8:position+8+length]
        position += 8+length
        kind = struct.unpack_from("<I", data)[0]
        if kind in (3, 5, 13, 15, 23, 25):
            parts, count = struct.unpack_from("<II", data, 36)
            starts = list(struct.unpack_from("<"+"I"*parts, data, 44))+[count]
            begin = 44+4*parts
            points = [project(lat, lon) for lon, lat in struct.iter_unpack("<dd", data[begin:begin+16*count])]
            props = records[index]
            name = props.get("name") or props.get("NAME") or "(unnamed)"
            for start, end in zip(starts, starts[1:]):
                yield name, points[start:end]
        index += 1


def build(source_dir, output_dir):
    paths, feature_names, landmarks = [], {}, {}
    for filename, layer, url, checksum in SOURCES:
        source = source_dir/filename
        if hashlib.sha256(source.read_bytes()).hexdigest() != checksum:
            raise ValueError(f"Source checksum mismatch: {source}")
        names = set()
        for name, points in read_shapes(source):
            clipped = clip_path(points)
            if clipped:
                names.add(name)
                paths.extend((layer, path) for path in clipped)
                if name in ("Cayuga Lake", "Seneca Lake", "Lake Ontario") and filename == "lakes.zip":
                    x, y = min((point for path in clipped for point in path), key=lambda p: math.hypot(*p))
                    landmarks[name] = {"x_mi": x, "y_mi": y}
        feature_names[filename] = sorted(names)
    paths.sort(key=lambda item: item[0])
    lines = ["/* Generated by tools/generate_map_assets.py. See map_assets/README.md. */",
             "#ifndef ADSB_BASEMAP_DATA_H", "#define ADSB_BASEMAP_DATA_H", "#include <stdint.h>",
             f"#define BASEMAP_ORIGIN_LAT {LATITUDE}", f"#define BASEMAP_ORIGIN_LON {LONGITUDE}",
             f"#define BASEMAP_HALF_WIDTH_MI {HALF_WIDTH_MI}",
             f"#define BASEMAP_UNITS_PER_MI {UNITS_PER_MILE}",
             "typedef struct { int16_t x, y; } basemap_point_t;",
             "typedef struct { uint32_t offset; uint16_t count; int16_t min_x, min_y, max_x, max_y; uint16_t layer; } basemap_path_t;",
             "typedef struct { const basemap_point_t *points; const basemap_path_t *paths; unsigned count; double tolerance; } basemap_lod_t;"]
    counts = []
    for level, tolerance in enumerate(TOLERANCES):
        points, features = [], []
        for layer, path in paths:
            compact = []
            for x, y in simplify(path, tolerance):
                p = tuple(max(-32000, min(32000, round(value*UNITS_PER_MILE))) for value in (x, y))
                if not compact or compact[-1] != p:
                    compact.append(p)
            if len(compact) < 2:
                continue
            if len(compact) > 65535:
                raise ValueError("Map path exceeds uint16_t capacity")
            xs, ys = zip(*compact)
            features.append((len(points), len(compact), min(xs), min(ys), max(xs), max(ys), layer))
            points.extend(compact)
        lines.append(f"static const basemap_point_t basemap_points_{level}[] = {{")
        lines.extend(f"    {{{x}, {y}}}," for x, y in points)
        lines.append("};")
        lines.append(f"static const basemap_path_t basemap_paths_{level}[] = {{")
        lines.extend("    {"+", ".join(map(str, feature))+"}," for feature in features)
        lines.append("};")
        counts.append({"tolerance_mi": tolerance, "vertices": len(points), "paths": len(features)})
    lines.append("static const basemap_lod_t basemap_lods[] = {")
    lines.extend(f"    {{basemap_points_{i}, basemap_paths_{i}, {count['paths']}u, {count['tolerance_mi']}}},"
                 for i, count in enumerate(counts))
    lines.extend(["};", "#define BASEMAP_LOD_COUNT (sizeof(basemap_lods)/sizeof(basemap_lods[0]))", "#endif", ""])
    header = "\n".join(lines)
    manifest = {"origin": {"latitude": LATITUDE, "longitude": LONGITUDE},
                "half_width_mi": HALF_WIDTH_MI, "units_per_mile": UNITS_PER_MILE,
                "projection": "spherical azimuthal equidistant, radius 3958.76 statute mi",
                "sources": [{"file": f, "url": u, "sha256": s, "features": feature_names[f]}
                            for f, _, u, s in SOURCES], "levels": counts,
                "landmarks": landmarks, "header_sha256": hashlib.sha256(header.encode()).hexdigest()}
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir/"basemap_data.h").write_text(header)
    (output_dir/"manifest.json").write_text(json.dumps(manifest, indent=2)+"\n")
    print(json.dumps(counts, indent=2))


def main():
    firmware = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-dir", type=Path, default=firmware.parents[2]/"build/map-sources")
    parser.add_argument("--output-dir", type=Path, default=firmware/"map_assets")
    parser.add_argument("--download", action="store_true", help="download missing pinned source files")
    args = parser.parse_args()
    if args.download:
        args.source_dir.mkdir(parents=True, exist_ok=True)
        for filename, _, url, _ in SOURCES:
            path = args.source_dir/filename
            if not path.exists():
                with urlopen(url, timeout=60) as response:
                    path.write_bytes(response.read())
    build(args.source_dir, args.output_dir)


if __name__ == "__main__":
    main()
