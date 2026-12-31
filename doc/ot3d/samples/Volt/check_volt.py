"""Check Volt's two-point splines and rig before testing in Animation:Master.

This checks the specific layout of the Volt sample. General A:M files also
support other spline layouts, custom bias, hooks and weighted assignments.
"""

import math
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

HERE = Path(__file__).resolve().parent


def properties(node):
    # A named field can occur on either side of a nested section.
    result = {}
    for text in [node.text] + [child.tail for child in node]:
        for line in (text or "").splitlines():
            if "=" in line:
                name, value = line.split("=", 1)
                result[name] = value
    return result


class VoltTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.walk = ET.parse(HERE / "Walk.prj")
        cls.model = cls.walk.find("OBJECTS/MODEL")

    def test_spline_stacks_and_patch_edges(self):
        owners = set()
        links = {}
        neighbor = {}
        for spline in self.model.findall("MESH/SPLINE"):
            pair = []
            for row in spline.text.strip().splitlines():
                fields = row.split()
                self.assertEqual(fields[-2:], [".", "."], row)
                self.assertIn(fields[1], ("0", "1"), row)
                point = int(fields[2])
                self.assertNotIn(point, neighbor)
                self.assertNotIn(point, pair)
                if fields[1] == "0":
                    self.assertEqual(len(fields), 8, row)
                    self.assertTrue(all(math.isfinite(float(x)) for x in fields[3:6]))
                    owners.add(point)
                else:
                    self.assertEqual(len(fields), 6, row)
                    links[point] = int(fields[3])
                pair.append(point)
            self.assertEqual(len(pair), 2)
            a, b = pair
            neighbor[a], neighbor[b] = b, a

        self.assertEqual((len(owners), len(links)), (308, 372))
        # Each attachment can have only one successor in its stack.
        self.assertEqual(len(set(links.values())), len(links), "Branched stack")
        head = {}
        for point in neighbor:
            current, seen = point, set()
            while current in links:
                self.assertNotIn(current, seen, f"Cycle at CP {current}")
                seen.add(current)
                current = links[current]
            self.assertIn(current, owners)
            head[point] = current

        patches = self.model.find("MESH/PATCHES").text.strip().splitlines()
        self.assertEqual(len(patches), 93)
        for row in patches:
            flags, *corners = map(int, row.split())
            self.assertEqual((flags, len(corners)), (24, 4), row)
            self.assertEqual(len({head[c] for c in corners}), 4, row)
            # The actual occurrence must start the outgoing edge. Its
            # welded position alone cannot tell us which spline it is on.
            for a, b in zip(corners, corners[1:] + corners[:1]):
                self.assertEqual(head[neighbor[a]], head[b], row)

        for path in ("GROUPS/GROUP/CPS", ".//SEGMENT/NONSKINNEDCPS"):
            members = [
                int(i) for node in self.model.findall(path) for i in node.text.split()
            ]
            self.assertCountEqual(members, owners)

    def test_bone_axes(self):
        bones = self.model.findall(".//SEGMENT")
        self.assertEqual(len(bones), 12)
        for bone in bones:
            fields = properties(bone)
            start = list(map(float, fields["Start"].split()))
            end = list(map(float, fields["End"].split()))
            self.assertIn("Length", fields, fields["Name"])
            length = float(fields["Length"])
            self.assertGreater(length, 0)
            x, y, z, w = map(float, fields["Rotate"].split())
            self.assertAlmostEqual(x * x + y * y + z * z + w * w, 1)
            # Rotate local +Z into the model frame.
            axis = (
                2 * (x * z + w * y),
                2 * (y * z - w * x),
                1 - 2 * (x * x + y * y),
            )
            tip = [a + length * d for a, d in zip(start, axis)]
            self.assertLess(math.dist(tip, end), 1e-7, fields["Name"])

    def test_matching_wave(self):
        def rotation_frames(project):
            action = project.find("ACTIONS/ACTION")
            self.assertEqual(properties(action)["DefaultModel"], "Volt")
            frames = {}
            for target in action.findall("OBJECTSHORTCUT/OBJECTSHORTCUT"):
                driver = target.find("EMPTYDRIVER/QUATERNIONROTATEDRIVER")
                if driver is not None:
                    name = properties(target)["MatchName"]
                    values = properties(driver)
                    self.assertIn("ParentToBone", values, name)
                    frames[name] = tuple(map(float, values["ParentToBone"].split()))
            return frames

        walk = rotation_frames(self.walk)
        wave = rotation_frames(ET.parse(HERE / "Wave.act"))
        self.assertEqual(set(wave), {"Right Arm", "Right Forearm"})
        for name, frame in wave.items():
            self.assertIn(name, walk)
            self.assertEqual(len(frame), 4)
            self.assertEqual(frame, walk[name], name)


if __name__ == "__main__":
    unittest.main()
