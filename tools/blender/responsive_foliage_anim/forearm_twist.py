"""The forearm twist bones follow the hand's turn about the forearm, like in the game's own animations.

The skin of the wrist and forearm hangs on NPC <side> ForearmTwist1 / ForearmTwist2, not on the hand. A hand turned in
Blender without them crumples the wrist like a candy wrapper. The game's animations turn ForearmTwist1 as far about the
forearm as the hand is turned from its reference pose, ForearmTwist2 half as far; the export does the same."""

import math

import numpy as np

SIDES = ("L", "R")


def _mul(a, b):
    x1, y1, z1, w1 = a
    x2, y2, z2, w2 = b
    return np.array([w1 * x2 + x1 * w2 + y1 * z2 - z1 * y2,
                     w1 * y2 - x1 * z2 + y1 * w2 + z1 * x2,
                     w1 * z2 + x1 * y2 - y1 * x2 + z1 * w2,
                     w1 * w2 - x1 * x2 - y1 * y2 - z1 * z2])


def _inverse(q):
    return np.array([-q[0], -q[1], -q[2], q[3]])


def _turn(axis, angle):
    s = math.sin(angle / 2.0)
    return np.array([axis[0] * s, axis[1] * s, axis[2] * s, math.cos(angle / 2.0)])


def _twist(q, axis):
    """angle (radians) of the part of the rotation q about the unit axis"""
    if q[3] < 0.0:
        q = -q
    return 2.0 * math.atan2(float(np.dot(q[:3], axis)), float(q[3]))


def follow(tracks, bones):
    """tracks: per bone (positions (F,3), quaternions xyzw (F,4)), relative to the parent; bones: (name, parent, ref_t, ref_q).
    Rewrites the forearm twist bones' rotations in place; returns how far (degrees) the hands were turned at most."""
    index = {b[0]: i for i, b in enumerate(bones)}
    most = 0.0
    for side in SIDES:
        names = (f"NPC {side} Hand [{side}Hnd]", f"NPC {side} ForearmTwist1 [{side}Lt1]", f"NPC {side} ForearmTwist2 [{side}Lt2]")
        if any(n not in index for n in names):
            continue
        hand, twist1, twist2 = (index[n] for n in names)
        ref_t = np.array(bones[hand][2], float)
        if np.linalg.norm(ref_t) < 1e-6:
            continue
        axis = ref_t / np.linalg.norm(ref_t)  # the forearm, in its own space: towards the hand
        hand_ref = np.array(bones[hand][3], float)
        refs = {twist1: np.array(bones[twist1][3], float), twist2: np.array(bones[twist2][3], float)}
        quats = tracks[hand][1]
        for k in range(len(quats)):
            angle = _twist(_mul(np.array(quats[k], float), _inverse(hand_ref)), axis)
            most = max(most, abs(math.degrees(angle)))
            for bone, share in ((twist1, 1.0), (twist2, 0.5)):
                q = _mul(_turn(axis, angle * share), refs[bone])
                tracks[bone][1][k] = q / np.linalg.norm(q)
    return most
