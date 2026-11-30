#!/usr/bin/env python3
"""Create a guarded update directory from explicit baseline/target source trees."""
import argparse
import json
import os
from pathlib import Path
import shutil
import sys
from project_guard import (GuardError, digest, require, source, source_files,
    validate_windows_paths, version, version_marker)
from apply_update import manifest


def payload_mode(path, rel, normalize_script):
    shell_script = path.suffix == '.sh' and not rel.startswith('third_party/')
    # Group/other write privileges depend on the checkout umask rather than the payload.
    mode = 0o644 if os.name == 'nt' else path.stat().st_mode & 0o755
    return 0o755 if shell_script and (normalize_script or os.name == 'nt') else mode


def component(base, target, pid, destination):
    old, new = source(base, pid), source(target, pid)
    require(version(old['version']) < version(new['version']), 'Target must have a newer version than baseline')
    before, after = source_files(base), source_files(target)
    validate_windows_paths(after)
    require(not (set(before) - set(after)), 'Source deletions require a new manifest schema; refusing incomplete update')
    files = []
    anchors = ['CMakeLists.txt', version_marker(pid)]
    if pid == 'jsd.engine':
        anchors += ['include/jsd/engine.hpp', 'include/frontier/renderer.hpp', 'src/runtime/runtime.cpp']
    if pid == 'apex.relay':
        anchors += ['src/main.cpp']
    for rel, path in sorted(after.items()):
        sha = digest(path)
        previous = digest(before[rel]) if rel in before else None
        mode = payload_mode(path, rel, normalize_script=True)
        previous_mode = payload_mode(before[rel], rel, normalize_script=False) if rel in before else None
        if sha == previous and mode == previous_mode and not (pid == 'apex.relay' and rel == 'CMakeLists.txt'):
            continue
        require(mode in (0o644, 0o755), f'Unsupported file mode: {path}')
        output = destination / 'files' / pid / rel
        output.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, output)
        output.chmod(mode)
        files.append({'path': rel, 'before_sha256': previous, 'sha256': sha, 'mode': mode})
    return {'project_id': pid, 'from_versions': [old['version']], 'legacy_versions': [], 'target_version': new['version'], 'base_fingerprints': {rel: digest(base / rel) for rel in anchors}, 'files': files}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    projects = {'engine': 'jsd.engine', 'editor': 'jsd.editor', 'game': 'apex.relay'}
    for name in projects:
        parser.add_argument('--' + name + '-base', type=Path)
        parser.add_argument('--' + name, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--name', required=True)
    args = parser.parse_args()
    require(not args.output.exists(), 'Output must be a new directory')
    pairs = []
    for name, project in projects.items():
        base, target = getattr(args, name + '_base'), getattr(args, name)
        require(bool(base) == bool(target), f'Both --{name}-base and --{name} are required')
        if base:
            base, target = base.resolve(), target.resolve()
            require(base != target and base not in target.parents and target not in base.parents, 'Baseline and target must be separate source trees')
            require(args.output.resolve() != target and target not in args.output.resolve().parents and base not in args.output.resolve().parents, 'Output must be outside source trees')
            source(base, project);source(target, project)
            pairs.append((base, target, project))
    require(pairs, 'Choose at least one explicit component pair')
    args.output.mkdir(parents=True)
    try:
        data = {'format': 'jsd-update', 'schema': 2, 'package_id': args.name, 'components': [component(b, t, p, args.output) for b, t, p in pairs]}
        (args.output / 'manifest.json').write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
        for name in ('apply_update.py', 'project_guard.py', 'restore_update.py'):
            shutil.copy2(Path(__file__).parent / name, args.output / name)
        launcher = args.output / 'apply.sh'
        launcher.write_bytes(b'#!/usr/bin/env bash\nset -euo pipefail\npackage_root=$(cd -- "$(dirname -- "$0")" && pwd -P)\nexec python3 -B "$package_root/apply_update.py" --package "$package_root" "$@"\n')
        launcher.chmod(0o755)
        shutil.copy2(Path(__file__).with_name('launch-python.bat'), args.output/'launch-python.bat')
        (args.output/'apply.bat').write_bytes(
            b'@echo off\r\nsetlocal DisableDelayedExpansion\r\n'
            b'"%~dp0launch-python.bat" "%~dp0apply_update.py" --package "%~dp0." %*\r\n')
        if any(pid == 'apex.relay' for _, _, pid in pairs):
            shutil.copy2(Path(__file__).with_name('verify_windows_update.py'), args.output / 'verify_windows_update.py')
            (args.output/'verify-windows.bat').write_bytes(
                b'@echo off\r\nsetlocal DisableDelayedExpansion\r\n'
                b'"%~dp0launch-python.bat" "%~dp0verify_windows_update.py" %*\r\n')
        manifest(args.output)
    except BaseException:
        shutil.rmtree(args.output)
        raise
    print(f'Created and verified {args.output}')

if __name__ == '__main__':
    try:
        main()
    except (GuardError, OSError, KeyError, ValueError) as error:
        print(f'Package creation stopped: {error}', file=sys.stderr)
        sys.exit(2)
