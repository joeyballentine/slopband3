"""Tests for portable_drive.py: python tools/test_portable_drive.py"""

import contextlib
import io
import os
import tempfile
import tomllib
import unittest
from unittest import mock

import portable_drive


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


class DriveSettings(unittest.TestCase):
    def test_folders_are_the_drives_and_the_rest_is_kept(self):
        settings = tomllib.loads(portable_drive.drive_settings(
            '# comment\ngame_data_root = "E:/game"\ncontent_folders = "E:/DLC"\n'
            'user_data_root = "D:/saves"\ncache_root = "D:/cache"\nfullscreen = true\n'
            '[table]\nkey = 1\n'))
        self.assertEqual(settings, {
            "game_data_root": "assets", "content_folders": "../Songs",
            "user_data_root": "user_data", "fullscreen": True, "table": {"key": 1}})


class Update(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.repo = os.path.join(temp.name, "repo")
        self.build = os.path.join(self.repo, "build")
        self.drive = os.path.join(temp.name, "drive")
        self.game = os.path.join(self.drive, "Game")
        os.makedirs(self.drive)
        write(os.path.join(self.build, "band3.exe"), "first")
        write(os.path.join(self.build, "rexruntime.dll"), "library")
        write(os.path.join(self.build, "band3.toml"), 'game_data_root = "E:/game"\nlang = "eng"\n')
        write(os.path.join(self.repo, "assets", "gen", "main.ark"), "ark")
        runtime = os.path.join(self.repo, "crt", "msvcp140.dll")
        write(runtime, "runtime")
        for patch in (mock.patch.object(portable_drive, "REPO", self.repo),
                      mock.patch.object(portable_drive, "runtime_libraries", lambda: [runtime])):
            patch.start()
            self.addCleanup(patch.stop)

    def update(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            portable_drive.main([self.drive, "--build-dir", "build"])
        return out.getvalue()

    def test_sets_up_an_empty_drive(self):
        self.update()
        self.assertEqual(read(os.path.join(self.game, "band3.exe")), "first")
        self.assertEqual(read(os.path.join(self.game, "msvcp140.dll")), "runtime")
        self.assertEqual(read(os.path.join(self.game, "assets", "gen", "main.ark")), "ark")
        self.assertTrue(os.path.isfile(os.path.join(self.drive, "Play Rock Band 3.cmd")))
        self.assertTrue(os.path.isfile(os.path.join(self.game, "autolaunch.ps1")))
        self.assertTrue(os.path.isdir(os.path.join(self.drive, "Songs")))

    def test_an_update_brings_the_new_build_and_keeps_saves_settings_and_songs(self):
        self.update()
        kept = {os.path.join(self.game, "band3.toml"): "drive settings",
                os.path.join(self.game, "user_data", "save"): "progress",
                os.path.join(self.drive, "Songs", "song"): "notes"}
        for path, text in kept.items():
            write(path, text)
        write(os.path.join(self.build, "band3.exe"), "second build")
        self.update()
        self.assertEqual(read(os.path.join(self.game, "band3.exe")), "second build")
        for path, text in kept.items():
            self.assertEqual(read(path), text)

    def test_unchanged_files_are_not_copied_again(self):
        self.update()
        self.assertNotIn(self.game, self.update())


if __name__ == "__main__":
    unittest.main()
