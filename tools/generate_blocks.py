"""Generates the block patterns in game/base/assets/blocks, four variants of each block type.

A block is 0.25 m, filled with voxel content at the world density of 40 per metre, so a pattern is
10 voxels across. Each is rasterised once per type and variant and shared by every block of that
type, and the engine picks a variant and a quarter turn per block from a hash of its position.

Terrain blocks (grass, dirt, rock) are solid cubes with their detail in colour only. A block is
what a player reads the ground by, a layer at a time, so its outline has to be exactly the cube.
Carving into a 10 voxel block also cuts a groove along every seam, which draws the grid. Blocks that
are built rather than grown (stone, path, wood, leaf) keep a voxel of relief, since that is part of
what they are.

Detail is carried by shape and by rules, never by random colour. A voxel with a random tone is
grain at a camera where one voxel is about one pixel; a voxel that is part of a blade, a cobble
or a course of stone is read as that thing instead. So every material here has real geometry at
voxel scale, and its colour is a function of that geometry - height up a blade, which stone of
the wall it belongs to - rather than a hash thrown at each voxel.

Anything that has to line up across blocks has to survive a quarter turn about the vertical,
since that is how a block picks its orientation. Horizontal courses do; vertical joints do not,
which is why they are staggered and read as masonry rather than as a mistake.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from voxfile import Palette, write_vox

DENSITY = 40          # voxels per metre
BLOCK = 10            # voxels per block, so blocks are 0.25 m

PALETTE = Palette()

GRASS, GRASS_DRY, DIRT, STONE, PATH, WOOD, LEAF = 8, 16, 24, 32, 40, 48, 56
RAMP = 8

# Narrow ranges on purpose. The ramps exist to shade a shape, not to decorate a flat surface,
# so a wide spread would be read as noise however carefully it was placed.
#
# Grass is the exception and has two, because it is the one material here carrying its detail in
# colour rather than in relief. Lush and dry are close enough to read as the same ground and far
# enough apart to read as patches of it, and a block picks between them by its variant
PALETTE.ramp(GRASS, RAMP, (62, 96, 48), (108, 146, 74))
PALETTE.ramp(GRASS_DRY, RAMP, (88, 100, 54), (134, 144, 80))
PALETTE.ramp(DIRT, RAMP, (98, 78, 58), (128, 104, 78))
PALETTE.ramp(STONE, RAMP, (108, 108, 114), (152, 152, 158))
PALETTE.ramp(PATH, RAMP, (128, 120, 106), (172, 164, 148))
PALETTE.ramp(WOOD, RAMP, (76, 56, 40), (106, 82, 58))
PALETTE.ramp(LEAF, RAMP, (42, 76, 40), (88, 128, 62))

AIR = 0
B_GRASS, B_DIRT, B_STONE, B_PATH, B_WOOD, B_LEAF, B_ROCK = 1, 2, 3, 4, 5, 6, 7

RAMP_BASE = {
    B_GRASS: GRASS,
    B_DIRT: DIRT,
    B_STONE: STONE,
    B_PATH: PATH,
    B_WOOD: WOOD,
    B_LEAF: LEAF,
    B_ROCK: STONE,
}


def mix(a, b, c, salt):
    """A cheap integer hash, deterministic so regeneration is byte identical"""
    h = (a * 73856093) ^ (b * 19349663) ^ (c * 83492791) ^ (salt * 2654435761)
    h &= 0xFFFFFFFF
    h ^= h >> 13
    h = (h * 1274126177) & 0xFFFFFFFF

    return h ^ (h >> 16)


def face_depth(lx, ly, lz):
    """How far a voxel is from the nearest face of its block"""
    return min(lx, BLOCK - 1 - lx, ly, BLOCK - 1 - ly, lz, BLOCK - 1 - lz)


def dirt_at(lx, ly, lz, variant):
    """Earth in small clods of colour, two voxels across so they read as clods rather than grain"""
    clod = mix(lx // 2, ly // 2, lz // 2 + variant * 7, 31)

    return DIRT + 1 + clod % (RAMP - 2)


# Voxels of turf on top of a grass block, and how far it hangs down a side face in places
TURF = 2
FRINGE = 2


def grass_at(lx, ly, lz, variant):
    """Earth with a skin of turf over the top and a ragged fringe of it down the sides.

    The fringe is what makes a step read as grass over earth rather than as a green box, and it is
    ragged so the line where it ends does not rule a straight edge along every block
    """
    top = BLOCK - TURF

    if ly < top - FRINGE:
        return dirt_at(lx, ly, lz, variant)

    if ly < top:
        # Only on the outside, and only where this column's fringe reaches down far enough
        if min(lx, BLOCK - 1 - lx, lz, BLOCK - 1 - lz) > 0:
            return dirt_at(lx, ly, lz, variant)

        reach = 1 + mix(lx, lz, variant, 19) % (FRINGE + 1)

        if top - ly > reach:
            return dirt_at(lx, ly, lz, variant)

        return GRASS + 1 + mix(lx, ly, lz + variant, 23) % 3

    # Two voxel tufts of colour, the odd one dry
    tuft = mix(lx // 2, lz // 2, variant, 11)
    base = GRASS_DRY if tuft % 7 == 0 else GRASS
    tone = 3 + (tuft >> 5) % 4

    if ly == top:
        tone -= 2

    return base + tone


def stone_at(lx, ly, lz, variant):
    """Masonry: courses of stone with the mortar set back a voxel.

    Course height is fixed rather than varied, so courses line up across blocks - a quarter turn
    about the vertical leaves the height alone. The vertical joints are staggered per course.
    """
    COURSE = 5

    course = ly // COURSE
    offset = (course % 2) * 2
    joint = ly % COURSE == 0 or (lx + offset) % COURSE == 0 or (lz + offset) % COURSE == 0

    if joint:
        return AIR if face_depth(lx, ly, lz) < 1 else STONE

    stone = mix((lx + offset) // COURSE, course, (lz + offset) // COURSE + variant, 53)

    return STONE + 2 + (stone >> 5) % (RAMP - 2)


def rock_at(lx, ly, lz, variant):
    """Natural stone in lumps of colour, with the odd darker vein"""
    lump = mix(lx // 2, ly // 2, lz // 2 + variant * 5, 83)
    vein = mix(lx // 3, ly, lz // 3 + variant, 89) % 11 == 0

    return STONE + (0 if vein else 1 + (lump >> 5) % (RAMP - 1))


def path_at(lx, ly, lz, variant):
    """Cobbles bedded in earth, with the gaps between them a voxel down"""
    if ly < BLOCK - 2:
        return dirt_at(lx, ly, lz, variant)

    if lx % 5 == 0 or lz % 5 == 0:
        return AIR if ly == BLOCK - 1 else dirt_at(lx, ly, lz, variant)

    cobble = mix(lx // 5, lz // 5, variant, 41)

    return PATH + 1 + (cobble >> 5) % (RAMP - 1)


def leaf_at(lx, ly, lz, variant):
    """Clumps of foliage with light coming through the gaps between them"""
    cluster = mix(lx // 2, ly // 2, lz // 2 + variant, 61)

    if cluster % 5 == 0 and face_depth(lx, ly, lz) < 2:
        return AIR

    return LEAF + (cluster >> 5) % RAMP


def wood_at(lx, ly, lz, variant):
    """Bark ridged up the trunk, with the grooves cut rather than painted"""
    ridge = mix(lx, lz, variant, 71)

    if face_depth(lx, ly, lz) < ridge % 2:
        return AIR

    return WOOD + ridge % RAMP


def content(blockType, lx, ly, lz, variant):
    """The material at one voxel inside a block, in the block's own local space"""
    if blockType == B_GRASS:
        return grass_at(lx, ly, lz, variant)

    if blockType == B_PATH:
        return path_at(lx, ly, lz, variant)

    if blockType == B_STONE:
        return stone_at(lx, ly, lz, variant)

    if blockType == B_ROCK:
        return rock_at(lx, ly, lz, variant)

    if blockType == B_LEAF:
        return leaf_at(lx, ly, lz, variant)

    if blockType == B_WOOD:
        return wood_at(lx, ly, lz, variant)

    return dirt_at(lx, ly, lz, variant)

