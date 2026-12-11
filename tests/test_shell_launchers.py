import json, os, pathlib, shutil, subprocess, tempfile, unittest, sys
ROOT=pathlib.Path(__file__).resolve().parents[1]
class ShellLaunchers(unittest.TestCase):
    def test_removed_standalone_content(self):
        for name in ('examples','projects','run.sh','run-demo.sh','run-project.sh','include/jsd/showcase_terrain.hpp'):
            self.assertFalse((ROOT/name).exists(),name)
        cmake=(ROOT/'CMakeLists.txt').read_text()
        for target in ('jsd-showcase','jsd-graphics-lab','jsd-project-player'):
            self.assertNotIn('add_executable('+target,cmake)
    @unittest.skipUnless(os.name=='posix' and shutil.which('bash'),'requires bash')
    def test_runner_uses_the_existing_debug_test_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=pathlib.Path(tmp); shutil.copyfile(ROOT/'test.sh',p/'test.sh')
            build=p/'custom build'
            build.mkdir()
            (build/'CTestTestfile.cmake').touch()
            cmake=p/'cmake'
            cmake.touch()
            ctest=p/'ctest'
            ctest.write_text(
                '#!'+sys.executable+'\n'
                'import json, os, sys\n'
                'with open(os.environ["TEST_LOG"], "w") as log:\n'
                '    json.dump(sys.argv[1:], log)\n'
                'sys.exit(int(os.environ.get("FAIL", "0")))\n'
            )
            cmake.chmod(0o755)
            ctest.chmod(0o755)
            result_path=p/'invocation.json'
            env=dict(os.environ,JSD_BUILD_TYPE='Debug',JSD_BUILD_DIR=str(build),
                     CMAKE=str(cmake),TEST_LOG=str(result_path))
            subprocess.run(['bash',str(p/'test.sh')],check=True,env=env)
            self.assertEqual(json.loads(result_path.read_text()),
                             ['--test-dir',str(build),'-C','Debug','--output-on-failure','--no-tests=error'])
            result=subprocess.run(['bash',str(p/'test.sh')],env=dict(env,FAIL='23'))
            self.assertEqual(result.returncode,23)

if __name__=='__main__': unittest.main()
