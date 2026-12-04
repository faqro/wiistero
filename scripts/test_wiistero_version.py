#!/usr/bin/env python3
"""Tests for wiistero_version.py (python scripts/test_wiistero_version.py)."""
import unittest

import wiistero_version as w


class VersionTests(unittest.TestCase):
    def test_ordering(self):
        ordered = ["0.27.0a3", "0.27.0b1", "0.27.0rc1", "0.27.0r1", "0.27.0r5", "0.27.0r5-p1", "0.28.0a1"]
        for lower, higher in zip(ordered, ordered[1:]):
            self.assertEqual(w.compare(lower, higher), -1, f"{lower} < {higher}")
        self.assertEqual(w.compare("v0.27.0r5", "0.27.0r5"), 0)

    def test_numeric_not_lexical(self):
        self.assertEqual(w.compare("0.27.0r10", "0.27.0r9"), 1)

    def test_latest_ignores_prereleases_unless_asked(self):
        tags = ["v0.27.0a3", "v0.27.0r1", "v0.27.0r2-p1", "v0.28.0a1", "latest", "v1"]
        self.assertEqual(w.latest(tags), "v0.27.0r2-p1")
        self.assertEqual(w.latest(tags, include_pre=True), "v0.28.0a1")
        self.assertIsNone(w.latest(["v0.27.0a3"]))

    def test_semver_mapping(self):
        self.assertEqual(w.Version("0.27.0r5").semver(), "0.27.5")
        self.assertEqual(w.Version("0.27.1r2").semver(), "0.27.1002")
        self.assertEqual(w.Version("0.27.0a3").semver(), "0.27.0-alpha.3")
        self.assertEqual(w.Version("0.27.0rc2").semver(), "0.27.0-rc.2")

    def test_rejects_other_shapes(self):
        for bad in ["0.27.0", "0.27", "0.27.0x1", "v0.27.0r", "0.27.0r5-p"]:
            with self.assertRaises(ValueError):
                w.Version(bad)


if __name__ == "__main__":
    unittest.main()
