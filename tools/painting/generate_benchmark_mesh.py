"""Generate a closed mechanical or organic OBJ for repeatable painting benchmarks."""

import argparse
import math
from pathlib import Path


def write_mesh(stream, kind, target):
    # Two cap fans and two triangles per quad give exactly 2 * sides * rings.
    sides = max(3, round(math.sqrt(target)))
    rings = max(2, round(target / (2 * sides)))
    angles = [2 * math.pi * j / sides for j in range(sides)]
    directions = [(math.cos(a), math.sin(a)) for a in angles]

    stream.write(f"# OrcaSlicer {kind} painting fixture; units mm\n")
    stream.write("v 0 0 0\n")
    for row in range(rings):
        if kind == "mechanical":
            t = row / (rings - 1)
            # A turned part with a recessed waist, two flanges and flat caps.
            radius = 16 + 6 * max(0, 1 - 9 * min(abs(t - 0.18), abs(t - 0.82)))
            z = 64 * t
        else:
            latitude = math.pi * (row + 1) / (rings + 1)
            radius = 21 * math.sin(latitude)
            z = 32 * (1 - math.cos(latitude))
        for angle, (cos_a, sin_a) in zip(angles, directions):
            r = radius
            if kind == "organic":
                # A continuous sculpt-like surface with asymmetric lobes and fine ridges.
                r *= 1 + 0.16 * math.sin(3 * angle + 2 * latitude) + 0.05 * math.cos(13 * angle - 5 * latitude)
            stream.write(f"v {r * cos_a:.7f} {r * sin_a:.7f} {z:.7f}\n")
    top = 2 + rings * sides
    stream.write("v 0 0 64\n")

    for column in range(sides):
        here = 2 + column
        nxt = 2 + (column + 1) % sides
        stream.write(f"f 1 {nxt} {here}\n")
        for row in range(rings - 1):
            up, up_next = here + sides, nxt + sides
            stream.write(f"f {here} {nxt} {up}\nf {nxt} {up_next} {up}\n")
            here, nxt = up, up_next
        stream.write(f"f {here} {nxt} {top}\n")
    return top, 2 * rings * sides


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=["mechanical", "organic"])
    parser.add_argument("target_faces", type=int, help="approximate triangle count")
    parser.add_argument("output", type=Path, help="new .obj file")
    args = parser.parse_args()
    if args.target_faces < 12 or args.output.suffix.lower() != ".obj":
        parser.error("supply at least 12 faces and a .obj output path")
    with args.output.open("x", encoding="ascii", newline="\n") as stream:
        try:
            vertices, faces = write_mesh(stream, args.kind, args.target_faces)
        except BaseException:
            stream.close()
            args.output.unlink()
            raise
    print(f"{args.output}  {vertices} vertices  {faces} triangles")


if __name__ == "__main__":
    main()
