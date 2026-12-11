#!/usr/bin/env python3
"""Embed DXC output in the Windows renderer without a runtime shader compiler."""

import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('header', type=Path)
    parser.add_argument('shaders', type=Path, nargs='+')
    args = parser.parse_args()

    lines = ['#pragma once', '#include <array>', 'namespace rf::gfx::dx12 {']
    symbols = set()
    for shader in args.shaders:
        name = shader.stem
        binary = shader.read_bytes()
        if not name.isidentifier() or name in symbols or not binary.startswith(b'DXBC'):
            parser.error(f'invalid DXIL container or shader symbol: {shader}')
        symbols.add(name)
        lines.append(f'inline constexpr std::array<unsigned char, {len(binary)}> {name}{{{{')
        for start in range(0, len(binary), 24):
            lines.append('    ' + ','.join(str(byte) for byte in binary[start:start + 24]) + ',')
        lines.append('}};')
    lines.append('}')
    args.header.write_text('\n'.join(lines) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
