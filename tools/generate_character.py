"""Generates the test character: a skeleton of rigid voxel body parts with pieces attached.

Every part belongs to one bone and turns about that bone's joint, so the body is built as separate
shapes that overlap at the joints. A ball at each joint fills the gap a turned limb would otherwise
open. Measurements are in voxels at the world density of 40 per metre, so the character is 72 tall.

Space here is MagicaVoxel's: x across the body, y front to back with the front at low y, z up. The
engine turns y round on import, which puts the front on the side it faces when walking.

Palette layout, so colours can be swapped per character without touching the shapes:
   1-8   suit, the base body's fabric
   9-12  plates moulded into the suit
  13-16  dark trim: joints, grooves, soles
  17-24  accent, the colour a player picks
  25-32  metal, for buckles and attachments
"""

import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from voxfile import Palette, output_directory, write_vox

OUT = output_directory()

SUIT = 1
PLATE = 9
DARK = 13
ACCENT = 17
METAL = 25

PALETTE = Palette()
PALETTE.ramp(SUIT, 8, (16, 17, 22), (48, 52, 64))
PALETTE.ramp(PLATE, 4, (100, 106, 122), (172, 178, 194))
PALETTE.ramp(DARK, 4, (18, 19, 24), (38, 40, 48))
PALETTE.ramp(ACCENT, 8, (150, 70, 20), (255, 190, 90))
PALETTE.ramp(METAL, 8, (70, 72, 78), (200, 204, 210))


# Signed distances, negative inside. Sampled at voxel centres, so a shape is exactly the voxels whose
# centre falls inside it

def rounded_box(p, centre, half, radius):
    q = [abs(p[i] - centre[i]) - (half[i] - radius) for i in range(3)]
    outside = math.sqrt(sum(max(v, 0.0) ** 2 for v in q))
    return outside + min(max(q), 0.0) - radius


def capsule(p, a, b, radius_a, radius_b):
    ab = [b[i] - a[i] for i in range(3)]
    ap = [p[i] - a[i] for i in range(3)]
    t = max(0.0, min(1.0, sum(ap[i] * ab[i] for i in range(3)) / sum(v * v for v in ab)))
    closest = [a[i] + ab[i] * t for i in range(3)]
    return math.dist(p, closest) - (radius_a + (radius_b - radius_a) * t)


def sphere(p, centre, radius):
    return math.dist(p, centre) - radius


def lerp(a, b, t):
    return a + (b - a) * t


# The skeleton. Each bone's joint is where it turns, and its parent is what it turns with

SHOULDER_Z = 52
ELBOW_Z = 42
WRIST_Z = 31
HIP_Z = 34
KNEE_Z = 19
ANKLE_Z = 5
NECK_Z = 56
WAIST_Z = 40
PELVIS_Z = 35

ARM_X = 12.0
LEG_X = 4.0

BONES = {
    # name: (parent, joint)
    "pelvis": (None, (0.0, 0.0, PELVIS_Z)),
    "chest": ("pelvis", (0.0, 0.0, WAIST_Z)),
    "head": ("chest", (0.0, 0.0, NECK_Z)),
}

for side, sign in (("l", -1.0), ("r", 1.0)):
    BONES[f"upper_arm_{side}"] = ("chest", (sign * ARM_X, 0.0, SHOULDER_Z))
    BONES[f"forearm_{side}"] = (f"upper_arm_{side}", (sign * (ARM_X + 0.5), 0.0, ELBOW_Z))
    BONES[f"hand_{side}"] = (f"forearm_{side}", (sign * (ARM_X + 0.5), -0.5, WRIST_Z))
    BONES[f"thigh_{side}"] = ("pelvis", (sign * LEG_X, 0.0, HIP_Z))
    BONES[f"shin_{side}"] = (f"thigh_{side}", (sign * LEG_X, -0.5, KNEE_Z))
    BONES[f"foot_{side}"] = (f"shin_{side}", (sign * LEG_X, 0.0, ANKLE_Z))


# The base body. Each function takes a point and returns a palette index, or 0 for empty

def ellipsoid(p, centre, radii):
    """Not an exact distance, but its zero is the right surface, which is all sampling needs"""
    q = [(p[i] - centre[i]) / radii[i] for i in range(3)]
    return (math.sqrt(sum(v * v for v in q)) - 1.0) * min(radii)


def smooth_min(a, b, k):
    """Blends two shapes over a width of k, so they flow into each other rather than meeting at a crease"""
    h = max(k - abs(a - b), 0.0) / k
    return min(a, b) - h * h * k * 0.25


def shade(base, count, p, bias=0.0):
    """A ramp picked by height and how far forward a point is, so the form reads before the lighting does"""
    t = 0.45 + 0.3 * p[2] / 72 - 0.03 * p[1] + bias
    return base + max(0, min(count - 1, int(t * count)))


def surface(d, depth=1.2):
    """True in the outer shell of a shape, where carving and paint go"""
    return d > -depth


