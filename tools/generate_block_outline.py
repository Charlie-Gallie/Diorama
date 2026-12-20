"""Generates game/base/assets/entities/block_outline.vox, the frame drawn around the block under the cursor.

One block is 10 voxels at the world density. The frame is 12 across, so it stands one voxel clear of
every face rather than sinking into the block, and its edges are two voxels thick so they still read
at gameplay framing, where a voxel is about a pixel.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from voxfile import Palette, output_directory, write_vox

SIZE = 12
THICKNESS = 2

PALETTE = Palette()
PALETTE.set(1, (245, 245, 240))


def on_edge(x, y, z):
    """True where at least two of the coordinates are in the band along a face, which is an edge"""
    bands = sum(1 for v in (x, y, z) if v < THICKNESS or v >= SIZE - THICKNESS)
    return bands >= 2


def main():
    voxels = [
        (x, y, z, 1)
        for z in range(SIZE)
        for y in range(SIZE)
        for x in range(SIZE)
        if on_edge(x, y, z)
    ]

    write_vox(os.path.join(output_directory(), "block_outline.vox"), (SIZE, SIZE, SIZE), voxels, PALETTE)


if __name__ == "__main__":
    main()