def patterns():
    """Every block type and variant rasterised once, as lists of non-air voxels.

    This is the shape the real thing takes too - block content is generated once per type and
    shared by every block using it, which is the whole reason terrain is cheap.
    """
    built = {}

    for blockType in RAMP_BASE:
        for variant in range(4):
            filled = []

            for ly in range(BLOCK):
                for lz in range(BLOCK):
                    for lx in range(BLOCK):
                        material = content(blockType, lx, ly, lz, variant)

                        if material != AIR:
                            filled.append((lx, ly, lz, material))

            built[(blockType, variant)] = filled

    return built


# The file name each block type's patterns are written under, one file per variant
BLOCK_NAMES = {
    B_GRASS: "grass",
    B_DIRT: "dirt",
    B_STONE: "stone",
    B_PATH: "path",
    B_WOOD: "wood",
    B_LEAF: "leaf",
    B_ROCK: "rock",
}


def write_block_patterns(library):
    """Every pattern as a .vox of its own, which is how the real terrain gets its block content.

    The engine picks a variant per block from a hash of its position and turns it a quarter at a
    time, so the files hold each variant once and unturned
    """
    folder = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "game", "base", "assets", "blocks"))

    for (blockType, variant), filled in sorted(library.items()):
        # A .vox file is Z up, so the block's height goes third
        voxels = [(x, z, y, m) for x, y, z, m in filled]

        write_vox(os.path.join(folder, "%s_%d.vox" % (BLOCK_NAMES[blockType], variant)), (BLOCK, BLOCK, BLOCK), voxels, PALETTE)


def main():
    write_block_patterns(patterns())

    print("%d block types, %d variants each, %d voxels across at %d per metre"
          % (len(RAMP_BASE), 4, BLOCK, DENSITY))


if __name__ == "__main__":
    main()
