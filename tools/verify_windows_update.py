#!/usr/bin/env python3
"""Verify an Apex Relay source update with the native Windows entry points."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from apply_update import manifest, preflight
from project_guard import GuardError, digest, require, source, source_files


def run_batch(script, *arguments, env, expected_output=()):
    # CMD expands these values once. The quoted arguments preserve spaces and shell characters.
    variables = {f'JSD_VERIFY_ARG_{index}': str(value)
                 for index, value in enumerate((script, *arguments))}
    command = ' '.join(f'"%{name}%"' for name in variables)
    cmd = Path(os.environ['SystemRoot']) / 'System32' / 'cmd.exe'
    print(f'{script.name} ' + ' '.join(str(value) for value in arguments), flush=True)
    capture = {'stdout': subprocess.PIPE, 'stderr': subprocess.STDOUT,
               'encoding': 'utf-8', 'errors': 'replace'} if expected_output else {}
    process = subprocess.run(f'{subprocess.list2cmdline([str(cmd)])} /d /v:off /s /c "{command}"',
                             executable=cmd, cwd=script.parent, env=env | variables, **capture)
    if process.stdout is not None:
        print(process.stdout, end='', flush=True)
    process.check_returncode()
    if expected_output:
        for line in expected_output:
            require(line in process.stdout.splitlines(), f'{script.name} did not report {line!r}')


def copy_sources(original, target):
    for relative, file in source_files(original).items():
        destination = target / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(file, destination)


def require_x64_pe(path):
    with path.open('rb') as binary:
        require(binary.read(2) == b'MZ', f'Expected a Windows executable at {path}')
        binary.seek(0x3C)
        binary.seek(int.from_bytes(binary.read(4), 'little'))
        require(binary.read(6) == b'PE\0\0\x64\x86', f'Expected a Windows x64 executable at {path}')


def verify(package, baselines, jobs):
    data = manifest(package)
    components = {component['project_id']: component for component in data['components']}
    preflight(package, data, baselines)
    for pid, root in baselines.items():
        require(source(root, pid)['version'] in components[pid]['from_versions'],
                f'Pass the starting source revision of {pid} for this update')

    with tempfile.TemporaryDirectory(prefix='JSD Update ') as temp:
        work = Path(temp)
        game = work / 'Apex Relay Game'
        engine = work / 'JSD Game Engine'
        game_out, engine_out = work / 'Game Build', work / 'Engine Build'
        targets = {'apex.relay': game, 'jsd.engine': engine}
        env = os.environ | {'RACE_BUILD_DIR': str(game_out), 'JSD_BUILD_DIR': str(engine_out),
                            'JSD_INSTALL_PREFIX': str(work / 'Engine SDK'), 'PYTHONUTF8': '1'}
        for pid, root in targets.items():
            copy_sources(baselines[pid], root)
        save = game / 'verification-saves' / 'career.dat'
        save.parent.mkdir()
        save.write_bytes(b'Apex Relay save preservation check\n')
        save_sha = digest(save)

        update = package / 'apply.bat'
        run_batch(update, game, engine, '--check', env=env)
        run_batch(update, game, engine, env=env)
        run_batch(update, game, engine, env=env)

        build_options = ('--jobs', jobs) if jobs else ()
        for configuration in ('Release', 'Debug'):
            options = ('--configuration', configuration, *build_options)
            run_batch(engine / 'build.bat', *options, env=env)
            run_batch(game / 'test.bat', engine, *options, env=env)
            require_x64_pe(engine_out / 'bin' / configuration / 'jsd-game-engine.dll')
            output = game_out / configuration
            for program in ('apex-relay.exe', 'relay-tests.exe', 'relay-audio-tests.exe'):
                require_x64_pe(output / program)
            runtime = (output / 'apex-relay-runtime.txt').read_text(encoding='utf-8').strip()
            require_x64_pe(output / runtime)
            require_x64_pe(engine_out / 'bin' / configuration / runtime)
            mode = '--' + configuration.lower()
            run_batch(game / 'run.bat', mode, '--version', env=env)
            run_batch(game / 'run.bat', mode, '--verify-renderer', env=env,
                      expected_output=('Driver path Native Direct3D 12', 'Rendering hardware accelerated'))
            run_batch(game / 'run.bat', mode, '--verify-loading', env=env)

        launchers = []
        for pid, root in targets.items():
            require(source(root, pid)['version'] == components[pid]['target_version'],
                    f'Unexpected installed version at {root}')
            backups = list((root / '.jsd-update-backups').glob(data['package_id'] + '-*'))
            require(len(backups) == 1 and (backups[0] / 'revert.sh').is_file(),
                    f'Expected one update backup with both launchers at {root}')
            launcher = backups[0] / 'revert.bat'
            run_batch(launcher, '--check', env=env)
            launchers.append(launcher)
        run_batch(launchers[0], env=env)
        run_batch(launchers[1], env=env)
        run_batch(update, game, engine, '--check', env=env)
        require(digest(save) == save_sha, 'The update or rollback changed an unrelated file')

    print(f'Windows x64 Release and Debug verification passed for {data["package_id"]}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game_dir', type=Path)
    parser.add_argument('engine_dir', type=Path)
    parser.add_argument('--jobs', type=int)
    args = parser.parse_args()
    require(os.name == 'nt', 'Run verify-windows.bat on Windows with the Visual Studio C++ toolchain')
    require(args.jobs is None or args.jobs > 0, '--jobs must be positive')
    here = Path(__file__).resolve().parent
    baselines = {'apex.relay': args.game_dir.resolve(), 'jsd.engine': args.engine_dir.resolve()}
    verify(here, baselines, args.jobs)


if __name__ == '__main__':
    try:
        main()
    except (GuardError, OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f'Windows verification stopped: {error}', file=sys.stderr)
        sys.exit(2)
