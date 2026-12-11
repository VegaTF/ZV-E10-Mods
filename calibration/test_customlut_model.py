import unittest

from customlut_model import (
    PIVOT,
    saturation_gain,
    tone_curve,
    tone_ordinate,
    zone_lift,
)


class ToneOrdinateTest(unittest.TestCase):
    def test_neutral_sliders_keep_identity(self):
        for x in (0, 100, PIVOT, 800, 1023):
            self.assertEqual(tone_ordinate(x, low=0, high=0, floor=0), x)

    def test_pivot_never_moves(self):
        for value in (-9, 9):
            self.assertEqual(tone_ordinate(PIVOT, low=value, high=value, floor=0), PIVOT)

    def test_shadow_lift_matches_firmware_integer_math(self):
        # x=235: (235*236)>>8 = 216; 216*low>>4 with low=-1 -> floor(-13.5) = -14; y = 235 + 14
        self.assertEqual(tone_ordinate(235, low=-1, high=0, floor=0), 249)

    def test_highlight_push_matches_firmware_integer_math(self):
        # x=747: ((747-471)*(1023-747))>>8 = 297; 297*1>>4 = 18; y = 747 + 18
        self.assertEqual(tone_ordinate(747, low=0, high=1, floor=0), 765)

    def test_output_is_clamped(self):
        self.assertEqual(tone_ordinate(1000, low=0, high=9, floor=0), 1023)

    def test_fade_floor_raises_black(self):
        self.assertEqual(tone_ordinate(0, low=0, high=0, floor=162), 162)
        self.assertEqual(tone_ordinate(1023, low=0, high=0, floor=162), 1023)


class SliderMappingTest(unittest.TestCase):
    def test_shadows_slider_lifts_dark_tones(self):
        curve = tone_curve(shadows=3)
        self.assertGreater(curve[235], 235)
        self.assertEqual(curve[900], 900)

    def test_highlights_slider_brightens_light_tones(self):
        curve = tone_curve(highlights=3)
        self.assertGreater(curve[747], 747)
        self.assertEqual(curve[200], 200)

    def test_contrast_darkens_shadows_and_brightens_highlights(self):
        curve = tone_curve(contrast=2)
        self.assertLess(curve[235], 235)
        self.assertGreater(curve[747], 747)

    def test_zone_lift_reports_mean_change_per_zone(self):
        lift = zone_lift(tone_curve(shadows=1))
        self.assertGreater(lift['shadows'], 0)
        self.assertEqual(lift['highlights'], 0)


class SaturationTest(unittest.TestCase):
    def test_neutral_saturation_is_unity(self):
        self.assertEqual(saturation_gain(0), 1.0)

    def test_each_step_is_one_sixteenth(self):
        self.assertAlmostEqual(saturation_gain(4), 1.25)
        self.assertAlmostEqual(saturation_gain(-9), 1 - 9 / 16)


if __name__ == '__main__':
    unittest.main()
