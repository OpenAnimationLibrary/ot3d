"""Check the assets shipped for the OT3D 3D Library without starting the app."""

import hashlib
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[3]
APP = ROOT / "toonz/sources/toonz"
TANK = ROOT / "stuff/library/3d/Sets/BadgerTank"


class LibraryTest(unittest.TestCase):
    def test_resources(self):
        resources = {e.text for e in ET.parse(APP / "toonz.qrc").iter("file")}
        for name in ("Cube", "Sphere", "Cylinder", "Cone"):
            model = f"primitives/{name}.glb"
            self.assertIn(model, resources)
            self.assertTrue((APP / model).is_file())
        self.assertIn("3dlibrary/BadgerTank.txt", resources)

    def test_tank_copy(self):
        files = (APP / "3dlibrary/BadgerTank.txt").read_text().splitlines()
        self.assertCountEqual(files, (p.relative_to(TANK).as_posix()
                                     for p in TANK.rglob("*") if p.is_file()))
        scene = ET.parse(TANK / "BadgerTank.tnz")
        self.assertIsNone(scene.find("history"))
        self.assertEqual(scene.getroot().get("framecount"), "42")
        for path in scene.iter("path"):
            self.assertTrue(path.text.strip().strip('"').startswith("$scenefolder"),
                            path.text)

        # Only frames actually exposed in the shot are distributed. A cell
        # stores the run length before its level and the first ID and step after.
        required = {"BadgerTank.tnz"}
        levels = {}
        for level in scene.findall("./levelSet/levels/*"):
            path = level.findtext("path").strip().strip('"').replace("\\\\", "/")
            name = path.split("/", 1)[1]
            levels[level.get("id")] = name
            if not name.endswith("..png"):
                required.add(name)
            if name.endswith(".tlv"):
                required.add(name[:-4] + ".tpl")

        for cell in scene.iter("cell"):
            name = levels[cell[0].get("id")]
            if not name.endswith("..png"):
                continue
            _, count = map(int, cell.text.split())
            first, step = map(int, cell[0].tail.split())
            for frame in range(count):
                number = first + frame * step
                required.add(name.replace("..png", f".{number:04d}.png"))
        self.assertEqual(required, set(files))

        # A line-ending conversion of the .mdl would silently invalidate paint.
        model = (TANK / "extras/Badger.mdl").read_bytes()
        revision = scene.findtext(".//paintSurface").split()[1]
        self.assertEqual(hashlib.sha256(model).hexdigest(), revision)
        column = scene.find(".//levelColumn[amBoneAnimation]")
        self.assertEqual(column.findtext("status").strip(), "0")


if __name__ == "__main__":
    unittest.main()
