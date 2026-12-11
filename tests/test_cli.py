import io
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

from zvfuji.cli import format_card, main
from zvfuji.grain_config import parse_record
from zvfuji.recipe import Recipe
from zvfuji.translate import translate

STEPS = {'shadow_per_step': -2.0, 'highlight_per_step': 3.0, 'color_per_step': 1.12,
         'sony_wb_ln_per_step': {'amber_blue': 0.067, 'green_magenta': 0.0484}}


class FormatCardTest(unittest.TestCase):
    def test_card_lists_custom_tab_camera_menu_and_pending_effects(self):
        recipe = Recipe(name='Test', film='Classic Chrome', shadow=1.0, color=2, grain_strength='Weak',
                        wb_mode='Daylight', wb_red=2, wb_blue=-5)
        card = format_card(recipe, translate(recipe, STEPS))
        self.assertIn('Test (Classic Chrome)', card)
        self.assertIn('Look: Classic Chrome', card)
        self.assertIn('Shadows -2', card)
        self.assertIn('Saturation +2', card)
        self.assertIn('Strength 100%', card)
        self.assertIn('White balance: Daylight, shift A2 G1', card)
        self.assertIn('Grain Weak, Small (mode 1)', card)

    def test_grain_moves_to_the_camera_section_once_the_camera_renders_it(self):
        recipe = Recipe(name='Test', grain_strength='Strong', grain_size='Large')
        card = format_card(recipe, translate(recipe, STEPS), grain_rendered=True)
        self.assertIn('Grain file: Strong Large (mode 4)', card)
        self.assertNotIn('Not rendered', card)

    def test_card_omits_empty_sections(self):
        card = format_card(Recipe(name='Plain'), translate(Recipe(), STEPS))
        self.assertNotIn('Not rendered', card)
        self.assertNotIn('Warnings', card)


class MainTest(unittest.TestCase):
    def run_main(self, text, *options):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'recipe.txt'
            path.write_text(text, encoding='utf-8')
            out, err = io.StringIO(), io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                code = main([str(path), *[o.replace('{dir}', folder) for o in options]])
            self.written = {p.name: p.read_bytes() for p in Path(folder).glob('*.cfg')}
        return code, out.getvalue(), err.getvalue()

    def test_grain_config_option_writes_the_record_the_camera_reads(self):
        code, out, err = self.run_main('Film Simulation: Acros\nGrain Effect: Strong, Small\n',
                                       '--grain-config', '{dir}/zvgrain.cfg')
        self.assertEqual(code, 0)
        self.assertIn('Look: Acros', out)
        self.assertEqual(parse_record(self.written['zvgrain.cfg']), 3)
        self.assertIn('zvgrain.cfg', err)

    def test_no_record_is_written_for_an_invalid_recipe(self):
        code, _, _ = self.run_main('Film Simulation: Kodak Gold\n', '--grain-config', '{dir}/zvgrain.cfg')
        self.assertEqual(code, 2)
        self.assertEqual(self.written, {})

    def test_prints_the_card_for_a_recipe_file(self):
        code, out, _ = self.run_main('Film Simulation: Velvia\nShadow: +1\n')
        self.assertEqual(code, 0)
        self.assertIn('Look: Velvia', out)

    def test_invalid_recipe_exits_with_an_error_message(self):
        code, out, err = self.run_main('Film Simulation: Kodak Gold\n')
        self.assertEqual(code, 2)
        self.assertEqual(out, '')
        self.assertIn('Kodak Gold', err)


if __name__ == '__main__':
    unittest.main()
