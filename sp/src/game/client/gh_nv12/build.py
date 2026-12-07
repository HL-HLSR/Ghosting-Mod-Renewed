"""Builds gh_demo_render_shaders.h: the two -ghrender NV12 pixel shaders as the engine's .vcs files.

    python build.py [path to fxc.exe]

fxc.exe is the Windows SDK's (ps_2_0). A .vcs here is what shadercompile.exe writes for a shader
with one combo (compare sp/game/mod_hl2/shaders/fxc/sdk_bloomadd_ps20.vcs; `python build.py --read
file.vcs` prints one): the header of public/materialsystem/shader_vcs_version.h, one static combo,
one LZMA block holding (combo id, size, bytecode).
"""
import glob
import lzma
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FILTER = {"id": lzma.FILTER_LZMA1, "dict_size": 1 << 18, "lc": 3, "lp": 0, "pb": 2}
LZMA_BLOCK = 0x40000000


def vcs(bytecode):
    inner = struct.pack("<II", 0, len(bytecode)) + bytecode
    packed = lzma.compress(inner, format=lzma.FORMAT_RAW, filters=[FILTER])
    props = bytes([(FILTER["pb"] * 5 + FILTER["lp"]) * 9 + FILTER["lc"]]) + struct.pack("<I", FILTER["dict_size"])
    block = b"LZMA" + struct.pack("<II", len(inner), len(packed)) + props + packed
    combos = struct.pack("<I", LZMA_BLOCK | len(block)) + block + struct.pack("<I", 0xFFFFFFFF)
    first = 28 + 16 + 4  # header, two combo records, the count of aliases
    head = struct.pack("<iiiIIII", 6, 1, 1, 0, 0, 2, 0)
    return head + struct.pack("<IIII", 0, first, 0xFFFFFFFF, first + len(combos)) + struct.pack("<I", 0) + combos


def read(data):
    version, total, dynamic, flags, centroid, count, crc = struct.unpack_from("<iiiIIII", data, 0)
    records = [struct.unpack_from("<II", data, 28 + 8 * i) for i in range(count)]
    (aliases,) = struct.unpack_from("<I", data, 28 + 8 * count)
    print(f"version={version} combos={total} dynamic={dynamic} flags={flags} static={records} aliases={aliases} size={len(data)}")
    at = records[0][1]
    (size,) = struct.unpack_from("<I", data, at)
    assert size & LZMA_BLOCK and data[at + 4:at + 8] == b"LZMA", "not one LZMA block"
    actual, packed = struct.unpack_from("<II", data, at + 8)
    prop, dict_size = struct.unpack_from("<BI", data, at + 16)
    filt = {"id": lzma.FILTER_LZMA1, "dict_size": dict_size, "lc": prop % 9, "lp": prop // 9 % 5, "pb": prop // 45}
    inner = lzma.LZMADecompressor(format=lzma.FORMAT_RAW, filters=[filt]).decompress(data[at + 21:at + 21 + packed], actual)
    combo, length = struct.unpack_from("<II", inner, 0)
    print(f"block={size & 0x3FFFFFFF} actual={actual} packed={packed} filter={filt} combo={combo} bytecode={length} "
          f"of {len(inner) - 8} token={inner[8:12].hex()} end={data[at + 4 + (size & 0x3FFFFFFF):].hex()}")
    return inner[8:8 + length]


def compile_shader(fxc, name):
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, name + ".bin")
        subprocess.run([fxc, "/nologo", "/T", "ps_2_0", "/E", "main", "/O3", "/Fo", out, os.path.join(HERE, name + ".hlsl")],
                       check=True, stdout=subprocess.DEVNULL)
        with open(out, "rb") as file:
            return file.read()


def array(name, data):
    rows = [", ".join(f"0x{byte:02x}" for byte in data[i:i + 16]) for i in range(0, len(data), 16)]
    return f"static const unsigned char {name}[] = {{\n    " + ",\n    ".join(rows) + "\n};\n"


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--read":
        with open(sys.argv[2], "rb") as file:
            read(file.read())
        return
    found = sorted(glob.glob(r"C:\Program Files (x86)\Windows Kits\10\bin\*\x86\fxc.exe"))
    fxc = sys.argv[1] if len(sys.argv) > 1 else found[-1]
    text = "// Made by gh_nv12/build.py from gh_nv12/*.hlsl: do not edit.\n#pragma once\n"
    for name, symbol in (("gh_nv12y", "g_GhNv12YVcs"), ("gh_nv12uv", "g_GhNv12UvVcs")):
        bytecode = compile_shader(fxc, name)
        data = vcs(bytecode)
        assert read(data) == bytecode
        text += array(symbol, data)
    with open(os.path.join(HERE, "..", "gh_demo_render_shaders.h"), "w", newline="\r\n") as file:
        file.write(text)


main()
