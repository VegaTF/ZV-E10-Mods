"""Fujifilm film-simulation recipe model and parser for Fuji X Weekly style text cards."""
import re
from dataclasses import dataclass


class RecipeError(ValueError):
    """The recipe text holds a value no Fujifilm camera accepts."""


FILMS = {
    'provia': 'Provia', 'standard': 'Provia', 'proviastandard': 'Provia',
    'velvia': 'Velvia', 'vivid': 'Velvia', 'velviavivid': 'Velvia',
    'astia': 'Astia', 'soft': 'Astia', 'astiasoft': 'Astia',
    'classicchrome': 'Classic Chrome',
    'realaace': 'Reala Ace',
    'proneghi': 'Pro Neg. Hi',
    'pronegstd': 'Pro Neg. Std', 'pronegstandard': 'Pro Neg. Std',
    'classicneg': 'Classic Negative', 'classicnegative': 'Classic Negative',
    'nostalgicneg': 'Nostalgic Negative', 'nostalgicnegative': 'Nostalgic Negative',
    'eterna': 'Eterna', 'eternacinema': 'Eterna',
    'eternableachbypass': 'Eterna Bleach Bypass', 'bleachbypass': 'Eterna Bleach Bypass',
    'acros': 'Acros',
    'monochrome': 'Monochrome', 'mono': 'Monochrome',
    'sepia': 'Sepia',
}
MONO_FILTERS = {'ye': 'Ye', 'y': 'Ye', 'yellow': 'Ye', 'r': 'R', 'red': 'R', 'g': 'G', 'green': 'G'}
WB_MODES = (
    ('whitepriority', 'Auto White Priority'), ('ambience', 'Auto Ambience Priority'),
    ('fluorescent1', 'Fluorescent 1'), ('fluorescent2', 'Fluorescent 2'), ('fluorescent3', 'Fluorescent 3'),
    ('daylight', 'Daylight'), ('fine', 'Daylight'), ('shade', 'Shade'),
    ('incandescent', 'Incandescent'), ('underwater', 'Underwater'), ('auto', 'Auto'),
)
LEVELS = ('Off', 'Weak', 'Strong')
TONE_RANGE = (-2.0, 4.0)


@dataclass(frozen=True)
class Recipe:
    name: str = ''
    film: str = 'Provia'
    dynamic_range: str = 'DR100'
    grain_strength: str = 'Off'
    grain_size: str = 'Small'
    color_chrome: str = 'Off'
    fx_blue: str = 'Off'
    wb_mode: str = 'Auto'
    wb_kelvin: int | None = None
    wb_red: int = 0
    wb_blue: int = 0
    highlight: float = 0.0
    shadow: float = 0.0
    color: int = 0
    sharpness: int = 0
    noise_reduction: int = 0
    clarity: int = 0
    exposure: str = ''
    mono_filter: str | None = None

    @property
    def is_monochrome(self) -> bool:
        return self.film in ('Acros', 'Monochrome', 'Sepia')


def _letters(text: str) -> str:
    return re.sub(r'[^a-z0-9+]', '', text.lower())


def _number(text: str, field: str) -> float:
    match = re.search(r'[+\-−]?\d+(?:\.\d+)?', text)
    if not match:
        raise RecipeError(f'{field}: no number in {text!r}')
    return float(match.group().replace('−', '-'))


def _ranged_int(text: str, field: str, low: int, high: int) -> int:
    if _letters(text) in ('na', 'none', ''):
        return 0
    value = _number(text, field)
    if value != int(value) or not low <= value <= high:
        raise RecipeError(f'{field}={text.strip()} outside {low}..{high}')
    return int(value)


def _tone(text: str, field: str) -> float:
    value = _number(text, field)
    low, high = TONE_RANGE
    if not low <= value <= high or (value * 2) != int(value * 2):
        raise RecipeError(f'{field}={text.strip()} outside {low:+g}..{high:+g} in 0.5 steps')
    return value


def _film(text: str) -> tuple[str, str | None]:
    base, _, filt = _letters(text).partition('+')
    if base not in FILMS:
        raise RecipeError(f'unknown film simulation {text.strip()!r}')
    return FILMS[base], MONO_FILTERS.get(filt)


