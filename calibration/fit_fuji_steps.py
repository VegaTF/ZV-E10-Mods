"""Fit Fuji Highlight/Shadow steps to Custom-LUT slider units from measured tone curves.

Reads calibration/data/fuji_tone_samples.json (Fuji side) and calibration/data/customlut_hardware.json
(measured camera response), and writes zvfuji/data/fuji_steps.json. Custom-LUT tone deltas use the
continuous form of zvc_tone_ordinate (see customlut_model.py), scaled by the gain measured on the camera.
"""
import json
import math
import statistics
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SAMPLES_PATH = ROOT / 'calibration' / 'data' / 'fuji_tone_samples.json'
HARDWARE_PATH = ROOT / 'calibration' / 'data' / 'customlut_hardware.json'
OUTPUT_PATH = ROOT / 'zvfuji' / 'data' / 'fuji_steps.json'

MID_LUMA = 0.46
WHITE_LUMA = 0.95
CODE_MAX = 1023
PIVOT = 471
# Fuji Color step as an OKLab chroma scale; prism-research fuji_recipe.py heuristic, unvalidated.
FUJI_COLOR_CHROMA_PER_STEP = 0.07


def slider_delta(zone: str, luma: float, value: float) -> float:
    """Output change, in luma units, that a Custom-LUT tone slider applies at a given luma."""
    x = luma * CODE_MAX
    if zone == 'shadows':
        bump = x * (PIVOT - x) if x < PIVOT else 0.0
    else:
        bump = (x - PIVOT) * (CODE_MAX - x) if x >= PIVOT else 0.0
    return value * bump / 4096 / CODE_MAX


def fit_slider(zone: str, points: list[tuple[float, float]]) -> tuple[float, float]:
    """Least-squares slider value reproducing measured (luma, delta) points, and RMS residual."""
    unit = [(slider_delta(zone, y, 1.0), d) for y, d in points]
    value = sum(u * d for u, d in unit) / sum(u * u for u, _ in unit)
    rms = (sum((value * u - d) ** 2 for u, d in unit) / len(unit)) ** 0.5
    return value, rms


def zone_points(zone: str, reference: list, sample: list) -> list[tuple[float, float]]:
    """(reference luma, sample - reference) pairs inside a tone zone, skipping missing bins."""
    inside = (lambda y: y < MID_LUMA) if zone == 'shadows' else (lambda y: MID_LUMA < y < WHITE_LUMA)
    return [(r, round(s - r, 4)) for r, s in zip(reference, sample)
            if r is not None and s is not None and inside(r)]


def _interp(x: float, xs: list[float], ys: list[float]) -> float:
    for (x0, y0), (x1, y1) in zip(zip(xs, ys), zip(xs[1:], ys[1:])):
        if x0 <= x <= x1:
            return y0 + (y1 - y0) * (x - x0) / (x1 - x0)
    return ys[0] if x < xs[0] else ys[-1]


def dr200_reference(grid: list[float], base: list[float], white_ev: float) -> list[float]:
    """DR100 curve with one more stop of highlight range: same below mid, shoulder stretched."""
    factor = white_ev / (white_ev + 1)
    return [b if ev <= 0 else _interp(ev * factor, grid, base) for ev, b in zip(grid, base)]


def white_point_ev(grid: list[float], base: list[float]) -> float:
    """EV where the base curve reaches WHITE_LUMA, extrapolating the last segment if needed."""
    pairs = [(g, b) for g, b in zip(grid, base) if b is not None]
    for (g0, b0), (g1, b1) in zip(pairs, pairs[1:]):
        if b0 <= WHITE_LUMA <= b1:
            return g0 + (g1 - g0) * (WHITE_LUMA - b0) / (b1 - b0)
    (g0, b0), (g1, b1) = pairs[-2:]
    return g1 + (WHITE_LUMA - b1) * (g1 - g0) / (b1 - b0)


def hardware_gain(zone: str, value: int, before: list[float], after: list[float]) -> float:
    """How many times stronger the camera applies a slider than the model predicts, by least squares."""
    points = zone_points(zone, before, after)
    pairs = [(slider_delta(zone, y, value), d) for y, d in points]
    return sum(p * d for p, d in pairs) / sum(p * p for p, _ in pairs)


