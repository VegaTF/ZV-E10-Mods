"""Command line: print ZV-E10 settings for a Fujifilm recipe text card."""
import argparse
import sys

from zvfuji.grain_config import write_record
from zvfuji.recipe import Recipe, RecipeError, parse_recipe
from zvfuji.translate import Settings, translate

SLIDER_LABELS = ('contrast', 'highlights', 'shadows', 'fade', 'saturation', 'sharpness')
# Flip once the camera reads the grain record and renders it (phase 4, ticket 08).
GRAIN_RENDERED = False


def _signed(value: int) -> str:
    return f'{value:+d}' if value else '0'


def format_card(recipe: Recipe, settings: Settings, grain_rendered: bool = GRAIN_RENDERED) -> str:
    sliders = ' | '.join(f'{name.capitalize()} {_signed(settings.custom[name])}' for name in SLIDER_LABELS)
    camera = settings.camera
    shift = '' if camera['wb_shift'] == '0' else f', shift {camera["wb_shift"]}'
    lines = [
        f'{recipe.name} ({recipe.film})',
        '',
        'Custom tab (Picture Profile off)',
        f'  Look: {settings.look}',
        f'  {sliders} | Strength {settings.custom["strength"] * 10}%',
        '',
        'Camera menu',
        f'  White balance: {camera["white_balance"]}{shift}',
        f'  DRO: {camera["dro"]}',
        f'  High ISO NR: {camera["high_iso_nr"]}',
        f'  Exposure comp.: {camera["exposure"]}',
    ]
    pending = list(settings.pending)
    if settings.grain_mode:
        grain = f'{recipe.grain_strength} {recipe.grain_size} (mode {settings.grain_mode})'
        if grain_rendered:
            lines.append(f'  Grain file: {grain}')
        else:
            pending.insert(0, f'Grain {recipe.grain_strength}, {recipe.grain_size} (mode {settings.grain_mode})')
    for title, items in (('Not rendered yet', pending), ('Warnings', settings.warnings)):
        if items:
            lines += ['', title] + [f'  - {item}' for item in items]
    return '\n'.join(lines) + '\n'


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog='zvfuji', description=__doc__)
    parser.add_argument('recipe', nargs='?', help='recipe text file; reads standard input when omitted')
    parser.add_argument('--grain-config', metavar='PATH',
                        help='also write the grain record the camera reads (copy it to the SD card)')
    args = parser.parse_args(argv)
    text = open(args.recipe, encoding='utf-8').read() if args.recipe else sys.stdin.read()
    try:
        recipe = parse_recipe(text)
    except RecipeError as error:
        print(f'zvfuji: {error}', file=sys.stderr)
        return 2
    settings = translate(recipe)
    sys.stdout.write(format_card(recipe, settings))
    if args.grain_config:
        write_record(args.grain_config, settings.grain_mode)
        print(f'zvfuji: grain mode {settings.grain_mode} written to {args.grain_config}', file=sys.stderr)
    return 0
