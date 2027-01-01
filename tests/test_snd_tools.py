"""Expose the maintained sound-authoring tests to normal tests/ discovery."""
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[1] / 'UserSoftware/SNTracker/tools'

def load_tests(loader, standard_tests, pattern):
    previous = loader._top_level_dir
    try:
        suite = loader.discover(str(TOOLS), pattern='test_*.py', top_level_dir=str(TOOLS))
    finally:
        loader._top_level_dir = previous
    if suite.countTestCases() == 0:
        raise AssertionError('sound authoring discovery must not be empty')
    return suite