def wb_steps_from_gains(base: list[float], shifted: list[float], amber: int, green: int) -> dict:
    """Per-step change of ln(R/B) and ln(G/sqrt(RB)) from the camera's own white-balance gains."""
    def log_ratios(gains):
        r, g, b = gains
        return math.log(r / b), math.log(g / math.sqrt(r * b))
    (rb0, gm0), (rb1, gm1) = log_ratios(base), log_ratios(shifted)
    return {
        'amber_blue': abs(rb1 - rb0) / abs(amber) if amber else None,
        'green_magenta': abs(gm1 - gm0) / abs(green) if green else None,
    }


def saturation_per_step(fuji_chroma_per_step: float, chroma_ratio: float, slider: int) -> float:
    """Custom-LUT saturation steps per Fuji Color step, from the chroma gain measured on the camera."""
    return fuji_chroma_per_step / ((chroma_ratio - 1) / slider)


def slope_through_origin(pairs: list[tuple[float, float]]) -> float:
    return sum(x * y for x, y in pairs) / sum(x * x for x, _ in pairs)


def _mean_curve(curves: list[list]) -> list:
    out = []
    for values in zip(*curves):
        present = [v for v in values if v is not None]
        out.append(sum(present) / len(present) if present else None)
    return out


def fit(doc: dict, hardware: dict) -> dict:
    grid = doc['ev_grid']
    neutral = [s for s in doc['samples'] if s['highlight'] == s['shadow'] == 0 and s['dr'] == 100]
    base = _mean_curve([s['jpeg_luma'] for s in neutral])
    white_ev = white_point_ev(grid, base)
    evidence = {'shadows': [], 'highlights': []}
    for sample in doc['samples']:
        if sample in neutral:
            continue
        reference = base if sample['dr'] == 100 else dr200_reference(grid, base, white_ev)
        for zone, step in (('shadows', sample['shadow']), ('highlights', sample['highlight'])):
            if step == 0:
                continue
            value, rms = fit_slider(zone, zone_points(zone, reference, sample['jpeg_luma']))
            evidence[zone].append({'sample': sample['id'], 'fuji_step': step, 'slider': round(value, 3),
                                   'per_step': round(value / step, 3), 'rms_luma': round(rms, 4),
                                   'dr_corrected': sample['dr'] != 100})
    shadow_k = slope_through_origin([(e['fuji_step'], e['slider']) for e in evidence['shadows']])
    # Fuji documents Highlight and Shadow as mirror controls; the mirrored shadow slope is one more estimate.
    highlight_candidates = [e['per_step'] for e in evidence['highlights']] + [-shadow_k]
    before, after = hardware['look_only'], hardware['with_sliders']
    gains = {zone: hardware_gain(zone, after['sliders'][zone], before['jpeg_luma'], after['jpeg_luma'])
             for zone in ('shadows', 'highlights')}
    wb = hardware['white_balance_gains']
    return {
        'shadow_per_step': round(shadow_k / gains['shadows'], 3),
        'highlight_per_step': round(statistics.median(highlight_candidates) / gains['highlights'], 3),
        'color_per_step': round(saturation_per_step(FUJI_COLOR_CHROMA_PER_STEP, hardware['saturation']['oklab_chroma_ratio'],
                                                    hardware['saturation']['slider']), 3),
        'sony_wb_ln_per_step': {k: round(v, 4) for k, v in wb_steps_from_gains(
            wb['daylight'], wb['daylight_a3_g1'], amber=3, green=1).items()},
        'camera_gain': {zone: round(g, 3) for zone, g in gains.items()},
        'white_point_ev': round(white_ev, 3),
        'evidence': evidence,
        'highlight_candidates': [round(c, 3) for c in highlight_candidates],
        'notes': {
            'shadow': 'Least-squares slope over measured samples; Fuji +1 darkens, Custom-LUT +1 lifts, hence negative.',
            'camera_gain': 'Measured on the ZV-E10: sliders act this many times stronger than the model; steps are divided by it.',
            'sony_wb': 'From ARW white-balance gains, Daylight vs Daylight A3 G1; G-M assumed to leave R/B unchanged.',
            'highlight': 'Median of per-sample slopes and the mirrored shadow slope; DR200 samples corrected by stretching the DR100 shoulder one stop.',
            'color': 'Camera side measured (OKLab chroma ratio at Saturation +4); Fuji side is prism heuristic 0.07 OKLab chroma per step.',
        },
    }


def main() -> None:
    result = fit(json.loads(SAMPLES_PATH.read_text()), json.loads(HARDWARE_PATH.read_text()))
    OUTPUT_PATH.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT_PATH.write_text(json.dumps(result, indent=1) + '\n')
    print(json.dumps({k: v for k, v in result.items() if k != 'notes'}, indent=1))


if __name__ == '__main__':
    main()
