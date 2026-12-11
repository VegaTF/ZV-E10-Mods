"""Map a Fujifilm Recipe onto Custom-LUT sliders and native ZV-E10 settings."""
import json
import math
from dataclasses import dataclass, field
from pathlib import Path

from zvfuji.recipe import Recipe

STEPS_PATH = Path(__file__).resolve().parent / 'data' / 'fuji_steps.json'
SLIDER_RANGE = (-9, 9)
SHARPNESS_RANGE = (-5, 5)
FULL_STRENGTH = 10

# Display names inside Custom-LUT's fuji-complete-12 bundle.
LOOKS = {
    'Provia': 'Provia', 'Velvia': 'Velvia', 'Astia': 'Astia', 'Classic Chrome': 'Classic Chrome',
    'Reala Ace': 'Reala Ace', 'Pro Neg. Hi': 'PRO Neg. Hi', 'Pro Neg. Std': 'PRO Neg. Std',
    'Classic Negative': 'Classic Neg.', 'Nostalgic Negative': 'Nostalgic Neg.', 'Eterna': 'Eterna',
    'Eterna Bleach Bypass': 'Eterna Bleach Bypass', 'Acros': 'Acros',
}
SONY_WB = {
    'Auto': 'AWB (priority: Standard)', 'Auto White Priority': 'AWB (priority: White)',
    'Auto Ambience Priority': 'AWB (priority: Ambience)', 'Daylight': 'Daylight', 'Shade': 'Shade',
    'Fluorescent 1': 'Fluor.: Daylight', 'Fluorescent 2': 'Fluor.: Warm White',
    'Fluorescent 3': 'Fluor.: Cool White', 'Incandescent': 'Incandescent', 'Underwater': 'Underwater Auto',
}
SONY_KELVIN_RANGE = (2500, 9900)
DRO = {'DR100': 'Off', 'DR200': 'Lv2', 'DR400': 'Lv4', 'Auto': 'Auto'}

# White-balance shift, as change of ln(R/B) or ln(sqrt(RB)/G) per step.
# Fuji: 0.3 EV per 9 steps (prism-research heuristic, unvalidated) = 0.0231 per step.
FUJI_WB_LN_PER_STEP = 0.3 / 9 * math.log(2)
# Sony: about 5 mired per A-B step (Sony Help Guide, unverified on ZV-E10) times
# d ln(R/B)/d mired = c2 * (1/450 nm - 1/600 nm) = 0.008 for a Planckian source; G-M assumed equal.
SONY_WB_LN_PER_STEP = 5 * 0.008
SONY_SHIFT_RANGE = (-7, 7)


@dataclass
class Settings:
    look: str
    custom: dict
    camera: dict
    pending: list = field(default_factory=list)
    warnings: list = field(default_factory=list)


def load_steps() -> dict:
    return json.loads(STEPS_PATH.read_text())


def _round(value: float) -> int:
    """Round half away from zero, so +x and -x map symmetrically."""
    return int(math.copysign(math.floor(abs(value) + 0.5), value))


def _clamped(value: float, limits: tuple[int, int], label: str, warnings: list) -> int:
    rounded = _round(value)
    low, high = limits
    if not low <= rounded <= high:
        warnings.append(f'{label} needs {rounded:+d} but the control stops at {low:+d}..{high:+d}')
    return max(low, min(high, rounded))


def _look(recipe: Recipe, warnings: list) -> str:
    if recipe.film in LOOKS:
        look = LOOKS[recipe.film]
    else:
        look = 'Acros'
        warnings.append(f'{recipe.film} has no look in the bundle; Acros is the closest')
    if recipe.mono_filter:
        warnings.append(f'Colour filter {recipe.mono_filter} is not available; rendered without filter')
    return look


def _white_balance(recipe: Recipe, warnings: list) -> str:
    if recipe.wb_mode != 'Kelvin':
        return SONY_WB[recipe.wb_mode]
    low, high = SONY_KELVIN_RANGE
    kelvin = int(recipe.wb_kelvin / 100 + 0.5) * 100
    if not low <= kelvin <= high:
        warnings.append(f'{recipe.wb_kelvin}K is outside the Sony range {low}..{high}K')
        kelvin = max(low, min(high, kelvin))
    return f'C.Temp. {kelvin}K'


def _wb_shift(recipe: Recipe, warnings: list) -> str:
    scale = FUJI_WB_LN_PER_STEP / SONY_WB_LN_PER_STEP
    amber = _clamped((recipe.wb_red - recipe.wb_blue) * scale, SONY_SHIFT_RANGE, 'A-B shift', warnings)
    magenta = _clamped((recipe.wb_red + recipe.wb_blue) / 2 * scale, SONY_SHIFT_RANGE, 'G-M shift', warnings)
    parts = []
    if amber:
        parts.append(f'{"A" if amber > 0 else "B"}{abs(amber)}')
    if magenta:
        parts.append(f'{"M" if magenta > 0 else "G"}{abs(magenta)}')
    return ' '.join(parts) or '0'


def _noise_reduction(level: int) -> str:
    return 'Normal' if level >= 0 else 'Low' if level > -4 else 'Off'


def _pending(recipe: Recipe) -> list:
    pending = []
    if recipe.grain_strength != 'Off':
        pending.append(f'Grain {recipe.grain_strength}, {recipe.grain_size} (phase 4)')
    if recipe.color_chrome != 'Off':
        pending.append(f'Color Chrome Effect {recipe.color_chrome} (phase 6)')
    if recipe.fx_blue != 'Off':
        pending.append(f'Color Chrome FX Blue {recipe.fx_blue} (phase 6)')
    if recipe.clarity:
        pending.append(f'Clarity {recipe.clarity:+d} (no spatial filter)')
    return pending


def translate(recipe: Recipe, steps: dict | None = None) -> Settings:
    steps = steps or load_steps()
    warnings: list = []
    look = _look(recipe, warnings)
    saturation = 0 if recipe.is_monochrome else recipe.color * steps['color_per_step']
    custom = {
        'contrast': 0,
        'highlights': _clamped(recipe.highlight * steps['highlight_per_step'], SLIDER_RANGE, 'Highlight', warnings),
        'shadows': _clamped(recipe.shadow * steps['shadow_per_step'], SLIDER_RANGE, 'Shadow', warnings),
        'fade': 0,
        'saturation': _clamped(saturation, SLIDER_RANGE, 'Color', warnings),
        'sharpness': _clamped(recipe.sharpness, SHARPNESS_RANGE, 'Sharpness', warnings),
        'strength': FULL_STRENGTH,
    }
    camera = {
        'white_balance': _white_balance(recipe, warnings),
        'wb_shift': _wb_shift(recipe, warnings),
        'dro': DRO[recipe.dynamic_range],
        'high_iso_nr': _noise_reduction(recipe.noise_reduction),
        'exposure': recipe.exposure or '0',
    }
    return Settings(look, custom, camera, _pending(recipe), warnings)
