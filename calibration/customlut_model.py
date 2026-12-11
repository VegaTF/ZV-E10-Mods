"""Exact host-side model of the ZV-E10-Custom-LUT slider math.

Mirrors `zvc_tone_ordinate` (src/fl4_kmod/dyn_look.h) and the saturation gain in
`build_color` (src/fl4_kmod/module_fl4.c) of Custom-LUT @ 66ca7d4. Tone values are
10-bit codes on the output of the look's 96-node gamma curve.
"""

PIVOT = 471
CODE_MAX = 1023
FADE_STEP = 18
ZONES = {'shadows': (0, PIVOT), 'highlights': (PIVOT + 1, CODE_MAX + 1)}


def tone_ordinate(x: int, low: int, high: int, floor: int) -> int:
    """Port of zvc_tone_ordinate, integer arithmetic included (>> floors like C on ints)."""
    if x < PIVOT:
        y = x - ((low * ((x * (PIVOT - x)) >> 8)) >> 4)
    else:
        y = x + ((high * (((x - PIVOT) * (CODE_MAX - x)) >> 8)) >> 4)
    y = max(0, min(CODE_MAX, y))
    n = y * (CODE_MAX - floor) + 511
    return floor + ((n + 1 + (n >> 10)) >> 10)


def tone_curve(contrast: int = 0, highlights: int = 0, shadows: int = 0, fade: int = 0) -> list[int]:
    """Output code for every input code, given the plugin's slider values."""
    low = contrast - shadows
    high = contrast + highlights
    floor = fade * FADE_STEP
    return [tone_ordinate(x, low, high, floor) for x in range(CODE_MAX + 1)]


def zone_lift(curve: list[int]) -> dict[str, float]:
    """Mean output change, in codes, over the shadow and highlight halves of the curve."""
    return {
        name: sum(curve[x] - x for x in range(start, stop)) / (stop - start)
        for name, (start, stop) in ZONES.items()
    }


def saturation_gain(saturation: int) -> float:
    """Chroma gain around luma applied to the look matrix: gain = 1024 + 64*s (Q10)."""
    return (1024 + saturation * 64) / 1024
