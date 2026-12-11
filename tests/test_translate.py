import unittest
from dataclasses import replace

from zvfuji.recipe import Recipe
from zvfuji.translate import load_steps, translate

STEPS = {'shadow_per_step': -2.0, 'highlight_per_step': 3.0, 'color_per_step': 1.12,
         'sony_wb_ln_per_step': {'amber_blue': 0.067, 'green_magenta': 0.0484}}


def custom(recipe, steps=STEPS):
    return translate(recipe, steps).custom


class ToneAndColorTest(unittest.TestCase):
    def test_neutral_provia_keeps_every_slider_at_zero(self):
        settings = translate(Recipe(), STEPS)
        self.assertEqual(settings.look, 'Provia')
        self.assertEqual(settings.custom, {'contrast': 0, 'highlights': 0, 'shadows': 0, 'fade': 0,
                                           'saturation': 0, 'sharpness': 0, 'strength': 10})
        self.assertEqual(settings.warnings, [])

    def test_tone_steps_scale_and_round(self):
        self.assertEqual(custom(Recipe(shadow=1.0))['shadows'], -2)
        self.assertEqual(custom(Recipe(shadow=0.5))['shadows'], -1)
        self.assertEqual(custom(Recipe(highlight=-1.0))['highlights'], -3)

    def test_values_beyond_the_slider_are_clamped_with_a_warning(self):
        settings = translate(Recipe(highlight=4.0), STEPS)
        self.assertEqual(settings.custom['highlights'], 9)
        self.assertTrue(any('Highlight' in w for w in settings.warnings))

    def test_color_maps_to_saturation(self):
        self.assertEqual(custom(Recipe(color=2))['saturation'], 2)
        self.assertEqual(custom(Recipe(color=-4))['saturation'], -4)

    def test_monochrome_ignores_color_and_falls_back_to_acros(self):
        settings = translate(Recipe(film='Monochrome', mono_filter='R', color=3), STEPS)
        self.assertEqual(settings.look, 'Acros')
        self.assertEqual(settings.custom['saturation'], 0)
        self.assertEqual(len(settings.warnings), 2)

    def test_film_names_match_the_bundle(self):
        self.assertEqual(translate(Recipe(film='Classic Negative'), STEPS).look, 'Classic Neg.')
        self.assertEqual(translate(Recipe(film='Pro Neg. Hi'), STEPS).look, 'PRO Neg. Hi')

    def test_sharpness_passes_through(self):
        self.assertEqual(custom(Recipe(sharpness=-3))['sharpness'], -3)


class CameraSettingsTest(unittest.TestCase):
    def test_white_balance_modes(self):
        camera = lambda **kw: translate(Recipe(**kw), STEPS).camera
        self.assertEqual(camera()['white_balance'], 'AWB (priority: Standard)')
        self.assertEqual(camera(wb_mode='Fluorescent 2')['white_balance'], 'Fluor.: Warm White')
        self.assertEqual(camera(wb_mode='Kelvin', wb_kelvin=5550)['white_balance'], 'C.Temp. 5600K')

    def test_kelvin_beyond_sony_range_is_clamped_with_a_warning(self):
        settings = translate(Recipe(wb_mode='Kelvin', wb_kelvin=10000), STEPS)
        self.assertEqual(settings.camera['white_balance'], 'C.Temp. 9900K')
        self.assertEqual(len(settings.warnings), 1)

    def test_red_blue_shift_becomes_amber_blue_and_green_magenta(self):
        self.assertEqual(translate(Recipe(wb_red=2, wb_blue=-5), STEPS).camera['wb_shift'], 'A2 G1')
        self.assertEqual(translate(Recipe(wb_red=-3, wb_blue=-3), STEPS).camera['wb_shift'], 'G1')
        self.assertEqual(translate(Recipe(), STEPS).camera['wb_shift'], '0')

    def test_dynamic_range_and_noise_reduction(self):
        camera = lambda **kw: translate(Recipe(**kw), STEPS).camera
        self.assertEqual(camera(dynamic_range='DR200')['dro'], 'Lv2')
        self.assertEqual(camera(dynamic_range='Auto')['dro'], 'Auto')
        self.assertEqual(camera()['dro'], 'Off')
        self.assertEqual(camera(noise_reduction=-2)['high_iso_nr'], 'Low')
        self.assertEqual(camera(noise_reduction=-4)['high_iso_nr'], 'Off')


class GrainModeTest(unittest.TestCase):
    def test_strength_and_size_map_to_the_five_camera_modes(self):
        def mode(strength, size='Small'):
            return translate(replace(Recipe(), grain_strength=strength, grain_size=size), STEPS).grain_mode
        self.assertEqual(mode('Off'), 0)
        self.assertEqual(mode('Off', 'Large'), 0)
        self.assertEqual(mode('Weak'), 1)
        self.assertEqual(mode('Weak', 'Large'), 2)
        self.assertEqual(mode('Strong'), 3)
        self.assertEqual(mode('Strong', 'Large'), 4)


class PendingFeaturesTest(unittest.TestCase):
    def test_lists_effects_the_camera_cannot_render_yet(self):
        recipe = replace(Recipe(), grain_strength='Weak', color_chrome='Strong', clarity=3)
        pending = translate(recipe, STEPS).pending
        self.assertEqual(len(pending), 2)
        self.assertFalse(any('Grain' in p for p in pending), 'grain is a mode now, placed by the card')


class CalibrationDataTest(unittest.TestCase):
    def test_bundled_steps_have_the_documented_signs(self):
        steps = load_steps()
        self.assertLess(steps['shadow_per_step'], 0)
        self.assertGreater(steps['highlight_per_step'], 0)
        self.assertGreater(steps['color_per_step'], 0)


if __name__ == '__main__':
    unittest.main()
