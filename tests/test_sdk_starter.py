"""Exercise the shipped VS Code build command without Docker or the SDK."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
STARTER = ROOT / 'packaging/sdk-starter'
TASKS = json.loads((STARTER / '.vscode/tasks.json').read_text())
BUILD = next(task for task in TASKS['tasks'] if task.get('group', {}).get('isDefault'))


class StarterBuildTask(unittest.TestCase):
    def run_task(self, make_status=0, validate_status=0, executables=()):
        with tempfile.TemporaryDirectory(prefix='sdk starter ') as directory:
            root = Path(directory)
            bin_dir = root / 'bin'
            bin_dir.mkdir()
            log = root / 'calls'
            for name, body in {
                'make': 'exit "$MAKE_STATUS"',
                'python3': '[ "$#" -eq 3 ] || exit 97; printf "%s\\n" "$*" >> "$CALL_LOG"; exit "$VALIDATE_STATUS"',
            }.items():
                path = bin_dir / name
                path.write_text('#!/bin/sh\n' + body + '\n')
                path.chmod(0o755)
            (root / 'build/user').mkdir(parents=True)
            for name in executables:
                (root / 'build/user' / name).touch()
            env = dict(os.environ, PATH=str(bin_dir) + ':' + os.environ['PATH'],
                       MAKE_STATUS=str(make_status), VALIDATE_STATUS=str(validate_status),
                       CALL_LOG=str(log), KOS_SDK_ROOT='/opt/kit with spaces')
            result = subprocess.run(['/bin/bash', '-c', BUILD['command']], cwd=root, env=env)
            return result.returncode, log.read_text().splitlines() if log.exists() else []

    def test_build_failure_never_validates_stale_outputs(self):
        status, calls = self.run_task(make_status=2, executables=['old.exe'])
        self.assertEqual(status, 2)
        self.assertEqual(calls, [])

    def test_empty_build_is_not_success(self):
        status, calls = self.run_task()
        self.assertNotEqual(status, 0)
        self.assertEqual(calls, [])

    def test_validates_every_executable_and_quotes_paths(self):
        status, calls = self.run_task(executables=['hello.exe', 'has space.exe'])
        self.assertEqual(status, 0)
        self.assertEqual(len(calls), 2)
        self.assertTrue(all('/opt/kit with spaces/tools/exepack.py validate ' in c for c in calls))

    def test_validation_failure_stops_task(self):
        status, calls = self.run_task(validate_status=3, executables=['a.exe', 'b.exe'])
        self.assertEqual(status, 3)
        self.assertEqual(len(calls), 1)


if __name__ == '__main__':
    unittest.main()
