import math
import unittest

from fit_fuji_steps import (
    MID_LUMA,
    dr200_reference,
    hardware_gain,
    fit_slider,
    slider_delta,
    saturation_per_step,
    slope_through_origin,
    wb_steps_from_gains,
    zone_points,
)


class SliderDeltaTest(unittest.TestCase):
    def test_shadow_delta_peaks_in_deep_shadows_and_vanishes_at_mid(self):
        self.assertAlmostEqual(slider_delta('shadows', MID_LUMA, 1), 0, places=3)
        self.assertGreater(slider_delta('shadows', 0.23, 1), slider_delta('shadows', 0.40, 1))

    def test_highlight_delta_is_zero_below_mid(self):
        self.assertEqual(slider_delta('highlights', 0.30, 5), 0)
        self.assertGreater(slider_delta('highlights', 0.73, 1), 0)


class FitSliderTest(unittest.TestCase):
    def test_recovers_known_slider_value_from_exact_points(self):
        points = [(y, slider_delta('shadows', y, -2.5)) for y in (0.1, 0.2, 0.3, 0.4)]
        value, rms = fit_slider('shadows', points)
        self.assertAlmostEqual(value, -2.5, places=6)
        self.assertAlmostEqual(rms, 0, places=9)

    def test_rms_reports_shape_mismatch(self):
        points = [(0.1, 0.02), (0.2, -0.02)]
        _, rms = fit_slider('shadows', points)
        self.assertGreater(rms, 0.01)


class ZonePointsTest(unittest.TestCase):
    def test_splits_deltas_by_reference_luma_and_skips_gaps(self):
        reference = [0.10, 0.30, 0.46, 0.70, 0.99]
        sample = [0.08, None, 0.46, 0.75, 0.99]
        self.assertEqual(zone_points('shadows', reference, sample), [(0.10, -0.02)])
        self.assertEqual(zone_points('highlights', reference, sample), [(0.70, 0.05)])


class Dr200ReferenceTest(unittest.TestCase):
    def test_keeps_shadows_and_stretches_highlights_by_one_stop(self):
        grid = [-1.0, 0.0, 1.0, 2.0, 3.0]
        base = [0.30, 0.46, 0.65, 0.85, 0.99]
        ref = dr200_reference(grid, base, white_ev=2.0)
        self.assertEqual(ref[:2], base[:2])
        self.assertAlmostEqual(ref[4], 0.85)
        self.assertLess(ref[2], base[2])


class HardwareGainTest(unittest.TestCase):
    def test_recovers_how_much_stronger_the_camera_applies_a_slider(self):
        before = [0.10, 0.20, 0.30, 0.40, 0.70]
        after = [y + 1.25 * slider_delta('shadows', y, -4) for y in before]
        self.assertAlmostEqual(hardware_gain('shadows', -4, before, after), 1.25, places=3)

    def test_wb_step_from_camera_gains(self):
        steps = wb_steps_from_gains([2000, 1024, 2000], [2000 * 1.1, 1024, 2000 / 1.1], amber=1, green=0)
        self.assertAlmostEqual(steps['amber_blue'], 2 * math.log(1.1))


class SaturationStepTest(unittest.TestCase):
    def test_fuji_color_step_in_slider_units_from_measured_chroma_gain(self):
        self.assertAlmostEqual(saturation_per_step(fuji_chroma_per_step=0.07, chroma_ratio=1.28, slider=4), 1.0)


class SlopeTest(unittest.TestCase):
    def test_least_squares_slope_through_origin(self):
        self.assertAlmostEqual(slope_through_origin([(1, -1.5), (-2, 3.8)]), (-1.5 - 7.6) / 5)


if __name__ == '__main__':
    unittest.main()
