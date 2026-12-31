"""Generates the block patterns in game/base/assets/blocks, up to four variants of each block type.

A block is 0.25 m, filled with voxel content at the world density of 40 per metre, so a pattern is
10 voxels across. Each is rasterised once per type and variant and shared by every block of that
type, and the engine picks a variant and a quarter turn per block from a hash of its position.

Terrain blocks (grass, dirt, gravel, rock) are solid cubes with their detail in colour only. A block is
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

Some building blocks have a front: roofs, awnings, shutters, windows, shelves and fences. Whoever
places one chooses its turn. Unturned, a slope rises towards +z, a corner rises towards +x and +z, and
anything that stands against a wall stands against the one at +z.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from voxfile import Palette, write_vox

DENSITY = 40          # voxels per metre
BLOCK = 10            # voxels per block, so blocks are 0.25 m

PALETTE = Palette()

RAMP = 8

# Narrow ranges on purpose. The ramps exist to shade a shape, not to decorate a flat surface,
# so a wide spread would be read as noise however carefully it was placed. The ground is what fills the
# screen, so its materials stay close enough to read as patches of one landscape
RAMPS = {
    "grass": ((62, 96, 48), (108, 146, 74)),
    "grass_dry": ((88, 102, 52), (138, 148, 80)),
    "grass_lush": ((50, 88, 46), (92, 136, 68)),
    "moss": ((58, 84, 40), (102, 124, 56)),
    "dirt": ((98, 78, 58), (128, 104, 78)),
    "stone": ((108, 108, 114), (152, 152, 158)),
    "stone_pale": ((150, 140, 120), (196, 186, 162)),
    "stone_dark": ((66, 68, 78), (102, 104, 114)),
    "path": ((128, 120, 106), (172, 164, 148)),
    "wood": ((76, 56, 40), (106, 82, 58)),
    "leaf": ((42, 76, 40), (88, 128, 62)),
    "brick": ((138, 66, 50), (178, 98, 74)),
    "plaster": ((214, 204, 182), (236, 228, 208)),
    "plaster_warm": ((206, 164, 106), (228, 190, 134)),
    "plaster_cool": ((146, 166, 170), (176, 194, 194)),
    "timber": ((58, 42, 32), (84, 62, 46)),
    "planks": ((140, 102, 66), (178, 136, 92)),
    "tile": ((150, 70, 46), (194, 104, 68)),
    "slate": ((66, 76, 92), (102, 114, 130)),
    "thatch": ((158, 126, 70), (206, 172, 104)),
    "red": ((138, 40, 38), (182, 66, 56)),
    "green": ((44, 88, 66), (72, 122, 92)),
    "blue": ((48, 78, 118), (78, 114, 156)),
    "cream": ((206, 198, 176), (238, 230, 210)),
    "glass": ((84, 122, 146), (166, 202, 216)),
    "lamp": ((240, 176, 80), (255, 232, 160)),
}

BASE = {}

for number, (ramp, (dark, light)) in enumerate(RAMPS.items()):
    BASE[ramp] = 8 + number * RAMP
    PALETTE.ramp(BASE[ramp], RAMP, dark, light)

# Blooms, which are the one place a single voxel of its own colour is the shape
BLOOMS = 8 + len(RAMPS) * RAMP

for number, colour in enumerate([(236, 226, 214), (232, 190, 74), (206, 92, 108), (150, 110, 186)]):
    PALETTE.set(BLOOMS + number, colour)

GRASS, DIRT, STONE, PATH, WOOD, LEAF = (BASE[name] for name in ("grass", "dirt", "stone", "path", "wood", "leaf"))

AIR = 0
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


def grass_at(lx, ly, lz, variant, skin="grass", patch="grass_dry", blooms=0):
    """Earth with a skin of turf over the top and a ragged fringe of it down the sides.

    The fringe is what makes a step read as grass over earth rather than as a green box, and it is
    ragged so the line where it ends does not rule a straight edge along every block. The skin is the
    ramp most of the turf takes and the patch the one the odd tuft does. blooms is how many flowers show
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

        return BASE[skin] + 1 + mix(lx, ly, lz + variant, 23) % 3

    for bloom in range(blooms if ly == BLOCK - 1 else 0):
        spot = mix(variant, bloom, 0, 97)

        if (lx, lz) == (1 + spot % 8, 1 + (spot >> 8) % 8):
            return BLOOMS + (spot >> 16) % 4

    # Two voxel tufts of colour, the odd one from the patch
    tuft = mix(lx // 2, lz // 2, variant, 11)
    base = BASE[patch if tuft % 7 == 0 else skin]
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


def rock_at(lx, ly, lz, variant, ramp="stone", moss=False):
    """Natural stone in lumps of colour, with the odd darker vein, and moss grown over the top"""
    if moss and ly >= BLOCK - 3 + mix(lx // 2, lz // 2, variant, 87) % 5:
        return BASE["moss"] + 1 + mix(lx // 2, ly, lz // 2 + variant, 91) % (RAMP - 2)

    lump = mix(lx // 2, ly // 2, lz // 2 + variant * 5, 83)
    vein = mix(lx // 3, ly, lz // 3 + variant, 89) % 11 == 0

    return BASE[ramp] + (0 if vein else 1 + (lump >> 5) % (RAMP - 1))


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


def gravel_at(lx, ly, lz, variant):
    """Small stones of two kinds pressed into earth"""
    stone = mix((lx + (lz // 2) % 2) // 2, ly // 2, lz // 2 + variant * 5, 101)

    if stone % 5 == 0:
        return DIRT + 1 + (stone >> 5) % 4

    return (PATH if stone % 3 == 0 else STONE) + (stone >> 5) % (RAMP - 1)


def brick_at(lx, ly, lz, variant):
    """Bricks half a block long in two courses, each course set half a brick along from the last"""
    course = ly // 5
    offset = 2 if course % 2 else 0

    if ly % 5 == 0 or (lx + offset) % 5 == 0 and (lz + offset) % 5 == 0:
        return PATH + 2

    # A face shows the joints that run across it, which are the ones along its own length
    onX = lx in (0, BLOCK - 1)
    along = lz if onX else lx

    if (along + offset) % 5 == 0:
        return PATH + 2

    return BASE["brick"] + mix((lx + offset) // 5, course + variant * 3, (lz + offset) // 5, 103) % RAMP


def plaster_at(lx, ly, lz, variant, ramp):
    """Nearly flat, with the faint broad mottling a trowel leaves"""
    return BASE[ramp] + 4 + mix(lx // 5, ly // 5, lz // 5 + variant * 3, 107) % 3


def timber_at(lx, ly, lz, variant):
    """Dark sawn wood, grained along its length whichever way it runs"""
    return BASE["timber"] + 1 + mix(lx // 2, 0, lz // 2 + variant, 109) % (RAMP - 2)


def planks_at(lx, ly, lz, variant):
    """Boards running along x, two to a block, with a dark line between them"""
    if lz % 5 == 0:
        return BASE["planks"]

    return BASE["planks"] + 2 + mix(lz // 5, variant, ly // 5, 113) % 5


def roof_colour(ramp, along, up, variant):
    """One tone per tile, each course set half a tile along, or streaks of straw for thatch"""
    if ramp == "thatch":
        return BASE[ramp] + mix(along, up // 4, variant, 127) % RAMP

    course = up // 5
    shifted = along + (2 if course % 2 else 0)

    if shifted % 5 == 0:
        return BASE[ramp]

    return BASE[ramp] + 2 + mix(shifted // 5, course, variant, 131) % (RAMP - 2)


def roof_at(lx, ly, lz, variant, ramp, corner=False):
    """A slope of overlapping courses. A corner is where two slopes meet, so it is the lower of both"""
    up, along = (lx, lz) if corner and lx < lz else (lz, lx)

    # The bottom edge of each course lies over the one below, so it stands a voxel proud
    if ly > up + (1 if up % 5 == 0 else 0):
        return AIR

    return roof_colour(ramp, along, up, variant)


def awning_at(lx, ly, lz, variant, ramp):
    """A sheet of cloth sloping down from the wall"""
    if abs(ly - lz) > 1:
        return AIR

    return BASE[ramp] + 3 + (lx // 5) % 2


def window_at(lx, ly, lz, variant):
    """A pane in a painted frame, set into the middle of the wall"""
    if not 3 <= lz <= 6:
        return AIR

    if lx in (0, BLOCK - 1) or ly in (0, BLOCK - 1):
        return BASE["cream"] + 4

    if lz not in (4, 5):
        return AIR

    # A band of sky lying across the glass
    return BASE["glass"] + (5 if (lx + ly + variant * 3) % 9 < 3 else 2)


def shutter_at(lx, ly, lz, variant, ramp):
    """Slats, against the wall"""
    if lz < BLOCK - 2:
        return AIR

    if lz == BLOCK - 2 and ly % 3 == 0:
        return AIR

    return BASE[ramp] + (2 if ly % 3 == 0 else 5)


def flowers_at(lx, ly, lz, variant):
    """Clumps of leaf of uneven height, with blooms on the taller ones"""
    clump = mix(lx // 2, 0, lz // 2 + variant * 3, 137)
    height = 3 + clump % 5

    if ly > height:
        return AIR

    if ly >= height - 1 and (clump >> 6) % 2 == 0:
        return BLOOMS + (clump >> 8) % 4

    return LEAF + 1 + (clump >> 11) % (RAMP - 2)


def crate_at(lx, ly, lz, variant):
    """Boards set back a voxel inside a frame"""
    edges = sum(1 for value in (lx, ly, lz) if value in (0, 1, BLOCK - 2, BLOCK - 1))

    if edges >= 2:
        return BASE["planks"] + 1

    if face_depth(lx, ly, lz) < 1:
        return AIR

    return BASE["planks"] + 4 + (ly // 3) % 3


def lantern_at(lx, ly, lz, variant):
    """A lit box in a dark frame, hanging from the block above"""
    fromMiddle = max(abs(2 * lx - 9), abs(2 * lz - 9))

    if ly >= 8:
        return BASE["timber"] if fromMiddle <= 1 else AIR

    if ly < 1 or fromMiddle > 5:
        return AIR

    if ly in (1, 7) or (abs(2 * lx - 9) == 5 and abs(2 * lz - 9) == 5):
        return BASE["timber"]

    return BASE["lamp"] + 5


def shelf_at(lx, ly, lz, variant):
    """A board with jars and boxes along it, against the wall"""
    if lz < 4:
        return AIR

    if ly < 1 or lz == BLOCK - 1:
        return BASE["planks"] + 2

    item = mix(lx // 3, variant, 0, 139)

    if lx % 3 == 2 or lx == BLOCK - 1 or ly > 3 + item % 4 or lz < 5:
        return AIR

    return BASE[("red", "green", "blue", "cream", "thatch")[(item >> 5) % 5]] + 4


def fence_at(lx, ly, lz, variant):
    """Uprights with a rail through them, running along x"""
    if lz == 5 and ly in (6, 7):
        return BASE["planks"] + 3

    if lz == 4 and lx % 5 in (1, 2):
        return BASE["planks"] + 5

    return AIR


def rug_at(lx, ly, lz, variant):
    """Woven cloth with a pale line through it"""
    return BASE["cream"] + 3 if (lx + lz) % 10 == 0 else BASE["red"] + 3 + (lx // 2 + lz // 2) % 2


# Every block type: its content, and how many variants are written. Each needs a line with the same count in
# game/base/data/blocks.toml, which is what the game reads. A type whose look is all shape needs only one
BLOCKS = {
    "grass": (grass_at, 4),
    "grass_lush": (lambda *at: grass_at(*at, skin="grass_lush", patch="grass"), 4),
    "grass_dry": (lambda *at: grass_at(*at, skin="grass_dry", patch="grass"), 4),
    "grass_moss": (lambda *at: grass_at(*at, skin="moss", patch="grass_lush"), 4),
    "grass_flowers": (lambda *at: grass_at(*at, blooms=3), 4),
    "dirt": (dirt_at, 4),
    "gravel": (gravel_at, 4),
    "rock": (rock_at, 4),
    "rock_pale": (lambda *at: rock_at(*at, ramp="stone_pale"), 4),
    "rock_dark": (lambda *at: rock_at(*at, ramp="stone_dark"), 4),
    "rock_moss": (lambda *at: rock_at(*at, moss=True), 4),
    "stone": (stone_at, 4),
    "path": (path_at, 4),
    "wood": (wood_at, 4),
    "leaf": (leaf_at, 4),
    "brick": (brick_at, 4),
    "plaster": (lambda *at: plaster_at(*at, "plaster"), 4),
    "plaster_warm": (lambda *at: plaster_at(*at, "plaster_warm"), 4),
    "plaster_cool": (lambda *at: plaster_at(*at, "plaster_cool"), 4),
    "timber": (timber_at, 4),
    "planks": (planks_at, 4),
    "tile_slope": (lambda *at: roof_at(*at, "tile"), 4),
    "tile_corner": (lambda *at: roof_at(*at, "tile", corner=True), 1),
    "slate_slope": (lambda *at: roof_at(*at, "slate"), 4),
    "slate_corner": (lambda *at: roof_at(*at, "slate", corner=True), 1),
    "thatch_slope": (lambda *at: roof_at(*at, "thatch"), 4),
    "thatch_corner": (lambda *at: roof_at(*at, "thatch", corner=True), 1),
    "awning_red": (lambda *at: awning_at(*at, "red"), 1),
    "awning_green": (lambda *at: awning_at(*at, "green"), 1),
    "awning_blue": (lambda *at: awning_at(*at, "blue"), 1),
    "awning_cream": (lambda *at: awning_at(*at, "cream"), 1),
    "shutter_red": (lambda *at: shutter_at(*at, "red"), 1),
    "shutter_green": (lambda *at: shutter_at(*at, "green"), 1),
    "shutter_blue": (lambda *at: shutter_at(*at, "blue"), 1),
    "window": (window_at, 1),
    "flowers": (flowers_at, 4),
    "crate": (crate_at, 1),
    "lantern": (lantern_at, 1),
    "shelf": (shelf_at, 4),
    "fence": (fence_at, 1),
    "rug": (rug_at, 1),
}


def pattern(content, variant):
    """One variant of a block type, as a list of its non-air voxels"""
    filled = []

    for ly in range(BLOCK):
        for lz in range(BLOCK):
            for lx in range(BLOCK):
                material = content(lx, ly, lz, variant)

                if material != AIR:
                    filled.append((lx, ly, lz, material))

    return filled


def main():
    """Writes every pattern as a .vox of its own.

    The engine picks a variant per block from a hash of its position and turns it a quarter at a
    time, so the files hold each variant once and unturned
    """
    folder = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "game", "base", "assets", "blocks"))
    count = 0

    for name, (content, variants) in BLOCKS.items():
        for variant in range(variants):
            # A .vox file is Z up, and the importer flips its y to keep that a rotation, so it is
            # flipped here too or a slope would rise the wrong way
            voxels = [(x, BLOCK - 1 - z, y, m) for x, y, z, m in pattern(content, variant)]

            write_vox(os.path.join(folder, "%s_%d.vox" % (name, variant)), (BLOCK, BLOCK, BLOCK), voxels, PALETTE)
            count += 1

    print("%d block types in %d patterns, %d voxels across at %d per metre" % (len(BLOCKS), count, BLOCK, DENSITY))


if __name__ == "__main__":
    main()
