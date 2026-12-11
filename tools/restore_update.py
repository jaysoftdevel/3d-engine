#!/usr/bin/env python3
"""Restore an update backup, including both projects of a combined update."""
import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import sys
import tempfile

from project_guard import (GuardError, PROJECTS, cmake_identity, digest, no_symlinks,
                           operation_lock, read_json, require, safe_file, version, version_marker)


BACKUPS = '.jsd-update-backups'
JOURNAL = '.jsd-update-journal.json'
RESTORE = '.jsd-revert'


def fingerprint(path):
    require(not path.exists() or path.is_file(), f'Expected a regular file: {path}')
    return digest(path) if path.exists() else None


def snapshot(root, backup, component, entries, previous):
    files = []
    for entry in entries:
        old = safe_file(backup, entry['path'])
        before = entry['before_sha256']
        require(fingerprint(old) == before, f'Missing or modified backup file: {old}')
        files.append({
            'path': entry['path'], 'before': before, 'after': entry['sha256'],
            'before_mode': stat.S_IMODE(old.stat().st_mode) if before else None,
            'after_mode': entry['mode'],
        })
    return {
        'project': component['project_id'], 'root': str(root), 'backup': backup.name,
        'previous': previous, 'installed': component['target_version'], 'files': files,
    }


def add_launchers(parts, scripts):
    for part in parts:
        backup = no_symlinks(Path(part['root']) / BACKUPS / part['backup'])
        support = no_symlinks(backup / RESTORE)
        support.mkdir(exist_ok=True)
        for name in ('restore_update.py', 'project_guard.py', 'launch-python.bat'):
            shutil.copy2(scripts / name, no_symlinks(support / name))
        metadata = {'schema': 1, 'project': part['project'], 'parts': parts}
        no_symlinks(support / 'restore.json').write_text(json.dumps(metadata, indent=2) + '\n', encoding='utf-8')
        launcher = no_symlinks(backup / 'revert.sh')
        launcher.write_text(
            '#!/usr/bin/env bash\nset -euo pipefail\n'
            'backup_root=$(cd -- "$(dirname -- "$0")" && pwd -P)\n'
            'exec python3 -B "$backup_root/.jsd-revert/restore_update.py" "$@"\n',
            encoding='utf-8', newline='\n')
        launcher.chmod(0o755)
        no_symlinks(backup / 'revert.bat').write_bytes(
            b'@echo off\r\nsetlocal DisableDelayedExpansion\r\n'
            b'"%~dp0.jsd-revert\\launch-python.bat" "%~dp0.jsd-revert\\restore_update.py" %*\r\n')


def annotate_legacy(package, targets, scripts):
    catalog = package / 'backup-history.json'
    if not catalog.is_file():
        return
    try:
        old = read_json(catalog)
        require(isinstance(old, dict), 'Invalid historical backup catalog')
    except GuardError as error:
        print(f'Legacy backup catalog left untouched: {error}', file=sys.stderr)
        return
    names = {p.name for root in targets.values() for p in (root / BACKUPS).glob('*') if p.is_dir()}
    for name in sorted(names):
        release, _, token = name.rpartition('-')
        if release not in old or not re.fullmatch(r'[a-f0-9]{32}', token):
            continue
        components = old[release]
        snapshots = []
        try:
            for item in components:
                pid = item['project_id']
                require(pid in targets, f'{pid} directory is needed for {name}')
                root = targets[pid]
                backup = no_symlinks(root / BACKUPS / name)
                require(backup.is_dir(), f'Companion backup folder is missing: {backup}')
                previous = safe_file(backup, version_marker(pid))
                if not previous.exists() and len(item['from_versions']) == 1:
                    base = item['from_versions'][0]
                elif pid == 'apex.relay':
                    base = previous.read_text(encoding='utf-8').strip()
                else:
                    base = read_json(previous)['version']
                require(base in item['from_versions'], f'Unexpected base version in {backup}')
                entries = [entry for entry in item['files'] if not (
                    entry.get('remove') and not safe_file(backup, entry['path']).exists())]
                snapshots.append(snapshot(root, backup, item, entries, base))
            if any(not (Path(p['root']) / BACKUPS / name / RESTORE / 'restore.json').is_file() for p in snapshots):
                add_launchers(snapshots, scripts)
        except (GuardError, OSError, KeyError, ValueError) as error:
            print(f'Legacy backup left untouched: {error}', file=sys.stderr)


def resolve(backup):
    backup = no_symlinks(backup)
    require(backup.parent.name == BACKUPS, 'Run the script from its original project backup')
    metadata = read_json(safe_file(backup, RESTORE + '/restore.json'))
    parts = metadata['parts']
    require(metadata['schema'] == 1 and 1 <= len(parts) <= 2, 'Invalid backup record')
    require(len({part['project'] for part in parts}) == len(parts), 'Duplicate backup projects')
    plans = []
    for part in parts:
        pid = part['project']
        root = no_symlinks(Path(part['root']))
        require(pid in PROJECTS and root.is_dir() and part['backup'] == backup.name, 'Invalid backup target')
        folder = no_symlinks(root / BACKUPS / backup.name)
        peer = read_json(safe_file(folder, RESTORE + '/restore.json'))
        require(peer == {'schema': 1, 'project': pid, 'parts': parts}, f'Unmatched backup: {folder}')
        require(version(part['previous']) < version(part['installed']), f'Invalid backup versions: {folder}')
        plans.append((part, root, folder))
    require(any(folder == backup and part['project'] == metadata['project'] for part, _, folder in plans),
            'Backup folder does not match the recorded project')
    require(len({root for _, root, _ in plans}) == len(plans), 'Backup targets share a directory')
    return plans


