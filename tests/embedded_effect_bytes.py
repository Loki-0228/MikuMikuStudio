"""Decode the actual full-profile DX9 effects using the host's LZNT1 format."""
import ctypes
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from compile_effect import compile_effect
from dialog_rc import parse_res


def unpack(blob, expected):
    if len(blob) < 8 or blob[:4] != b"LFX1" or struct.unpack_from("<I", blob, 4)[0] != expected:
        raise ValueError("missing or invalid LFX1 header")
    out = ctypes.create_string_buffer(expected)
    written = ctypes.c_ulong()
    status = ctypes.windll.ntdll.RtlDecompressBuffer(
        2, out, expected, blob[8:], len(blob) - 8, ctypes.byref(written))
    if status != 0 or written.value != expected:
        raise ValueError(f"LZNT1 decompression failed (status {status}, {written.value} bytes)")
    return out.raw


def verify(path):
    records = parse_res(path.read_bytes())
    assets = ROOT / "res/assets"
    sm3 = (assets / "skin_effect_sm3.fx").read_bytes()
    extension = (ROOT / "src/render/transparent_peeling_shader.inc").read_bytes().strip()
    opening, closing = b'R"MDSPEEL(', b')MDSPEEL"'
    if not extension.startswith(opening) or not extension.endswith(closing):
        raise ValueError("invalid peeling shader source")
    sources = {117: (assets / "skin_effect_sm2.fx").read_bytes(), 118: sm3,
               120: sm3.rstrip(b"\0") + extension[len(opening):-len(closing)]}
    for number, source in sources.items():
        blob, = records[(("ord", 10), ("ord", number))]
        expected = compile_effect(source, path.parent / "effect-cache", read_only=True)
        if unpack(blob, len(expected)) != expected:
            raise ValueError(f"RCDATA {number} differs from its compiled effect")
        print(f"PASS RCDATA {number} packed={len(blob)} decoded={len(expected)} identical bytes")


if __name__ == "__main__":
    verify(Path(sys.argv[1]))