def groove(value, at, width=0.5):
    return abs(value - at) < width


def head(p):
    d = smooth_min(
        ellipsoid(p, (0, -0.5, NECK_Z + 8), (6.6, 7.0, 7.6)),
        rounded_box(p, (0, -0.5, NECK_Z + 7), (6.2, 6.6, 6.4), 4.0),
        2.0,
    )

    if d > 0 or p[2] < NECK_Z + 1.5:
        return 0

    front = p[1] < -3.0

    # Two eyes set one voxel into the face, so their edges catch light and shadow
    in_eye = front and 61 <= p[2] <= 63.5 and 1.0 <= abs(p[0]) <= 3.6

    if in_eye and d > -1.0:
        return 0

    if in_eye and d > -2.2:
        return ACCENT + 7 if p[2] > 62 else ACCENT + 5

    # Ear pieces either side, the obvious mount for a helmet or headset later
    if abs(abs(p[0]) - 6.6) < 1.2 and math.hypot(p[1] + 0.5, p[2] - 61.5) < 2.4:
        return METAL + 3

    if surface(d) and groove(p[2], 59.5) and p[1] < 1:
        return 0

    # A faceplate from the brow down, split from the dome by a groove
    if surface(d) and groove(p[2], 66.0) and p[1] < -1:
        return 0

    if surface(d) and front and p[2] < 66:
        return shade(PLATE, 4, p, -0.1)

    return shade(SUIT, 8, p, 0.05)


def chest(p):
    ribs = ellipsoid(p, (0, 0.2, 48.5), (9.6, 5.6, 8.0))
    belly = rounded_box(p, (0, 0.4, 42.5), (7.2, 4.6, 3.5), 2.5)
    shoulders = rounded_box(p, (0, 0.6, 52.0), (10.4, 4.6, 2.6), 2.4)
    torso = smooth_min(smooth_min(ribs, belly, 3.0), shoulders, 3.0)
    neck = capsule(p, (0, 0.6, SHOULDER_Z), (0, 0.4, NECK_Z + 1), 2.9, 2.6)

    if torso > 0 and neck > 0:
        return 0

    if torso > 0:
        return shade(DARK, 4, p, 0.2)

    if surface(torso):
        # A collar ring where the neck leaves the chest
        if abs(p[2] - 54.6) < 0.8 and math.hypot(p[0], p[1] - 0.5) < 5.0:
            return METAL + 2

        front = p[1] < -2.5

        # The chest plate, split down the middle and cut off above the belly
        if front and 45.5 <= p[2] <= 54:
            if groove(p[0], 0.0, 0.6) or groove(p[2], 45.5, 0.6):
                return 0
            return shade(PLATE, 4, p)

        # Bands over the belly
        if front and 39.5 <= p[2] < 45.5:
            if groove(p[2], 42.5, 0.5):
                return 0
            return shade(SUIT, 8, p, 0.1)

        # A ridge down the spine
        if p[1] > 3.5 and abs(p[0]) < 1.5 and 42 < p[2] < 53:
            return shade(PLATE, 4, p, -0.2)

    return shade(SUIT, 8, p)


def pelvis(p):
    d = smooth_min(
        rounded_box(p, (0, 0.5, 37.5), (7.8, 4.9, 3.6), 2.8),
        ellipsoid(p, (0, 0.6, 35.0), (7.0, 4.8, 3.5)),
        2.0,
    )

    if d > 0:
        return 0

    # A belt, with a buckle at the front
    if 37.5 <= p[2] <= 40.0:
        if surface(d) and p[1] < -3 and abs(p[0]) < 1.8:
            return METAL + 5
        return shade(DARK, 4, p, 0.3)

    return shade(SUIT, 8, p, -0.1)


def limb(a, b, radius_a, radius_b, cap=None, plate=None):
    """A rounded limb, with an optional cap over the joint it starts from and a moulded plate along it.
    cap is (centre, radius). plate is (side, start, end), side being the way the plate faces and start
    and end how far along the limb it runs, from 0 to 1"""
    ab = [b[i] - a[i] for i in range(3)]
    length_squared = sum(v * v for v in ab)

    def shape(p):
        d = capsule(p, a, b, radius_a, radius_b)

        if cap is not None:
            centre, radius = cap

            if sphere(p, centre, radius) <= 0:
                return shade(PLATE, 4, p, 0.1)

        if d > 0:
            return 0

        if plate is not None and surface(d, 1.0):
            side, start, end = plate
            t = sum((p[i] - a[i]) * ab[i] for i in range(3)) / length_squared
            offset = [p[i] - (a[i] + ab[i] * t) for i in range(3)]
            facing = sum(offset[i] * side[i] for i in range(3)) / max(1e-6, math.sqrt(sum(v * v for v in offset)))

            if start <= t <= end and facing > 0.35:
                if groove(t, (start + end) / 2, 0.035):
                    return 0
                return shade(PLATE, 4, p)

        return shade(SUIT, 8, p)

    return shape


