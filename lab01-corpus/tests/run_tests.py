"""Run the same unittest suite with clean stdout for PowerShell logging."""
from pathlib import Path
import sys
import unittest

folder = Path(__file__).resolve().parent
suite = unittest.defaultTestLoader.discover(str(folder))
result = unittest.TextTestRunner(stream=sys.stdout, verbosity=2).run(suite)
sys.exit(0 if result.wasSuccessful() else 1)
