"""portable_drive: puts a Windows build of band3 on a USB drive, or updates the one there.

  python tools/portable_drive.py            the drive that already has band3 on it
  python tools/portable_drive.py H:         a drive to set up, or that one to update
  python tools/portable_drive.py --build-dir out/build/win-amd64-debug

Build first: this copies what the build folder holds. On the drive:

  Play Rock Band 3.cmd, Turn on auto-launch.cmd, Turn off auto-launch.cmd
  Songs/            DLC and custom songs, which this leaves alone
  Game/             band3.exe, its libraries and the Visual C++ runtime, so a PC
                    without the redistributable can run it
  Game/assets/      the game files, from the repository's assets folder
  Game/user_data/   saves and profiles, which this leaves alone
  Game/band3.toml   the build folder's settings, with the folders above. Only
                    written when it isn't there, so the drive keeps its own

Only files that changed are copied. Standard library only.
"""

import argparse
import glob
import os
import re
import shutil
import string
import sys

import package

REPO = package.REPO
DRIVE_FILES = os.path.join(REPO, "tools", "portable_drive")
RUNTIME = os.path.join("Microsoft Visual Studio", "*", "*", "VC", "Redist", "MSVC", "*", "x64",
                       "Microsoft.VC*.CRT")
FOLDERS = {
    "game_data_root": "assets",
    "content_folders": "../Songs",
    "user_data_root": "user_data",
}
# FAT32 keeps times to 2 seconds
TIME_SLACK = 2


def find_drive():
    """The one drive with band3 on it."""
    found = [f"{letter}:\\" for letter in string.ascii_uppercase
             if os.path.isfile(f"{letter}:\\Game\\band3.exe")]
    if len(found) != 1:
        sys.exit("no drive has band3 on it: name one, such as H:" if not found
                 else f"{', '.join(found)} have band3 on them: name one")
    return found[0]


def runtime_libraries():
    """The newest Visual C++ runtime's DLLs that Visual Studio has to redistribute."""
    folders = [f for root in ("ProgramFiles", "ProgramFiles(x86)") if root in os.environ
               for f in glob.glob(os.path.join(os.environ[root], RUNTIME))]
    if not folders:
        sys.exit("no Visual C++ runtime in Visual Studio's Redist folder")

    def version(folder):
        return [int(n) for n in os.path.basename(os.path.dirname(os.path.dirname(folder))).split(".")]
    return glob.glob(os.path.join(max(folders, key=version), "*.dll"))


def drive_settings(text):
    """band3.toml's text with the drive's folders in place of the PC's."""
    lines = [line for line in text.splitlines()
             if not re.match(rf"\s*({'|'.join(FOLDERS)}|cache_root)\s*=", line)]
    # ahead of any [table], where these keys would be the table's
    return "\n".join([f'{key} = "{folder}"' for key, folder in FOLDERS.items()] + lines) + "\n"


def differs(source, target):
    if not os.path.isfile(target):
        return True
    a, b = os.stat(source), os.stat(target)
    return a.st_size != b.st_size or abs(a.st_mtime - b.st_mtime) > TIME_SLACK


def copy(source, target):
    """Copies a changed file, whole or not at all."""
    if not differs(source, target):
        return
    os.makedirs(os.path.dirname(target), exist_ok=True)
    print(f"  {target}")
    part = target + ".part"
    shutil.copy2(source, part)
    os.replace(part, target)


def main(argv):
    p = argparse.ArgumentParser(description="Put band3 on a USB drive, or update it there.")
    p.add_argument("drive", nargs="?", help="such as H: (default: the drive with band3 on it)")
    p.add_argument("--build-dir", default=package.DEFAULT_BUILD,
                   help="the build folder, relative to the repository "
                        f"(default {package.DEFAULT_BUILD})")
    args = p.parse_args(argv)

    root = args.drive.rstrip("\\/") + os.sep if args.drive else find_drive()
    if not os.path.isdir(root):
        sys.exit(f"no drive {root}")
    build_dir = os.path.join(REPO, args.build_dir)
    files, windows = package.binaries(build_dir)
    if not windows:
        sys.exit(f"{build_dir} isn't a Windows build")

    game = os.path.join(root, "Game")
    exe = os.path.join(game, "band3.exe")
    if os.path.isfile(exe):
        try:
            open(exe, "r+b").close()
        except PermissionError:
            sys.exit(f"{exe} is running: quit the game first")

    print(f"Updating {root}")
    for library in runtime_libraries():
        copy(library, os.path.join(game, os.path.basename(library)))
    for name in files:
        copy(os.path.join(build_dir, name), os.path.join(game, name))
    assets = os.path.join(REPO, "assets")
    for folder, _, names in os.walk(assets):
        for name in names:
            source = os.path.join(folder, name)
            copy(source, os.path.join(game, "assets", os.path.relpath(source, assets)))
    for name in os.listdir(DRIVE_FILES):
        copy(os.path.join(DRIVE_FILES, name),
             os.path.join(root if name.endswith(".cmd") else game, name))
    os.makedirs(os.path.join(root, "Songs"), exist_ok=True)

    settings = os.path.join(game, "band3.toml")
    if not os.path.isfile(settings):
        ours = os.path.join(build_dir, "band3.toml")
        text = ""
        if os.path.isfile(ours):
            with open(ours, encoding="utf-8") as f:
                text = f.read()
        with open(settings, "w", encoding="utf-8", newline="\n") as f:
            f.write(drive_settings(text))
        print(f"  {settings}")
    print("Done. Eject the drive before unplugging it.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
