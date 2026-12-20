"""Contract checks for the build-time GL interface and Direct3D containers."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
import build_spirv as gl


class ShaderArtifacts(unittest.TestCase):
    def test_variant_key(self):
        self.assertEqual(gl.source_key(b'v', b'f', b'', b''), 2903897599029358351)
        self.assertNotEqual(gl.source_key(b'a', b'bc', b'', b''), gl.source_key(b'ab', b'c', b'', b''))
        self.assertNotEqual(gl.source_key(b'v', b'f', b'c', b'e'), gl.source_key(b'v', b'f', b'e', b'c'))

    def test_reject_corrupt_module(self):
        with self.assertRaises(ValueError):
            list(gl.interfaces([0x07230203, 0, 0, 0, 0, 0]))

    def test_stage_interface(self):
        if not library:
            self.skipTest("No host shaderc")
        compiler = gl.Compiler(library)
        self.addCleanup(compiler.close)
        vertex = list(compiler.stage(b"""#version 460 core
uniform mat4 view;
uniform vec3 origin;
out vec3 direction;
out vec2 uv;
void main() { gl_Position=view*vec4(origin,1); uv=origin.xz; direction=origin; }
""", 0))
        fragment = list(compiler.stage(b"""#version 460 core
uniform vec4 weights[4];
uniform vec3 origin;
in vec2 uv;
in vec3 direction;
layout(location=2) out vec4 color;
void main() { color=weights[2]+vec4(direction+origin,uv.y); }
""", 1))
        uniforms = gl.connect(vertex, fragment)
        self.assertEqual(uniforms['weights'][1], 4)
        self.assertEqual(len(uniforms), 3)
        slots = [i for start, count in uniforms.values() for i in range(start, start + count)]
        self.assertEqual(sorted(slots), list(range(6)))

        def locations(stage, family):
            return {name: stage[at] for storage, name, at, _, _ in gl.interfaces(stage) if storage == family}

        self.assertEqual(locations(vertex, 3), locations(fragment, 1))
        self.assertEqual(locations(vertex, 0)['origin'], locations(fragment, 0)['origin'])
        self.assertEqual(locations(fragment, 3), {'color': 2})

    def test_bad_container_or_profile(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            header = folder / 'bundle.hpp'
            for name, flags in [('broken.dxil', []), ('scene.invalid.dxbc', ['--dxbc'])]:
                shader = folder / name
                shader.write_bytes(b'bad')
                result = subprocess.run([sys.executable, TOOLS / 'embed_dxil.py', *flags, header, shader],
                                        capture_output=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(header.exists())


library = sys.argv.pop() if len(sys.argv) > 1 and __name__ == '__main__' else None
if __name__ == '__main__':
    unittest.main()