def _level(text: str, field: str) -> str:
    word = text.strip().split(',')[0].strip().capitalize()
    if word not in LEVELS:
        raise RecipeError(f'{field}={text.strip()} is not Off, Weak or Strong')
    return word


def _white_balance(text: str) -> dict:
    head = _letters(text.split(',')[0])
    kelvin = re.search(r'(\d{4,5})\s*K\b', text)
    red = re.search(r'([+\-−]?\d+)\s*red', text, re.IGNORECASE)
    blue = re.search(r'([+\-−]?\d+)\s*blue', text, re.IGNORECASE)
    if kelvin:
        mode = 'Kelvin'
    else:
        mode = next((name for key, name in WB_MODES if key in head), None)
        if mode is None:
            raise RecipeError(f'unknown white balance {text.strip()!r}')
    shifts = {k: int(m.group(1).replace('−', '-')) if m else 0 for k, m in (('wb_red', red), ('wb_blue', blue))}
    if any(not -9 <= v <= 9 for v in shifts.values()):
        raise RecipeError(f'white balance shift outside -9..+9 in {text.strip()!r}')
    return {'wb_mode': mode, 'wb_kelvin': int(kelvin.group(1)) if kelvin else None, **shifts}


def _tone_curve(text: str) -> dict:
    out = {}
    for letter, field in (('h', 'highlight'), ('s', 'shadow')):
        match = re.search(rf'{letter}\s*([+\-−]?\d+(?:\.\d+)?)', text, re.IGNORECASE)
        if match:
            out[field] = _tone(match.group(1), field)
    return out


def _grain(text: str) -> dict:
    parts = [p.strip().capitalize() for p in text.split(',')]
    strength = _level(parts[0], 'grain')
    size = parts[1] if len(parts) > 1 and parts[1] in ('Small', 'Large') else 'Small'
    return {'grain_strength': strength, 'grain_size': size}


def _dynamic_range(text: str) -> str:
    match = re.search(r'(100|200|400)', text)
    return f'DR{match.group(1)}' if match else 'Auto'


FIELDS = {
    'filmsimulation': lambda v: dict(zip(('film', 'mono_filter'), _film(v))),
    'dynamicrange': lambda v: {'dynamic_range': _dynamic_range(v)},
    'graineffect': _grain,
    'colorchromeeffect': lambda v: {'color_chrome': _level(v, 'color chrome')},
    'colourchromeeffect': lambda v: {'color_chrome': _level(v, 'color chrome')},
    'colorchromefxblue': lambda v: {'fx_blue': _level(v, 'fx blue')},
    'colourchromefxblue': lambda v: {'fx_blue': _level(v, 'fx blue')},
    'whitebalance': _white_balance,
    'highlight': lambda v: {'highlight': _tone(v, 'highlight')},
    'highlighttone': lambda v: {'highlight': _tone(v, 'highlight')},
    'shadow': lambda v: {'shadow': _tone(v, 'shadow')},
    'shadowtone': lambda v: {'shadow': _tone(v, 'shadow')},
    'tonecurve': _tone_curve,
    'color': lambda v: {'color': _ranged_int(v, 'color', -4, 4)},
    'colour': lambda v: {'color': _ranged_int(v, 'color', -4, 4)},
    'sharpness': lambda v: {'sharpness': _ranged_int(v, 'sharpness', -4, 4)},
    'highisonr': lambda v: {'noise_reduction': _ranged_int(v, 'noise reduction', -4, 4)},
    'noisereduction': lambda v: {'noise_reduction': _ranged_int(v, 'noise reduction', -4, 4)},
    'clarity': lambda v: {'clarity': _ranged_int(v, 'clarity', -5, 5)},
    'exposurecompensation': lambda v: {'exposure': v.strip()},
}


def parse_recipe(text: str) -> Recipe:
    """Parse a text card ("Key: value" lines, optional title line) into a validated Recipe."""
    values: dict = {}
    title = ''
    for line in text.splitlines():
        key, sep, value = line.partition(':')
        if not sep:
            if line.strip() and not title:
                title = line.strip()
            continue
        handler = FIELDS.get(_letters(key))
        if handler:
            values.update(handler(value))
    if 'film' not in values:
        if not title:
            raise RecipeError('no film simulation found')
        values.update(zip(('film', 'mono_filter'), _film(title)))
    return Recipe(name=title or values['film'], **values)
