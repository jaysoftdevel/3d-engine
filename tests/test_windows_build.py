"""Portable tests for Windows tool selection, stage failures and guarded paths."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.dont_write_bytecode=True
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import build_windows as driver
import build_report
import project_guard as guard
import sign_windows

class WindowsBuild(unittest.TestCase):
    def test_visual_studio_and_bundled_cmake(self):
        with tempfile.TemporaryDirectory(prefix='tools with spaces ') as temp:
            root=Path(temp)
            cmake=root/'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
            cmake.parent.mkdir(parents=True);cmake.touch()
            studio={'installationPath':str(root),'installationVersion':'18.0.1.0'}
            caps={'version':{'major':4,'minor':2},'generators':[{'name':driver.GENERATORS[18]}]}
            with patch.object(driver,'visual_studios',return_value=[studio]),patch.object(driver.shutil,'which',return_value=None),patch.object(driver.subprocess,'run',return_value=subprocess.CompletedProcess([],0,json.dumps(caps),'')):
                actual=driver.select_toolchain()
            self.assertEqual(actual,(str(cmake.resolve()),driver.GENERATORS[18],str(root)))

    def test_explicit_unsupported_generator_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            exe=Path(temp)/'cmake.exe';exe.touch()
            caps={'version':{'major':3,'minor':21},'generators':[{'name':driver.GENERATORS[17]}]}
            with patch.object(driver,'visual_studios',return_value=[]),patch.object(driver.subprocess,'run',return_value=subprocess.CompletedProcess([],0,json.dumps(caps),'')):
                with self.assertRaises(guard.GuardError):
                    driver.select_toolchain(str(exe),driver.GENERATORS[18])

    def test_check_writes_nothing_and_build_failure_never_installs(self):
        with tempfile.TemporaryDirectory(prefix='engine with spaces ') as temp:
            root=Path(temp);meta={'project_id':'jsd.engine','version':'0.5.38'}
            cmake=root/'cmake.exe'
            common=[patch.object(driver,'SOURCE_ROOT',root),
                    patch.dict(os.environ, {'JSD_BUILD_DIR': '', 'JSD_INSTALL_PREFIX': ''}),
                    patch.object(driver,'source',return_value=meta),
                    patch.object(driver,'select_toolchain',return_value=(str(cmake),driver.GENERATORS[17],None))]
            with contextlib.ExitStack() as stack:
                for item in common:stack.enter_context(item)
                with contextlib.redirect_stdout(io.StringIO()):
                    driver.run(root,'Release',2,False,'build',check=True)
                self.assertEqual(list(root.iterdir()),[])
                commands=[]
                def stage(command, log, env):
                    commands.append(command)
                    if '--build' in command:raise subprocess.CalledProcessError(37,command)
                with patch.object(build_report,'run_stage',side_effect=stage),contextlib.redirect_stdout(io.StringIO()):
                    with self.assertRaises(subprocess.CalledProcessError) as caught:
                        driver.run(root,'Release',2,True,'build')
                self.assertEqual(caught.exception.returncode,37)
                self.assertEqual(len(commands),2)
                self.assertIn('-DJSD_GUARD_PYTHON:FILEPATH='+sys.executable,commands[0])
                self.assertNotIn('--verbose',commands[1])
                self.assertIn(str(root),commands[0])
                self.assertFalse(any('--install' in c or '--test-dir' in c for c in commands))
                self.assertTrue((root/'build/windows-vs2022/JSD_BUILD.json').is_file())
                self.assertIn('Status: failed',(root/'build/windows-vs2022/build-summary-release.txt').read_text())

    def test_stage_failure_keeps_diagnostic_log_and_exit_code(self):
        with tempfile.TemporaryDirectory() as temp:
            log=Path(temp)/'build.log'
            command = [sys.executable, '-c', 'import sys; print("fatal build diagnostic"); sys.exit(19)']
            with contextlib.redirect_stdout(io.StringIO()) as terminal, contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(subprocess.CalledProcessError) as caught:
                    driver.run_stage(command,log)
            self.assertEqual(caught.exception.returncode,19)
            self.assertEqual(log.read_text(),'fatal build diagnostic\n')
            self.assertIn('fatal build diagnostic',terminal.getvalue())

    def test_link_trace_supplies_exact_library_size_from_selected_configuration(self):
        with tempfile.TemporaryDirectory(prefix='SDK path with spaces ') as temp:
            root = Path(temp)
            library = root / 'sdk import.lib'
            library.write_bytes(b'archive')
            trace = root / 'app.dir/Debug/app.tlog/link.read.1.tlog'
            trace.parent.mkdir(parents=True)
            trace.write_text(f'^{root / "main.obj"}\n{library}\n', encoding='utf-16')
            target = {'name': 'app', 'paths': {'build': '.'}, 'link': {
                'language': 'CXX', 'commandFragments': [{'role': 'libraries', 'fragment': '"sdk import.lib"'}]}}
            files = build_report.msvc_link_files(target, root, 'Debug')
            self.assertEqual(build_report.msvc_link_files(target, root, 'Release'), {})
            self.assertEqual(list(build_report.link_inputs(target, root, {}, {}, files)),
                             [(library.name, library)])
            self.assertEqual(build_report.size_text(library), '7 bytes')

    def test_signing_selects_and_verifies_executables_and_copied_dlls(self):
        with tempfile.TemporaryDirectory(prefix='signed build ') as temp:
            root = Path(temp).resolve()
            (root / 'Release').mkdir()
            (root / 'sdl').mkdir()
            app = root / 'Release/game.exe'
            runtime = root / 'Release/SDL2.dll'
            sdl = root / 'sdl/SDL2.dll'
            static = root / 'sdl/SDL2.lib'
            signtool = root / 'signtool.exe'
            for path in (app, runtime, sdl, static, signtool):
                path.touch()
            targets = [
                {'type': 'EXECUTABLE', 'artifacts': [{'path': 'Release/game.exe'}]},
                {'type': 'SHARED_LIBRARY', 'artifacts': [{'path': 'sdl/SDL2.dll'}, {'path': 'sdl/SDL2.lib'}]},
            ]
            thumbprint = 'a1' * 20
            timestamp = 'https://timestamp.example.invalid'
            with patch.object(sign_windows, 'build_targets', return_value=('Visual Studio', targets, {})), \
                 patch.dict(os.environ, {'JSD_SIGNTOOL': str(signtool), 'JSD_SIGN_CERT_SHA1': thumbprint,
                                         'JSD_SIGN_TIMESTAMP_URL': timestamp}), \
                 patch.object(sign_windows.subprocess, 'run') as run, \
                 contextlib.redirect_stdout(io.StringIO()):
                sign_windows.sign(root, 'Release', (runtime,))
                expected = []
                for path in sorted((app, runtime, sdl)):
                    expected.append([str(signtool), 'sign', '/fd', 'SHA256', '/sha1', thumbprint, '/s', 'My',
                                     '/tr', timestamp, '/td', 'SHA256', str(path)])
                    expected.append([str(signtool), 'verify', '/pa', '/all', '/tw', str(path)])
                self.assertEqual([call.args[0] for call in run.call_args_list], expected)
                self.assertTrue(all(call.kwargs == {'check': True} for call in run.call_args_list))

                run.reset_mock()
                run.side_effect = subprocess.CalledProcessError(1, [str(signtool), 'sign'])
                with self.assertRaises(subprocess.CalledProcessError):
                    sign_windows.sign(root, 'Release')
                self.assertEqual(run.call_count, 1)

                with patch.dict(os.environ, {'JSD_SIGN_CERT_SHA1': ''}), self.assertRaises(guard.GuardError):
                    sign_windows.sign(root, 'Release')

if __name__=='__main__':unittest.main()
