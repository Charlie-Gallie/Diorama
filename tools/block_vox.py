"""Takes the drawings of a block to MagicaVoxel and back.

    python tools/block_vox.py out grass drawings    writes drawings/grass_0.vox, grass_1.vox and so on
    python tools/block_vox.py in grass drawings     puts them back into grass.block

Only the colors the block already has can be painted with, since a drawing says which material a voxel is
made of. They are the first ones of the palette. A new color has to be added to the block's file first.
Another drawing can be added by saving it under the next number.
"""

import os
import re
import struct
import sys
import tomllib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from voxfile import Palette, write_vox

BLOCK = 10
AIR = "."
ASSETS = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "game", "base", "assets"))

# From the line that opens the list of drawings to the bracket that closes it
DRAWINGS = re.compile(r"^all = \[\n.*?^\]$", re.MULTILINE | re.DOTALL)


def read_text(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


def shade(colors, step, count):
    """The color of one shade out of count, blended between the two it falls between"""
    last = max(count - 1, 1)
    place = step * (len(colors) - 1)
    first = min(place // last, len(colors) - 1)
    after = min(first + 1, len(colors) - 1)
    part = place % last / last

    return tuple(round(colors[first][i] + (colors[after][i] - colors[first][i]) * part) for i in range(3))


def read_shades(block):
    """Every letter of a block with its color, in the order they are listed"""
    shades = []

    for part in block["parts"].values():
        colors = part.get("colors")

        if colors is None:
            package, _, name = part["material"].rpartition(":")
            folder = os.path.join(ASSETS, "..", "..", package or "base", "assets", "materials")
            colors = tomllib.loads(read_text(os.path.join(folder, name + ".material")))["colors"]

        colors = [tuple(bytes.fromhex(color[1:])) for color in colors]
        shades += [(letter, shade(colors, step, len(part["shades"]))) for step, letter in enumerate(part["shades"])]

    return shades


def read_drawing(text):
    """A drawing's letters as a dictionary from x, y and z"""
    rows = [row.split() for row in text.strip().split("\n")]

    return {(x, y, z): rows[z][y][x] for z in range(BLOCK) for y in range(BLOCK) for x in range(BLOCK)}


def format_drawings(drawings):
    """The list of drawings as it is written in a block's file"""
    width = BLOCK * (BLOCK + 1) - 1
    lines = ["all = [", "# bottom" + "top".rjust(width - len("# bottom"))]

    for drawing in drawings:
        lines.append("'''")
        lines += [" ".join("".join(drawing[x, y, z] for x in range(BLOCK)) for y in range(BLOCK)) for z in range(BLOCK)]
        lines.append("''',")

    return "\n".join(lines + ["]"])


def read_vox(path):
    """The size, voxels and colors of the first model in a .vox file"""
    with open(path, "rb") as handle:
        data = handle.read()

    size, voxels, colors = None, None, None
    at = 20

    while at + 12 <= len(data):
        name = data[at:at + 4]
        content, _ = struct.unpack_from("<ii", data, at + 4)
        body = data[at + 12:at + 12 + content]
        at += 12 + content

        if name == b"SIZE" and size is None:
            size = struct.unpack("<iii", body)
        elif name == b"XYZI" and voxels is None:
            voxels = list(struct.iter_unpack("<BBBB", body[4:]))
        elif name == b"RGBA":
            colors = list(struct.iter_unpack("<BBBB", body))

    if size is None or voxels is None or colors is None:
        sys.exit(f"{path} is not a .vox file with a model and a palette")

    return size, voxels, colors


def write_out(block, name, folder):
    shades = read_shades(block)
    numbers = {letter: number for number, (letter, _) in enumerate(shades, 1)}
    palette = Palette()

    for number, (_, color) in enumerate(shades, 1):
        palette.set(number, color)

    for index, text in enumerate(block["drawings"]["all"]):
        # MagicaVoxel has z up, and y is flipped so that nothing ends up mirrored
        voxels = [
            (x, BLOCK - 1 - z, y, numbers[letter])
            for (x, y, z), letter in read_drawing(text).items() if letter != AIR
        ]
        write_vox(os.path.join(folder, f"{name}_{index}.vox"), (BLOCK, BLOCK, BLOCK), voxels, palette)


def read_in(block, name, folder):
    shades = read_shades(block)
    letters = {color: letter for letter, color in reversed(shades)}
    drawings = []

    while os.path.exists(path := os.path.join(folder, f"{name}_{len(drawings)}.vox")):
        size, voxels, colors = read_vox(path)
        drawing = {(x, y, z): AIR for x in range(BLOCK) for y in range(BLOCK) for z in range(BLOCK)}

        if size != (BLOCK, BLOCK, BLOCK):
            sys.exit(f"{path} is {size[0]} x {size[1]} x {size[2]} voxels, and a block is {BLOCK} each way")

        for x, y, z, number in voxels:
            color = colors[number - 1][:3]

            # By number first, as two shades can have the same color. MagicaVoxel can also reorder a palette
            if number <= len(shades) and shades[number - 1][1] == color:
                letter = shades[number - 1][0]
            elif color in letters:
                letter = letters[color]
            else:
                sys.exit(f"{path} uses the color #{bytes(color).hex()}, which {name}.block does not have")

            drawing[x, z, BLOCK - 1 - y] = letter

        drawings.append(drawing)

    if not drawings:
        sys.exit(f"There is no {name}_0.vox in {folder}")

    return drawings


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in ("out", "in"):
        sys.exit(__doc__)

    direction, name, folder = sys.argv[1:]
    path = os.path.join(ASSETS, "blocks", name + ".block")
    text = read_text(path)
    block = tomllib.loads(text)

    if direction == "out":
        write_out(block, name, folder)
        return

    if not DRAWINGS.search(text):
        sys.exit(f"{path} has no list of drawings that starts with a line of \"all = [\" and ends with one of \"]\"")

    drawings = format_drawings(read_in(block, name, folder))

    with open(path, "w", encoding="utf-8") as handle:
        handle.write(DRAWINGS.sub(lambda _: drawings, text, count=1))

    print(f"Updated {name}.block")


if __name__ == "__main__":
    main()
