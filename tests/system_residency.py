#!/usr/bin/env python3
"""Build or verify source-bound native residency evidence."""
import argparse
import hashlib
import importlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
STAGES = {f"p3-c{index}": f"tests.residency_p3_c{index}" for index in (1, 2, 3, 5)}


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def read(path):
    return json.loads(Path(path).read_text())


def write(path, data):
    Path(path).write_text(json.dumps(data, sort_keys=True, indent=2) + '\n')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def stage_supported(stage):
    require(stage in STAGES, 'unsupported stage: ' + stage)


def identity(root=None):
    root = ROOT if root is None else root
    def git(*args):
        return subprocess.check_output(['git', *args], cwd=root).decode().strip()
    names = git('ls-files', '-c', '-o', '--exclude-standard', '-z').split('\0')
    files = {name: digest(root / name) for name in sorted(set(names))
             if name and (root / name).is_file()}
    return {'root': str(root), 'head': git('rev-parse', 'HEAD'),
            'branch': git('branch', '--show-current'), 'files': files}


def require_identity(expected, actual):
    require(expected == actual, 'stale source identity')


def require_cases(actual, expected):
    require(len(actual) == len(set(actual)) and set(actual) == set(expected),
            'missing, duplicate or unsupported mandatory case')


def checked_file(base, row):
    path = (base / row['path']).resolve()
    require(path.is_relative_to(base.resolve()), 'artifact escapes output owner')
    require(path.is_file(), 'missing artifact: ' + str(path))
    require(path.stat().st_size == row['bytes'] and digest(path) == row['sha256'],
            'stale artifact: ' + str(path))
    return path


def artifact_rows(out):
    return [{'path': str(p.relative_to(out)), 'sha256': digest(p), 'bytes': p.stat().st_size}
            for p in sorted(out.rglob('*')) if p.is_file()]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', required=True)
    parser.add_argument('--action', choices=['build', 'verify'], required=True)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    try:
        stage_supported(args.stage)
        require(Path.cwd().resolve() == ROOT, 'cwd must be verified candidate source root')
        require(args.output.is_absolute(), 'output must be absolute')
        output = args.output.resolve()
        require(output.is_dir() and not output.is_relative_to(ROOT),
                'output must be an existing evidence directory outside source')
        if str(ROOT) not in sys.path:
            sys.path.insert(0, str(ROOT))
        stage = importlib.import_module(STAGES[args.stage])
        action = stage.build if args.action == 'build' else stage.verify
        print(json.dumps(action(output)))
        return 0
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        print('residency: ' + str(exc), file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
