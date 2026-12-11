#!/usr/bin/env python3
"""Guarded native Windows engine commands."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
sys.dont_write_bytecode = True
os.environ['PYTHONDONTWRITEBYTECODE'] = '1'
from project_guard import (GuardError, build_path, cache_values, install_prefix,
                           no_symlinks, operation_lock, require, source)
from build_report import BuildReport, run_stage
from sign_windows import signing_settings
SOURCE_ROOT = Path(__file__).resolve().parents[1]
IS_WINDOWS = os.name == 'nt'
RELEASE = '0.5.108'
GENERATORS = {18: 'Visual Studio 18 2026', 17: 'Visual Studio 17 2022'}

def visual_studios():
    candidates = [shutil.which('vswhere')]
    for name in ('ProgramFiles(x86)', 'ProgramFiles'):
        if os.environ.get(name):
            candidates.append(str(Path(os.environ[name])/'Microsoft Visual Studio/Installer/vswhere.exe'))
    tool = next((p for p in candidates if p and Path(p).is_file()), None)
    if not tool:
        return []
    result = subprocess.run([tool, '-products', '*', '-requires',
        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-format', 'json', '-utf8'],
        check=True, capture_output=True, encoding='utf-8-sig')
    entries = json.loads(result.stdout)
    valid = [e for e in entries if e.get('isComplete', True) and
             int(e.get('installationVersion', '0').split('.')[0]) in GENERATORS]
    return sorted(valid, key=lambda e: tuple(map(int,e['installationVersion'].split('.'))), reverse=True)

def select_toolchain(explicit_cmake=None, explicit_generator=None):
    studios = visual_studios()
    candidates = [explicit_cmake] if explicit_cmake else [shutil.which('cmake')]
    if not explicit_cmake:
        if os.environ.get('ProgramFiles'):
            candidates.append(str(Path(os.environ['ProgramFiles'])/'CMake/bin/cmake.exe'))
        candidates += [str(Path(e['installationPath'])/'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe') for e in studios]
    diagnostics = []
    for candidate in dict.fromkeys(p for p in candidates if p):
        if not Path(candidate).is_file():
            continue
        try:
            result = subprocess.run([candidate,'-E','capabilities'],check=True,capture_output=True,text=True)
            data = json.loads(result.stdout)
            ver = data['version']
            if (ver['major'],ver['minor']) < (3,21):
                diagnostics.append(f'{candidate}: CMake 3.21+ required'); continue
            available = {g['name'] for g in data['generators']}
            if explicit_generator:
                require(explicit_generator in available, f'{candidate} does not support {explicit_generator}')
                match = next((e for e in studios if GENERATORS[int(e['installationVersion'].split('.')[0])] == explicit_generator), None)
                return str(Path(candidate).resolve()), explicit_generator, match['installationPath'] if match else None
            for studio in studios:
                generator = GENERATORS[int(studio['installationVersion'].split('.')[0])]
                if generator in available:
                    return str(Path(candidate).resolve()), generator, studio['installationPath']
            diagnostics.append(f'{candidate}: no matching installed Visual Studio C++ generator')
        except (OSError, ValueError, KeyError, subprocess.CalledProcessError, GuardError) as error:
            diagnostics.append(str(error))
    raise GuardError('No usable CMake/Visual Studio C++ toolchain found. Install the Visual Studio '
        'Desktop development with C++ workload and Windows SDK, plus CMake 3.21+ '
        '(or the Visual Studio CMake component). Use --cmake PATH or --generator NAME if needed. '
        + '; '.join(diagnostics))

def run(root, configuration, jobs, build_tests, action, check=False, cmake=None, generator=None, sign=False):
    require(jobs > 0, 'Jobs must be positive')
    root = no_symlinks(root).resolve()
    require(root == SOURCE_ROOT, 'Build driver belongs to another source tree')
    meta = source(root,'jsd.engine',RELEASE)
    cmake, generator, instance = select_toolchain(cmake,generator)
    folder = 'windows-vs2026' if generator == GENERATORS[18] else 'windows-vs2022'
    build = build_path(root,Path(os.environ.get('JSD_BUILD_DIR') or root/'build'/folder),meta)
    prefix = install_prefix(root,Path(os.environ.get('JSD_INSTALL_PREFIX') or root),meta)
    cache = cache_values(build)
    require(not cache.get('CMAKE_GENERATOR') or cache['CMAKE_GENERATOR'] == generator,
            f'Build cache uses another generator: {build}')
    require(not cache.get('CMAKE_GENERATOR_PLATFORM') or cache['CMAKE_GENERATOR_PLATFORM'] == 'x64',
            f'Build cache uses another architecture: {build}; use a separate x64 build directory')
    if instance and cache.get('CMAKE_GENERATOR_INSTANCE'):
        require(Path(cache['CMAKE_GENERATOR_INSTANCE'].split(',')[0]).resolve() == Path(instance).resolve(),
                f'Build cache belongs to a different Visual Studio installation: {build}')
    print(f'Engine {RELEASE} / {generator} / x64 / {configuration}\nCMake: {cmake}\nBuild: {build}',flush=True)
    if sign:
        signing_settings()
    if check:
        print('Preflight passed; no files changed.'); return
    with operation_lock(root):
        meta = source(root,'jsd.engine',RELEASE)
        build_path(root,build,meta)
        install_prefix(root,prefix,meta)
        if action != 'build':
            require((build/'CMakeCache.txt').is_file(),f'Missing build configuration at {build}. Run build.bat first.')
            if action=='test':
                ctest=Path(cmake).with_name('ctest.exe')
                require(ctest.is_file(),f'Missing {ctest}')
                require((build/'CTestTestfile.cmake').is_file(),
                        f'Missing test configuration at {build}. Compile with build.bat --build-tests.')
                command=[str(ctest),'--test-dir',str(build),'-C',configuration,'--output-on-failure','--no-tests=error']
            else:
                require((build/'cmake_install.cmake').is_file(),f'Missing SDK install rules at {build}. Run build.bat first.')
                command=[cmake,'--install',str(build),'--config',configuration,'--prefix',str(prefix)]
            subprocess.run(command,check=True)
            return
        build.mkdir(parents=True,exist_ok=True)
        # Claim ownership before logs appear in a fresh guarded build directory.
        from project_guard import record_build
        record_build(root,build,meta)
        configure = [cmake,'-S',str(root),'-B',str(build),'-G',generator,'-A','x64',
                     '-DJSD_BUILD_TESTS=' + ('ON' if build_tests else cache.get('JSD_BUILD_TESTS','OFF')),
                     '-DCMAKE_INSTALL_PREFIX='+str(prefix),
                     '-DJSD_GUARD_PYTHON:FILEPATH='+sys.executable]
        if instance: configure.append('-DCMAKE_GENERATOR_INSTANCE='+instance)
        with BuildReport(cmake, build, configuration, f"JSD Game Engine v{meta['version']}") as report:
            report.run('Configure', configure)
            report.run('Build', [cmake, '--build', str(build), '--config', configuration,
                                 '--parallel', str(jobs), '--', '/nologo', '/verbosity:normal'])
            if sign:
                report.run('Sign', [sys.executable, '-B', str(root/'tools/sign_windows.py'), str(build), configuration])

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode',nargs='?',type=str.title,choices=('Release','Debug','Clean'))
    parser.add_argument('--root',type=Path,default=SOURCE_ROOT)
    parser.add_argument('--configuration',choices=('Release','Debug'))
    parser.add_argument('--jobs',type=int)
    parser.add_argument('--build-tests','--test',action='store_true',help='compile the test targets')
    actions=parser.add_mutually_exclusive_group()
    actions.add_argument('--test-only',action='store_const',dest='action',const='test')
    actions.add_argument('--install-only','--install',action='store_const',dest='action',const='install')
    parser.set_defaults(action='build')
    parser.add_argument('--check',action='store_true')
    parser.add_argument('--sign',action='store_true',help='sign executables and runtime DLLs with Windows SignTool')
    parser.add_argument('--cmake')
    parser.add_argument('--generator',choices=tuple(GENERATORS.values()))
    args = parser.parse_args()
    require(IS_WINDOWS,'Use build.sh on Linux; the batch installer requires Windows')
    if args.mode == 'Clean':
        require(not any((args.configuration, args.jobs is not None, args.build_tests, args.action!='build', args.check, args.cmake, args.generator, args.sign)),
                'clean accepts no additional options')
        require(args.root.resolve() == SOURCE_ROOT,'Build driver belongs to another source tree')
        from build_project import run as clean_project
        clean_project(SOURCE_ROOT,'jsd.engine',RELEASE,['clean'])
        return
    require(not(args.mode and args.configuration and args.mode!=args.configuration),'Conflicting configurations')
    requested = args.configuration or args.mode or (os.environ.get('JSD_BUILD_TYPE') or 'Release').title()
    require(requested in ('Release','Debug'), 'Select Release or Debug')
    jobs = args.jobs if args.jobs is not None else int(os.environ.get('JSD_BUILD_JOBS') or os.cpu_count() or 4)
    cmake = args.cmake or os.environ.get('CMAKE')
    if cmake:
        cmake = shutil.which(cmake) or cmake
    require(args.action=='build' or not (args.build_tests or args.sign),
            'Test and install actions use an existing build.')
    run(args.root,requested,jobs,args.build_tests,args.action,args.check,cmake,args.generator,args.sign)

if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as error:
        print(f'Windows build stopped: command exited {error.returncode}',file=sys.stderr)
        sys.exit(error.returncode if 1 <= error.returncode <= 255 else 2)
    except (GuardError,OSError,ValueError,KeyError) as error:
        print(f'Windows build stopped: {error}',file=sys.stderr)
        sys.exit(2)
