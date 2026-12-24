# SPDX-License-Identifier: GPL-3.0-only
"""Each measurement tool must prepare its own linker output directory."""
import os
import tempfile
import unittest
from unittest.mock import patch

import bus_curves
import wave_check


class CompilerReached(Exception):
    pass


class CleanBuild(unittest.TestCase):
    def test_isolated_tools(self):
        for tool in (wave_check, bus_curves):
            with self.subTest(tool=tool.__name__), tempfile.TemporaryDirectory() as root:
                def compile_command(args, cwd, **kwargs):
                    self.assertEqual(cwd, root)
                    self.assertEqual(args[0], "cc")
                    out = os.path.join(cwd, args[args.index("-o") + 1])
                    self.assertTrue(os.path.isdir(os.path.dirname(out)), out)
                    raise CompilerReached

                with patch.object(tool, "ROOT", root), \
                     patch.object(tool, "OUT", os.path.join(root, "build", "waves"), create=True), \
                     patch("subprocess.run", side_effect=compile_command), self.assertRaises(CompilerReached):
                    tool.main()


if __name__ == "__main__":
    unittest.main()