def hand(wrist, sign):
    """A glove: palm, four fingers as one block with grooves between them, and a thumb"""

    def shape(p):
        local = (p[0] - wrist[0], p[1] - wrist[1], p[2] - wrist[2])
        x, y, z = local
        palm = rounded_box(local, (0, 0, -2.6), (2.0, 2.7, 2.6), 1.3)
        fingers = rounded_box(local, (0, -0.3, -6.2), (1.8, 2.5, 1.8), 1.2)
        thumb = capsule(local, (-sign * 1.0, -2.0, -1.5), (-sign * 0.6, -3.4, -4.5), 1.1, 0.9)
        cuff = capsule(local, (0, 0, 0.5), (0, 0, -0.8), 2.6, 2.6)
        d = min(smooth_min(palm, fingers, 1.5), thumb)

        if cuff <= 0:
            return shade(PLATE, 4, p)

        if d > 0:
            return 0

        if fingers < palm and z < -5 and surface(fingers, 0.8):
            if any(groove(y, at, 0.35) for at in (-1.4, 0.0, 1.4)):
                return 0

        return shade(DARK, 4, p, 0.4)

    return shape


def foot(ankle):
    """A boot: a rounded upper, a toe cap and a darker sole"""

    def shape(p):
        upper = rounded_box(p, (ankle[0], ankle[1] - 0.6, 3.6), (3.2, 3.6, 3.6), 2.2)
        toe = rounded_box(p, (ankle[0], ankle[1] - 4.0, 2.0), (3.1, 3.2, 2.0), 1.6)
        d = smooth_min(upper, toe, 2.0)

        if d > 0:
            return 0

        if p[2] < 1.2:
            return DARK + 1

        if p[1] < ankle[1] - 4.5 and surface(d):
            return shade(PLATE, 4, p, 0.1)

        if surface(d) and groove(p[2], 6.2, 0.5):
            return 0

        return shade(SUIT, 8, p, -0.05)

    return shape


def body_parts():
    parts = {
        "pelvis": pelvis,
        "chest": chest,
        "head": head,
    }

    forward = (0.0, -1.0, 0.0)

    for side, sign in (("l", -1.0), ("r", 1.0)):
        shoulder = BONES[f"upper_arm_{side}"][1]
        elbow = BONES[f"forearm_{side}"][1]
        wrist = BONES[f"hand_{side}"][1]
        hip = BONES[f"thigh_{side}"][1]
        knee = BONES[f"shin_{side}"][1]
        ankle = BONES[f"foot_{side}"][1]
        outward = (sign, 0.0, 0.0)

        shoulder_cap = ((shoulder[0], 0.3, shoulder[2] + 0.6), 3.9)
        elbow_cap = ((elbow[0], elbow[1] + 1.4, elbow[2]), 2.5)
        knee_cap = ((knee[0], knee[1] - 1.8, knee[2]), 2.7)

        parts[f"upper_arm_{side}"] = limb(shoulder, elbow, 3.0, 2.5, shoulder_cap, (outward, 0.35, 0.85))
        parts[f"forearm_{side}"] = limb(elbow, wrist, 2.6, 2.1, elbow_cap, (outward, 0.2, 0.85))
        parts[f"hand_{side}"] = hand(wrist, sign)
        parts[f"thigh_{side}"] = limb(hip, knee, 3.9, 3.1, None, (outward, 0.15, 0.75))
        parts[f"shin_{side}"] = limb(knee, ankle, 3.1, 2.4, knee_cap, (forward, 0.2, 0.85))
        parts[f"foot_{side}"] = foot(ankle)

    return parts


# Sampling

BOUNDS = ((-17, 17), (-9, 9), (0, 73))


def sample(shape):
    """Every voxel of one part, as {(x, y, z): index} in character space"""
    voxels = {}

    for z in range(*BOUNDS[2]):
        for y in range(*BOUNDS[1]):
            for x in range(*BOUNDS[0]):
                index = shape((x + 0.5, y + 0.5, z + 0.5))

                if index:
                    voxels[(x, y, z)] = index

    return voxels


def merged(parts):
    """The whole character in its rest pose as one model. Where parts overlap, the one listed first wins"""
    voxels = {}

    for name in parts:
        for key, index in parts[name].items():
            voxels.setdefault(key, index)

    return voxels


def write_merged(path, voxels):
    xs, ys, zs = zip(*voxels)
    low = (min(xs), min(ys), min(zs))
    size = (max(xs) - low[0] + 1, max(ys) - low[1] + 1, max(zs) - low[2] + 1)

    records = [(x - low[0], y - low[1], z - low[2], index) for (x, y, z), index in voxels.items()]
    write_vox(path, size, records, PALETTE)


def main():
    parts = {name: sample(shape) for name, shape in body_parts().items()}

    for name, voxels in parts.items():
        print(f"{name:>14}  {len(voxels):>6} voxels")

    write_merged(os.path.join(OUT, "character_preview.vox"), merged(parts))

    return parts


if __name__ == "__main__":
    main()
