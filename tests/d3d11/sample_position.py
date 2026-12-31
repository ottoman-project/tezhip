#!/usr/bin/env python3
"""sample_position.py IN OUT: copies DXBC container IN to OUT with its pixel program's SV_Position declared with sample
interpolation (dcl_input_ps_siv's mode LINEAR_SAMPLE, 6, for LINEAR, 2, as vkd3d-compiler declares it, or
LINEAR_NOPERSPECTIVE_SAMPLE, 7, for LINEAR_NOPERSPECTIVE, 4, as fxc does), checksum
recomputed (fxc_position.checksum). HLSL's `sample float4 pos : SV_Position`, which vkd3d-compiler does not take;
tests/d3d11/centres.sh makes tests/d3d11/centres.c's fixture of it."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fxc_position import checksum  # noqa: E402

DCL_INPUT_PS_SIV = 100
NAME_POSITION = 1
SAMPLED = {2: 6, 4: 7}


def main():
    source, target = sys.argv[1], sys.argv[2]
    data = bytearray(Path(source).read_bytes())
    count = struct.unpack_from('<I', data, 28)[0]
    changed = 0
    for k in range(count):
        offset = struct.unpack_from('<I', data, 32 + 4 * k)[0]
        tag = bytes(data[offset:offset + 4])
        if tag not in (b'SHEX', b'SHDR'):
            continue
        size = struct.unpack_from('<I', data, offset + 4)[0]
        at = offset + 8 + 8   # past the chunk header, the version token and the length token
        end = offset + 8 + size
        while at < end:
            token = struct.unpack_from('<I', data, at)[0]
            opcode = token & 0x7ff
            length = (token >> 24) & 0x7f
            mode = (token >> 11) & 0xf
            if opcode == DCL_INPUT_PS_SIV and mode in SAMPLED:
                name = struct.unpack_from('<I', data, at + 4 * (length - 1))[0]
                if name == NAME_POSITION:
                    struct.pack_into('<I', data, at, (token & ~(0xf << 11)) | (SAMPLED[mode] << 11))
                    changed += 1
            if length == 0:
                break
            at += 4 * length
    if changed != 1:
        sys.exit(f'{source}: {changed} SV_Position declarations changed, expected 1')
    struct.pack_into('<4I', data, 4, *checksum(data))
    Path(target).write_bytes(data)


if __name__ == '__main__':
    main()
