"""Generates assets/models/test/chunk_16m.vox.

The outline of one 16 m terrain chunk, to judge the chunk size against the scene by eye. Its
twelve edges are marked every 0.5 m in two alternating tones, so each mark is one terrain block
and an edge is 32 of them.

At the world's 40 voxels per metre a 16 m cube is 640 voxels on a side, over the 256 a .vox
axis allows, so this is built at 10 voxels per metre instead. Only the size matters here.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from voxfile import Palette, output_directory, write_vox

OUT = output_directory()

VOXELS_PER_METRE = 10
CHUNK_METRES = 16
BLOCK_METRES = 0.5

# Two voxels, so 20 cm, which stays visible from across the scene
EDGE = 2

SIZE = VOXELS_PER_METRE * CHUNK_METRES
BLOCK = int(VOXELS_PER_METRE * BLOCK_METRES)

PALETTE = Palette()

LIGHT = 1
DARK = 2

PALETTE.set(LIGHT, (255, 196, 40))
PALETTE.set(DARK, (40, 40, 48))


def on_edge(a, b):
    """Whether a voxel is inside the edge band on two axes, which puts it on one of the edges"""
    near = lambda v: v < EDGE or v >= SIZE - EDGE

    return near(a) and near(b)


voxels = []

for z in range(SIZE):
    for y in range(SIZE):
        for x in range(SIZE):
            if on_edge(y, z):
                along = x
            elif on_edge(x, z):
                along = y
            elif on_edge(x, y):
                along = z
            else:
                continue

            voxels.append((x, y, z, LIGHT if (along // BLOCK) % 2 == 0 else DARK))

path = os.path.join(OUT, "chunk_16m.vox")

write_vox(path, (SIZE, SIZE, SIZE), voxels, PALETTE)

print("%s  %d^3  %d voxels" % (path, SIZE, len(voxels)))
