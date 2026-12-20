#!/usr/bin/env python3
"""Embed build-time DXIL or DXBC in the Windows renderer."""

import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dxbc', action='store_true', help='emit the Shader Model 5 compatibility table')
    parser.add_argument('header', type=Path)
    parser.add_argument('shaders', type=Path, nargs='+')
    args = parser.parse_args()

    lines = ['#pragma once', '#include <array>', 'namespace rf::gfx::dx12 {']
    if args.dxbc:
        lines = ['#pragma once', '#include <array>', '#include <span>', '#include <string_view>',
                 'namespace rf::gfx::dx11::cooked {']
    table = []
    symbols = set()
    for shader in args.shaders:
        name = shader.stem
        if args.dxbc:
            name, _, profile = name.partition('.')
            if profile not in ('vs_5_0', 'ps_5_0'):
                parser.error(f'invalid DXBC profile: {shader}')
            table.append(f'    if (entry=="{name}" && stage=="{profile}") return {name};')
        binary = shader.read_bytes()
        if not name.isidentifier() or name in symbols or not binary.startswith(b'DXBC'):
            parser.error(f'invalid Direct3D container or shader symbol: {shader}')
        symbols.add(name)
        lines.append(f'inline constexpr std::array<unsigned char, {len(binary)}> {name}{{{{')
        for start in range(0, len(binary), 24):
            lines.append('    ' + ','.join(str(byte) for byte in binary[start:start + 24]) + ',')
        lines.append('}};')
    if args.dxbc:
        lines.append('inline std::span<const unsigned char> lookup(std::string_view entry, std::string_view stage) {')
        lines.extend(table)
        lines.extend(['    return {};', '}'])
    lines.append('}')
    args.header.write_text('\n'.join(lines) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
