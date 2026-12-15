#!/usr/bin/env python3
"""Tests for the Python tools that need no VM. Run: python3 ci/test_tools.py"""
import importlib.machinery
import importlib.util
import os
import struct
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
TOP = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


def load(path):
    """Import a script by its path, whatever its file name."""
    name = os.path.basename(path).replace("-", "_").replace(".py", "")
    loader = importlib.machinery.SourceFileLoader(name, os.path.join(TOP, path))
    module = importlib.util.module_from_spec(
        importlib.util.spec_from_loader(name, loader))
    loader.exec_module(module)
    return module


screenshot = load("ci/screenshot.py")
weather = load("distro/perkinsos-weather")
status = load("distro/perkinsos-status")
add_apps = load("distro/perkinsos-add-apps")
cursors = load("distro/theme/make-cursors.py")


class Screenshot(unittest.TestCase):
    def test_rows_with_and_without_padding(self):
        for width in (1024, 1821, 1822, 1823):
            for padding in (0, -(width * 3) % 4):
                rows = [os.urandom(width * 3) for _ in range(4)]
                with tempfile.NamedTemporaryFile() as f:
                    f.write(b"P6\n%d 4\n255\n" % width)
                    f.write(b"".join(r + b"\0" * padding for r in rows))
                    f.flush()
                    self.assertEqual(screenshot.read_ppm(f.name),
                                     (width, 4, b"".join(rows)))

    def test_first_pixels_that_look_like_spaces(self):
        with tempfile.NamedTemporaryFile() as f:
            f.write(b"P6\n4 1\n255\n" + b" \n\t" * 4)
            f.flush()
            self.assertEqual(screenshot.read_ppm(f.name), (4, 1, b" \n\t" * 4))


class Weather(unittest.TestCase):
    reply = {"current": {
        "time": 1795600000, "cloud_cover": 75, "precipitation": 0.2,
        "wind_speed_10m": 18.4, "wind_direction_10m": 250,
        "temperature_2m": -3.5, "is_day": 1, "weather_code": 61}}

    def config(self, text):
        with tempfile.NamedTemporaryFile("w") as f:
            f.write(text)
            f.flush()
            return weather.read_config(f.name)

    def test_config_is_rounded(self):
        self.assertEqual(
            self.config("# home\nlatitude = 12.3456\nlongitude=-98.7654\n"),
            (12.3, -98.8))

    def test_bad_config(self):
        for text in ("", "latitude=1\n", "latitude=91\nlongitude=0\n",
                     "latitude=nan\nlongitude=0\n", "latitude=x\nlongitude=0\n"):
            with self.assertRaises((KeyError, ValueError)):
                self.config(text)

    def test_lines(self):
        self.assertEqual(weather.to_lines(self.reply).splitlines(), [
            "time=1795600000", "cloud_cover=75", "rain=0.2", "wind=18.4",
            "wind_from=250", "temperature=-3.5", "is_day=1",
            "weather_code=61"])

    def test_bad_replies(self):
        for bad in ("nan", "x\ny=1", None):
            reply = {"current": dict(self.reply["current"], cloud_cover=bad)}
            with self.assertRaises((TypeError, ValueError)):
                weather.to_lines(reply)
        with self.assertRaises(KeyError):
            weather.to_lines({"error": True})


class Status(unittest.TestCase):
    def test_outside_text_stays_on_one_line(self):
        self.assertEqual(status.clean("A\nplaying=no\x00\x1b[31m"),
                         "A playing=no [31m")
        self.assertEqual(status.clean("\u591c\u306b  x\u2028y"),
                         "\u591c\u306b x y")
        self.assertEqual(len(status.clean("x" * 500)), 60)

    def test_which_player(self):
        choose = status.choose_player
        self.assertEqual(choose({}, "a"), "")
        self.assertEqual(choose({"a": "Paused", "b": "Playing"}, "a"), "b")
        self.assertEqual(choose({"a": "Playing", "b": "Playing"}, "b"), "b")
        self.assertEqual(choose({"a": "Paused", "b": "Paused"}, "b"), "b")

    def test_airplane(self):
        with tempfile.TemporaryDirectory() as root:
            self.assertFalse(status.airplane(root))  # no radios at all
            for name, soft in (("rfkill0", "1"), ("rfkill1", "0")):
                os.mkdir(os.path.join(root, name))
                with open(os.path.join(root, name, "soft"), "w") as f:
                    f.write(soft + "\n")
            self.assertFalse(status.airplane(root))
            with open(os.path.join(root, "rfkill1", "soft"), "w") as f:
                f.write("1\n")
            self.assertTrue(status.airplane(root))


class AddApps(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.bin, self.own, self.system = (
            os.path.join(work.name, n) for n in ("bin", "own", "system"))
        self.offered = os.path.join(work.name, "state", "offered")
        os.mkdir(self.bin)
        os.mkdir(self.system)

    def install(self, name, mode=0o755):
        path = os.path.join(self.bin, name)
        with open(path, "w") as f:
            f.write("#!/bin/sh\n")
        os.chmod(path, mode)

    def update(self):
        return add_apps.update(self.bin, self.own, [self.system], self.offered)

    def test_added_once_and_removed_with_the_command(self):
        self.install("claude")
        self.assertEqual(self.update(), (["claude"], []))
        self.assertEqual(self.update(), ([], []))
        with open(os.path.join(self.own, "claude.desktop")) as f:
            self.assertIn("Name=Claude\n", f.read())
        os.remove(os.path.join(self.bin, "claude"))
        self.assertEqual(self.update(), ([], ["claude"]))
        self.assertEqual(os.listdir(self.own), [])
        self.install("claude")
        self.assertEqual(self.update(), (["claude"], []))

    def test_a_deleted_entry_stays_away(self):
        self.install("claude")
        self.update()
        os.remove(os.path.join(self.own, "claude.desktop"))
        self.assertEqual(self.update(), ([], []))

    def test_leaves_other_entries_alone(self):
        os.mkdir(self.own)
        for folder, name, command in ((self.own, "mine", "/x/bin/tool %U"),
                                      (self.system, "editor", "editor")):
            with open(os.path.join(folder, name + ".desktop"), "w") as f:
                f.write(f"[Desktop Entry]\nExec={command}\n")
        self.install("tool")
        self.install("editor")
        self.assertEqual(self.update(), ([], []))
        self.assertEqual(os.listdir(self.own), ["mine.desktop"])

    def test_only_plain_names_that_can_run(self):
        self.install("notes.txt", 0o644)
        self.install("a;reboot")
        self.install("two words")
        self.install("-flag")
        os.symlink("/nowhere", os.path.join(self.bin, "broken"))
        self.assertEqual(self.update(), ([], []))


class Cursors(unittest.TestCase):
    def test_file_layout(self):
        data = cursors.xcursor([cursors.ARROW], 3, 2)
        magic, header, _, count = struct.unpack_from("<4sIII", data)
        self.assertEqual((magic, header, count), (b"Xcur", 16, len(cursors.SIZES)))
        end = 0
        for i, size in enumerate(cursors.SIZES):
            kind, nominal, at = struct.unpack_from("<III", data, 16 + 12 * i)
            chunk = struct.unpack_from("<IIIIIIIII", data, at)
            self.assertEqual(chunk[1:3], (kind, nominal))
            self.assertEqual(chunk[4:6], (size, size))
            self.assertTrue(chunk[6] < size and chunk[7] < size)
            end = at + 36 + size * size * 4
        self.assertEqual(end, len(data))


if __name__ == "__main__":
    unittest.main()
