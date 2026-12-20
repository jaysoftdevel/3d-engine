#!/usr/bin/env python3
"""Compile JSD's GL stages for the OpenGL SPIR-V environment on the build host."""
import argparse
import ctypes as c
from functools import lru_cache
import hashlib
from pathlib import Path
import struct
import subprocess


class Compiler:
    def __init__(self, path):
        library = c.CDLL(path)
        ptr, string, number, size = c.c_void_p, c.c_char_p, c.c_int, c.c_size_t

        def bind(name, result, *inputs):
            proc = getattr(library, 'shaderc_' + name)
            proc.argtypes, proc.restype = inputs, result
            return proc

        self.handle = bind('compiler_initialize', ptr)()
        self.options = bind('compile_options_initialize', ptr)()
        if not self.handle or not self.options:
            raise RuntimeError("Cannot initialize shaderc")
        bind('compile_options_set_target_env', None, ptr, number, number)(self.options, 1, 450)
        for option in ('auto_bind_uniforms', 'auto_map_locations'):
            bind('compile_options_set_' + option, None, ptr, c.c_bool)(self.options, True)
        self.compile = bind('compile_into_spv', ptr, ptr, string, size, number, string, string, ptr)
        self.status = bind('result_get_compilation_status', number, ptr)
        self.errors = bind('result_get_error_message', string, ptr)
        self.data = bind('result_get_bytes', ptr, ptr)
        self.length = bind('result_get_length', size, ptr)
        self.free = bind('result_release', None, ptr)
        self.release = bind('compiler_release', None, ptr)
        self.free_options = bind('compile_options_release', None, ptr)

    @lru_cache(maxsize=None)
    def stage(self, source, kind):
        result = self.compile(self.handle, source, len(source), kind, b'JSD', b'main', self.options)
        if not result:
            raise RuntimeError("shaderc could not compile stage")
        try:
            if self.status(result):
                raise ValueError(self.errors(result).decode())
            size = self.length(result)
            return struct.unpack('<%dI' % (size // 4), c.string_at(self.data(result), size))
        finally:
            self.free(result)

    def close(self):
        self.free_options(self.options)
        self.release(self.handle)


def variants(executable):
    fields = subprocess.check_output([executable]).split(b'\0')
    if fields.pop() != b'' or not fields or len(fields) % 4:
        raise ValueError('Malformed shader stage catalogue')
    return zip(fields[::4], fields[1::4], fields[2::4], fields[3::4])


def interfaces(words):
    """Locate OpDecorate operands, including fixed-size uniform arrays.

    The desktop GL profile uses actual locations for plain uniforms. Two
    independently compiled stages can assign different ones to a shared name.
    Preserve vertex attributes and render target slots exactly as authored.
    """
    if words[0] != 0x07230203:
        raise ValueError("Invalid SPIR-V module")
    names, variables, locations, bindings, constants, pointers, arrays = {}, {}, {}, {}, {}, {}, {}
    at = 5
    while at < len(words):
        number, op = divmod(words[at], 65536)
        if not number or at + number > len(words):
            raise ValueError("Invalid SPIR-V instruction")
        args = words[at + 1:at + number]
        if op == 5:  # OpName
            names[args[0]] = struct.pack('<%dI' % (number - 2), *args[1:]).rstrip(b'\0').decode()
        elif op == 28:  # OpTypeArray
            arrays[args[0]] = args[2]
        elif op == 32:  # OpTypePointer
            pointers[args[0]] = args[2]
        elif op == 43:  # OpConstant
            constants[args[1]] = args[2]
        elif op == 59:  # OpVariable
            variables[args[1]] = (args[2], args[0])
        elif op == 71:  # OpDecorate
            if args[1] == 30:
                locations[args[0]] = at + 3
            elif args[1] == 33:
                bindings[args[0]] = at + 3
        at += number
    for target, location in locations.items():
        storage, pointer = variables[target]
        typ = pointers[pointer]
        count = constants[arrays[typ]] if typ in arrays else 1
        name = names[target]
        if not name.isidentifier() or not 1 <= count <= 1024:
            raise ValueError(f'Unsupported GL interface {name}')
        yield storage, name, location, count, bindings.get(target)


def connect(vertex, fragment, control=(), evaluation=()):
    uniforms, outputs = {}, {}
    first = 0
    for stage in (vertex, control, evaluation, fragment):
        if not stage:
            continue
        inputs, outputs = outputs, {}
        for storage, name, location, size, binding in interfaces(stage):
            if storage == 0:  # UniformConstant
                if name not in uniforms:
                    uniforms[name] = (first, size)
                    first += size
                if uniforms[name][1] != size:
                    raise ValueError(f'Inconsistent uniform array {name}')
                stage[location] = uniforms[name][0]
                # Samplers start at texture zero, as with GLSL. The engine
                # assigns their final units on first use. Buffer block
                # bindings stay untouched, as does image unit zero.
                if binding is not None:
                    stage[binding] = 0
            elif storage == 3:
                outputs[name] = stage[location]
            elif stage is not vertex and vertex and storage == 1:
                stage[location] = inputs[name]
    return uniforms


def source_key(vertex, fragment, control, evaluation):
    result = 14695981039346656037
    for byte in b'\0'.join((vertex, fragment, control, evaluation)):
        result = ((result ^ byte) * 1099511628211) & 0xffffffffffffffff
    return result


def generate(compiler, executable, dest):
    modules, programs = {}, {}
    for vs, fs, tc, te in variants(executable):
        sources = (vs, fs, tc, te)
        kinds = (0, 1 if vs else 2, 4, 5)
        stages = [list(compiler.stage(src, kind)) if src else [] for src, kind in zip(sources, kinds)]
        uniforms = connect(*stages)
        key = source_key(*sources)
        if key in programs:
            raise ValueError("Duplicate GL variant key")
        # Include the actual bytecode in the driver cache identity. Never
        # use location metadata from an older driver binary or a GLSL link.
        identity = hashlib.sha256()
        names = []
        for stage in stages:
            if stage:
                payload = struct.pack('<%dI' % len(stage), *stage)
                identity.update(payload)
                names.append(modules.setdefault(payload, 'module%d' % len(modules)))
            else:
                names.append('{}')
        programs[key] = (uniforms, identity.hexdigest(), names)
    lines = ['// Generated from JSD built-in GL stages.']
    for payload, name in modules.items():
        lines.append('static constexpr std::uint32_t %s[]{' % name)
        words = struct.unpack('<%dI' % (len(payload) // 4), payload)
        for start in range(0, len(words), 24):
            lines.append(','.join(str(n) for n in words[start:start + 24]) + ',')
        lines.append('};')
    records = []
    for i, (key, (uniforms, identity, names)) in enumerate(programs.items()):
        slot = '{}'
        if uniforms:
            slot = f'params{i}'
            lines.append('static constexpr Parameter %s[]{' % slot)
            for name, (location, size) in uniforms.items():
                lines.append('{"%s",%d,%d},' % (name, location, size))
            lines.append('};')
        records.append('{%dull,"GL-SPV-1-%s",%s,%s},' % (key, identity, ','.join(names), slot))
    lines.extend(['static constexpr Program programs[]{', *records, '};'])
    dest.write_text('\n'.join(lines) + '\n', encoding='ascii')
    print(f'Compiled {len(programs)} OpenGL programs from {len(modules)} distinct SPIR-V modules')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library')
    parser.add_argument('--catalogue', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    compiler = Compiler(args.library)
    try:
        if args.catalogue:
            generate(compiler, args.catalogue, args.output)
        else:
            compiler.stage(b'#version 460 core\nvoid main(){gl_Position=vec4(0.0);}', 0)
    finally:
        compiler.close()


if __name__ == '__main__':
    main()