def preflight(plans):
    changes = []
    journals = {}
    for part, root, backup in plans:
        marker = version_marker(part['project'])
        journal = no_symlinks(root / JOURNAL)
        if journal.exists():
            retained = read_json(journal)
            require(Path(retained['backup']) == backup, f'A different update is interrupted: {root}')
            journals[root] = retained
        else:
            name, current = cmake_identity(root)
            require(name == PROJECTS[part['project']], f'Wrong project at {root}')
            require(current in (part['previous'], part['installed']),
                    f'{part["project"]} is {current}; revert newer updates first')
        seen = set()
        states = set()
        for file in part['files']:
            relative = file['path']
            require(relative not in seen and not relative.split('/')[0].startswith('.jsd-'),
                    f'Duplicate or reserved path in backup: {relative}')
            seen.add(relative)
            dest, old = safe_file(root, relative), safe_file(backup, relative)
            for field in ('before', 'after'):
                sha = file[field]
                require(sha is None or re.fullmatch(r'[a-f0-9]{64}', sha), f'Invalid file hash: {relative}')
            require((file['before_mode'] is None and file['before'] is None) or
                    (file['before'] is not None and isinstance(file['before_mode'], int) and 0 <= file['before_mode'] <= 0o7777),
                    f'Invalid saved file mode: {relative}')
            require(file['after_mode'] in (0o644, 0o755), f'Invalid installed file mode: {relative}')
            require(fingerprint(old) == file['before'], f'Missing or modified backup file: {old}')
            actual = fingerprint(dest)
            mode = stat.S_IMODE(dest.stat().st_mode) if dest.exists() else None
            original = actual == file['before'] and (os.name == 'nt' or mode == file['before_mode'])
            installed = actual == file['after'] and (os.name == 'nt' or mode == (file['after_mode'] if actual else None))
            require(original or installed, f'Local change or partial update: {dest}')
            if not original:
                changes.append((relative == marker, root, dest, old if file['before'] else None, file['before_mode']))
                states.add('installed')
            elif not installed:
                states.add('restored')
        require(marker in seen and ('installed' not in states or 'restored' not in states or root in journals),
                f'The backup does not match the installed revision at {root}')
    return sorted(changes, key=lambda item: item[0]), journals


def stage(source, dest, mode, pending, created):
    if source is None:
        return None
    missing = []
    parent = dest.parent
    while not parent.exists():
        missing.append(parent)
        parent = parent.parent
    for parent in reversed(missing):
        parent.mkdir()
        created.append(parent)
    fd, name = tempfile.mkstemp(prefix='.jsd-revert-', dir=dest.parent)
    os.close(fd)
    result = Path(name)
    pending.append(result)
    shutil.copyfile(source, result)
    result.chmod(mode)
    require(digest(result) == digest(source), f'Could not stage {dest}')
    return result


def revert(backup, check=False):
    plans = resolve(backup)
    changes, journals = preflight(plans)
    if check:
        print('Backup verified' if changes else 'Already reverted; all backup files verified')
        return
    with contextlib.ExitStack() as locks:
        for root in sorted({root for _, root, _ in plans}):
            locks.enter_context(operation_lock(root))
        changes, journals = preflight(plans)
        pending, created, ready, written = [], [], [], []
        published = []
        try:
            for _, root, dest, old, mode in changes:
                replacement = stage(old, dest, mode, pending, created)
                installed = stage(dest, dest, stat.S_IMODE(dest.stat().st_mode), pending, created) if dest.exists() else None
                ready.append((dest, replacement, installed))
            for _, root, folder in plans:
                if changes and root not in journals:
                    journal = root / JOURNAL
                    content = json.dumps({'backup': str(folder), 'operation': 'revert'}) + '\n'
                    journal.write_text(content, encoding='utf-8')
                    published.append(journal)
            for dest, replacement, installed in ready:
                if replacement:
                    os.replace(replacement, dest)
                else:
                    dest.unlink()
                written.append((dest, installed))
        except (OSError, KeyboardInterrupt, GuardError):
            try:
                for dest, installed in reversed(written):
                    if installed:
                        os.replace(installed, dest)
                    else:
                        dest.unlink(missing_ok=True)
                for journal in published:
                    journal.unlink(missing_ok=True)
            except OSError as error:
                raise GuardError(f'Restore interrupted; run the same revert command again: {error}') from error
            raise
        finally:
            for temporary in pending:
                temporary.unlink(missing_ok=True)
            for parent in reversed(created):
                if parent.is_dir() and not any(parent.iterdir()):
                    parent.rmdir()
        for part, root, _ in plans:
            (root / JOURNAL).unlink(missing_ok=True)
            print(f'Restored {part["project"]} {part["previous"]}: {root}' if changes or journals else
                  f'Already restored {part["project"]} {part["previous"]}: {root}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='Verify the backup without writing')
    args = parser.parse_args()
    try:
        revert(Path(__file__).resolve().parent.parent, args.check)
    except (GuardError, OSError, ValueError, KeyError) as error:
        print(f'Revert stopped: {error}', file=sys.stderr)
        sys.exit(2)
