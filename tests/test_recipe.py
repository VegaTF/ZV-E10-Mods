import unittest

from zvfuji.recipe import Recipe, RecipeError, parse_recipe

KODACHROME = """Kodachrome 64
Film Simulation: Classic Chrome
Dynamic Range: DR200
Grain Effect: Weak, Small
Color Chrome Effect: Strong
Color Chrome FX Blue: Off
White Balance: Daylight, +2 Red & -5 Blue
Highlight: 0
Shadow: +0.5
Color: +2
Sharpness: +1
High ISO NR: -4
Clarity: +3
ISO: Auto, up to ISO 6400
Exposure Compensation: 0 to +1/3 (typically)
"""


class ParseRecipeTest(unittest.TestCase):
    def test_parses_a_fuji_x_weekly_card(self):
        recipe = parse_recipe(KODACHROME)
        self.assertEqual(recipe, Recipe(
            name='Kodachrome 64', film='Classic Chrome', dynamic_range='DR200',
            grain_strength='Weak', grain_size='Small', color_chrome='Strong', fx_blue='Off',
            wb_mode='Daylight', wb_kelvin=None, wb_red=2, wb_blue=-5,
            highlight=0.0, shadow=0.5, color=2, sharpness=1, noise_reduction=-4, clarity=3,
            exposure='0 to +1/3 (typically)',
        ))

    def test_first_line_film_name_and_kelvin_white_balance(self):
        recipe = parse_recipe('Classic Negative\nWhite Balance: 5500K, -1 Red & +3 Blue\nTone Curve: H-1.5 S+2\n')
        self.assertEqual(recipe.film, 'Classic Negative')
        self.assertEqual((recipe.wb_mode, recipe.wb_kelvin, recipe.wb_red, recipe.wb_blue), ('Kelvin', 5500, -1, 3))
        self.assertEqual((recipe.highlight, recipe.shadow), (-1.5, 2.0))

    def test_film_aliases_and_auto_white_priority(self):
        recipe = parse_recipe('Film Simulation: Classic Neg.\nWhite Balance: Auto White Priority, 0 Red & 0 Blue\n')
        self.assertEqual(recipe.film, 'Classic Negative')
        self.assertEqual(recipe.wb_mode, 'Auto White Priority')

    def test_defaults_when_fields_are_missing(self):
        recipe = parse_recipe('Film Simulation: Velvia\n')
        self.assertEqual((recipe.dynamic_range, recipe.grain_strength, recipe.wb_mode), ('DR100', 'Off', 'Auto'))
        self.assertEqual(recipe.name, 'Velvia')

    def test_rejects_unknown_film(self):
        with self.assertRaises(RecipeError):
            parse_recipe('Film Simulation: Kodak Gold\n')

    def test_rejects_out_of_range_values(self):
        with self.assertRaises(RecipeError):
            parse_recipe('Film Simulation: Provia\nHighlight: +5\n')
        with self.assertRaises(RecipeError):
            parse_recipe('Film Simulation: Provia\nShadow: +1.3\n')


if __name__ == '__main__':
    unittest.main()
