"""CPU translation of upt04_local_light_proposal.slang, not a shader execution.

Use local fixture coordinates (front z=0, rear z=-depth) and Python doubles.
Compare projected sampling and shifted replay with independent rear-plane rays.
Run with python -B tools/pt-baseline/RectFixtureProjectionTest.py.
"""

from collections import Counter
from math import dist, isclose
from random import Random
import unittest


def project(p, half, depth):
    """Upt04ProjectAperture in a fixture-local basis."""
    h = p[2]
    if h <= 1e-5:
        return None
    t = h / (h + depth)
    shift = [x * (depth / (h + depth)) for x in p[:2]]
    lo = [max(-a, s - t * a) for a, s in zip(half, shift)]
    hi = [min(a, s + t * a) for a, s in zip(half, shift)]
    if any(x >= y for x, y in zip(lo, hi)):
        return None
    return lo, hi, 1 / ((hi[0] - lo[0]) * (hi[1] - lo[1]))


def replay(p, q, aperture):
    """Upt04RectangleAreaPdf including the front-endpoint round-off margin."""
    if not aperture:
        return 0.0
    lo, hi, pdf = aperture
    eps = 4e-7 * max(1.0, *map(abs, q))
    if abs(q[2]) > eps or any(x < a - eps or x > b + eps for x, a, b in zip(q, lo, hi)):
        return 0.0
    r = dist(p, q)
    return pdf if r > 0.01 and p[2] - q[2] > 1e-6 * r else 0.0


def rear_hit(p, q, depth):
    """Intersect the ray P -> Q with the rear plane, without projection bounds."""
    scale = (-depth - p[2]) / (q[2] - p[2])
    return (p[0] + scale * (q[0] - p[0]), p[1] + scale * (q[1] - p[1]), -depth)


def rear_area(p, half, depth):
    if p[2] <= 1e-5:
        return 0.0
    lower = rear_hit(p, (-half[0], -half[1], 0.0), depth)
    upper = rear_hit(p, (*half, 0.0), depth)
    spans = [max(0.0, min(b, a) - max(l, -a)) for l, b, a in zip(lower, upper, half)]
    return spans[0] * spans[1]


class RectFixtureProjectionTests(unittest.TestCase):
    def test_boundaries(self):
        half = (1.0, 2.0)
        for z in (-5.0, 0.0, 1e-5):
            self.assertIsNone(project((0, 0, z), half, 1))
        self.assertIsNone(project((3, 0, 1), half, 1))  # Touching edges, zero area
        flat = project((0, 0, 2), half, 0)
        self.assertEqual(flat[2], 1 / 8)
        self.assertEqual(replay((0, 0, 2), (0, 0, -0.1), flat), 0)
        self.assertEqual(replay((0, 0, 2), (1.1, 0, 0), flat), 0)
        self.assertEqual(replay((0, 0, 0.005), (0, 0, 0), flat), 0)
        self.assertEqual(replay((1000, 0, 0.0001), (0, 0, 0), flat), 0)
        # A valid stored front point leaves the rear panel at the new receiver.
        self.assertEqual(replay((0, 0, 1), (0, 0, 0), project((0, 0, 1), half, 1)), 0.5)
        self.assertEqual(replay((2, 0, 1), (0, 0, 0), project((2, 0, 1), half, 1)), 0)

    def test_sample_and_replay(self):
        rng = Random(0xA11CE)
        counts = Counter()
        worst_error = 0.0
        for i in range(100_000):
            half = (rng.uniform(0.5, 64), rng.uniform(0.5, 64))
            d = 0.0 if i % 5 == 0 else rng.uniform(0.01, 24)
            h = rng.uniform(0.05, 128)
            p = (rng.uniform(-6, 6) * half[0], rng.uniform(-6, 6) * half[1], h)
            aperture = project(p, half, d)
            area = rear_area(p, half, d)
            self.assertEqual(bool(aperture), area > 0, i)
            if not aperture:
                counts["empty"] += 1
                continue
            full = 4 * half[0] * half[1]
            counts["flush" if d == 0 else "clipped" if area < full * (1 - 1e-12) else "full"] += 1
            lo, hi, area_pdf = aperture
            q = tuple(a + rng.random() * (b - a) for a, b in zip(lo, hi)) + (0.0,)
            self.assertEqual(replay(p, q, aperture), area_pdf, i)
            selection = rng.uniform(0.001, 1.0)
            moved = (rng.uniform(-8, 8) * half[0], rng.uniform(-8, 8) * half[1], h * 0.75)
            for viewer, support, rear in ((p, aperture, area), (moved, project(moved, half, d),
                                                               rear_area(moved, half, d))):
                hit = rear_hit(viewer, q, d)
                inside = rear > 0 and all(abs(x) <= a for x, a in zip(hit, half))
                pdf = replay(viewer, q, support)
                self.assertEqual(bool(pdf), inside, i)
                if viewer == moved:
                    counts["shift_kept" if inside else "shift_rejected"] += 1
                if not inside:
                    continue
                # Independent Jacobians on the front and rear, same identity mass.
                front_pdf = selection * pdf * dist(viewer, q) ** 3 / viewer[2]
                rear_pdf = selection * dist(viewer, hit) ** 3 / ((viewer[2] + d) * rear)
                worst_error = max(worst_error, abs(front_pdf / rear_pdf - 1))
                self.assertTrue(isclose(front_pdf, rear_pdf, rel_tol=1e-8), i)
                counts["pdf_checks"] += 1
        for key in ("empty", "flush", "full", "clipped", "shift_kept", "shift_rejected"):
            self.assertGreater(counts[key], 1000, key)
        print(f"100000 cases {dict(counts)}, max relative PDF error {worst_error:.3g}")


if __name__ == "__main__":
    unittest.main()