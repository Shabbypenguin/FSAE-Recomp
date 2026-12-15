import unittest
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from filter_capture import measure_row_metrics, source_row_brightness_stats


class FilterCaptureMetricsTests(unittest.TestCase):
    def test_alternation_and_eight_row_band_deviation(self):
        rows = np.array([100.0, 150.0] * 8)
        alternation, banding = measure_row_metrics(rows)
        self.assertAlmostEqual(alternation, 0.4)
        self.assertAlmostEqual(banding, 0.0)

    def test_constant_rows_have_no_alternation_or_banding(self):
        alternation, banding = measure_row_metrics(np.full(32, 120.0))
        self.assertEqual(alternation, 0.0)
        self.assertEqual(banding, 0.0)

    def test_integrated_profile_has_phase_invariant_source_row_average(self):
        for scale in (2.0, 2.06, 2.25, 2.5, 2.9, 3.0, 3.3):
            mean, relative_spread = source_row_brightness_stats(scale)
            self.assertGreater(mean, 0.0)
            self.assertLess(relative_spread, 0.001, msg=f"scale {scale:g}")


if __name__ == "__main__":
    unittest.main()
