#!/usr/bin/env python3
"""Regenerate res/gen_resources(.x64)?.res from the native-format sources in res/.

Sources of truth (all committed to the repo, no original exe needed):
  res/assets/      native-format leaf resources (png / bmp / ico / fx / x)
  res/templates/   dialogs.rc / menus.rc - the .rc source text for the 48
                   RT_DIALOG (600..817) and 2 RT_MENU (SAMPLE02[E])
                   templates; compiled with rc.exe (Windows SDK) at gen /
                   verify time, re-emitting the original template bytes
                   verbatim (scripts/dialog_rc.py verifies that round-trip)
  res/mmd_manifest.xml / res/mmd_manifest_x64.xml

The .res files are COFF object resources assembled here directly (only the
two template .rc files go through rc.exe), in the exact record order of the
original MikuMikuDance.exe .rsrc tree so that the linked resources stay
byte-identical to the original binary:
  PNG(string) XFILE(string) BITMAP ICON MENU DIALOG RCDATA GROUP_ICON MANIFEST

Embedding is byte-exact per leaf:
  .png / .fx / .x / .xml                   -> file bytes verbatim
  dialogs.rc / menus.rc                    -> compiled by rc.exe; the emitted
                                              template blobs are byte-ident
                                              ical to the original ones
  .bmp                                     -> file bytes minus the 14-byte
                                              BITMAPFILEHEADER (RT_BITMAP is
                                              a bare DIB)
  .ico                                     -> split into RT_ICON 1..6 (image
                                              blobs) + RT_GROUP_ICON 100
                                              (ICONDIR + first 12 bytes of
                                              each ICONDIRENTRY + WORD id)

Usage (gen/verify need rc.exe from a Windows 10 SDK, or RC_EXE set):
  python scripts/gen_resources.py init    # one-shot: res/rsrc/ -> res/assets/
                                          # (+ extract x64 manifest)
  python scripts/gen_resources.py gen      # rewrite res/gen_resources*.res
  python scripts/gen_resources.py verify   # gen + byte-compare, no writes
"""
import argparse
import os
import struct
import sys

import dialog_rc  # sibling script: rc.exe location + .rc compile + .res parse

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RES = os.path.join(ROOT, "res")

RT_BITMAP, RT_ICON, RT_MENU, RT_DIALOG = 2, 3, 4, 5
RT_RCDATA, RT_GROUP_ICON, RT_MANIFEST = 10, 14, 24
LANG_JP, LANG_EN = 0x411, 0x409

APP_ICON = "assets/app.ico"

# (type, name, lang, path relative to res/) - order defines the .res record
# order and MUST match the original .rsrc tree.  Dialog/menu template paths
# are expanded by glob in record_specs() below.
PNG_MAP = [
    (102, "hud_sprites.png"),        # viewport HUD sprite sheet (OverlayTexture)
    (103, "toon00.png"),             # default toon ramp, slot 0
    (104, "toon01.png"),             # data/toonNN.bmp fallbacks, slots 1..10
    (105, "toon02.png"),
    (106, "toon03.png"),
    (107, "toon04.png"),
    (108, "toon05.png"),
    (109, "toon06.png"),
    (110, "toon07.png"),
    (111, "toon08.png"),
    (112, "toon09.png"),
    (113, "toon10.png"),
    (114, "accessory_helper.png"),   # accessory placement helper texture
]


_templates = None


def templates():
    """Compile res/templates/**/*.rc once -> {(rt, name): template blob}.

    Lazy so `init` (which never touches templates) runs without an SDK;
    gen/verify compile through rc.exe - see scripts/dialog_rc.py for why
    the emitted bytes are the original ones verbatim.
    """
    global _templates
    if _templates is None:
        rcexe = dialog_rc.find_rcexe()
        if not rcexe:
            sys.exit("error: compiling res/templates/**/*.rc needs rc.exe "
                     "from a Windows 10 SDK (or set RC_EXE)")
        _templates = {(typ[1], name[1]): blob
                      for (typ, name), blob
                      in dialog_rc.compile_templates(rcexe).items()}
    return _templates


def dialog_ids():
    return sorted(n for t, n in templates() if t == RT_DIALOG)


def record_specs(manifest, profile="full"):
    """Yield (type, name, lang, res-relative path) in .rsrc tree order.

    A None path marks a template record: its blob comes from compiling the
    res/templates/**/*.rc sources (see templates()).
    """
    for rid, fname in PNG_MAP:
        yield ("PNG", rid, LANG_JP, f"assets/{fname}")
    yield ("XFILE", 115, LANG_JP, "assets/axis.x")
    yield (RT_BITMAP, 101, LANG_JP, "assets/sidebar_icon_sheet.bmp")
    yield (RT_BITMAP, 119, LANG_JP, "assets/playing_indicator.bmp")
    for i in range(1, 7):                     # RT_ICON leaves from app.ico
        yield (RT_ICON, i, LANG_JP, APP_ICON)
    for nm in ("SAMPLE02", "SAMPLE02E"):
        yield (RT_MENU, nm, LANG_JP, None)
    for did in dialog_ids():
        yield (RT_DIALOG, did, LANG_JP, None)
    shaders = "assets/original" if profile == "mmd932" else "assets"
    yield (RT_RCDATA, 117, LANG_JP, f"{shaders}/skin_effect_sm2.fx")
    yield (RT_RCDATA, 118, LANG_JP, f"{shaders}/skin_effect_sm3.fx")
    if profile == "full":
        # The peeling effect extends HLSL, never compiled effect bytecode.
        yield (RT_RCDATA, 120, LANG_JP, f"{shaders}/skin_effect_sm3.fx")
    yield (RT_GROUP_ICON, 100, LANG_JP, APP_ICON)
    yield (RT_MANIFEST, 1, LANG_EN, manifest)


# --------------------------------------------------------------------------
# native-format loaders
# --------------------------------------------------------------------------

def load_bitmap(path):
    """RT_BITMAP = bare DIB; the .bmp on disk adds a BITMAPFILEHEADER."""
    data = open(path, "rb").read()
    if data[:2] != b"BM":
        raise ValueError(f"{path}: not a BMP")
    blob = data[14:]
    bi_size, _, _, _, bpp = struct.unpack_from("<IiiHH", blob, 0)
    clr_used = struct.unpack_from("<I", blob, 32)[0]
    palette = clr_used or (1 << bpp if bpp <= 8 else 0)
    off_bits = 14 + bi_size + 4 * palette
    if off_bits > len(data):
        raise ValueError(f"{path}: bfOffBits {off_bits} beyond EOF {len(data)}")
    return blob


def load_ico_images(path):
    """Return [(id, image_bytes)] and the RT_GROUP_ICON blob for app.ico."""
    data = open(path, "rb").read()
    reserved, ico_type, count = struct.unpack_from("<HHH", data, 0)
    if reserved != 0 or ico_type != 1:
        raise ValueError(f"{path}: not an ICO")
    entries = []
    group = bytearray(data[:6])              # ICONDIR == GRPICONDIR prefix
    for i in range(count):
        e = data[6 + i * 16:6 + i * 16 + 16]
        size, offset = struct.unpack_from("<II", e, 8)
        rid = i + 1                          # file order == RT_ICON id order
        entries.append((rid, data[offset:offset + size]))
        group += e[:12] + struct.pack("<H", rid)
    return entries, bytes(group)


# --------------------------------------------------------------------------
# COFF .res writer (record layout as emitted by rc.exe / the original dump)
# --------------------------------------------------------------------------

def res_field(val):
    """One type/name field of a .res record: ordinal or padded UTF-16 string."""
    if isinstance(val, int):
        return struct.pack("<HH", 0xFFFF, val)
    enc = val.encode("utf-16le") + b"\x00\x00"
    return enc + b"\x00" * ((-len(enc)) % 4)


def render_res(records):
    out = bytearray()
    # 32-byte zero sentinel record rc.exe leads the file with
    out += struct.pack("<II", 0, 32)
    out += struct.pack("<HH", 0xFFFF, 0) * 2
    out += struct.pack("<IHHII", 0, 0, 0, 0, 0)
    for t, n, lang, blob in records:
        head = bytearray()
        head += res_field(t)
        head += res_field(n)
        head += b"\x00" * ((-len(head)) % 4)
        head += struct.pack("<IHHII", 0, 0x1030, lang, 0, 0)
        out += struct.pack("<II", len(blob), 8 + len(head))
        out += head + blob
        out += b"\x00" * ((-len(blob)) % 4)
    return bytes(out)


def compress_lznt1_effect(blob):
    """Wrap precompiled D3DX9 bytecode in an LFX1 (LZNT1) container."""
    if os.name != "nt" or len(blob) < 64:
        return blob
    import ctypes
    ntdll = ctypes.windll.ntdll
    # Spend more time packing at build time. Both engines produce LZNT1
    # streams for the same runtime decoder and preserve the FX bytecode.
    fmt = 0x0102  # COMPRESSION_FORMAT_LZNT1 | COMPRESSION_ENGINE_MAXIMUM
    ws = ctypes.c_ulong()
    fs = ctypes.c_ulong()
    if ntdll.RtlGetCompressionWorkSpaceSize(fmt, ctypes.byref(ws), ctypes.byref(fs)) != 0:
        fmt = 0x0002
        if ntdll.RtlGetCompressionWorkSpaceSize(fmt, ctypes.byref(ws), ctypes.byref(fs)) != 0:
            return blob
    work = ctypes.create_string_buffer(ws.value)
    out = ctypes.create_string_buffer(len(blob))
    out_size = ctypes.c_ulong()
    st = ntdll.RtlCompressBuffer(
        fmt, blob, len(blob), out, len(blob), 4096, ctypes.byref(out_size), work)
    if st != 0 or out_size.value + 8 >= len(blob):
        return blob
    return b"LFX1" + struct.pack("<I", len(blob)) + out.raw[:out_size.value]


def build_records(manifest, profile="full", compile_effects=False, cache_dir=None, verify_only=False):
    ico_images, ico_group = load_ico_images(os.path.join(RES, APP_ICON))
    images = {rid: blob for rid, blob in ico_images}
    tmpl = templates()
    records = []
    for t, n, lang, rel in record_specs(manifest, profile):
        if rel is None:                       # template from the .rc sources
            blob = tmpl[(t, n)]
        else:
            path = os.path.join(RES, rel)
            if t == RT_BITMAP:
                blob = load_bitmap(path)
            elif t == RT_ICON:
                blob = images[n]
            elif t == RT_GROUP_ICON:
                blob = ico_group
            else:
                blob = open(path, "rb").read()
        if t == RT_RCDATA and n == 120:
            extension_path = os.path.join(ROOT, "src/render/transparent_peeling_shader.inc")
            extension = open(extension_path, "rb").read().strip()
            opening, closing = b'R"MDSPEEL(', b')MDSPEEL"'
            if not extension.startswith(opening) or not extension.endswith(closing):
                raise ValueError(f"{extension_path}: invalid peeling shader literal")
            blob = blob.rstrip(b"\0") + extension[len(opening):-len(closing)]
        if compile_effects and t == RT_RCDATA and n in (117, 118, 120):
            from compile_effect import compile_effect
            blob = compress_lznt1_effect(compile_effect(blob, cache_dir, verify_only))
        records.append((t, n, lang, blob))
    return records


# --------------------------------------------------------------------------
# init: one-shot conversion res/rsrc/ -> res/assets/ (+ x64 manifest)
# --------------------------------------------------------------------------

def bmp_file_header(dib):
    bi_size, _, _, _, bpp = struct.unpack_from("<IiiHH", dib, 0)
    clr_used = struct.unpack_from("<I", dib, 32)[0]
    palette = clr_used or (1 << bpp if bpp <= 8 else 0)
    return (b"BM" + struct.pack("<IHHI", 14 + len(dib), 0, 0,
                                14 + bi_size + 4 * palette))


def cmd_init():
    rsrc = os.path.join(RES, "rsrc")
    assets = os.path.join(RES, "assets")
    os.makedirs(assets, exist_ok=True)

    for rid, fname in PNG_MAP:
        src = os.path.join(rsrc, "PNG", f"{rid}_{LANG_JP:04X}.bin")
        dst = os.path.join(assets, fname)
        blob = open(src, "rb").read()
        assert blob[:8] == b"\x89PNG\r\n\x1a\n", f"{src}: not a PNG"
        open(dst, "wb").write(blob)

    simple = [
        ("XFILE", 115, "axis.x"),
        ("RCDATA", 117, "skin_effect_sm2.fx"),
        ("RCDATA", 118, "skin_effect_sm3.fx"),
    ]
    for rtype, rid, fname in simple:
        src = os.path.join(rsrc, rtype, f"{rid}_{LANG_JP:04X}.bin")
        open(os.path.join(assets, fname), "wb").write(open(src, "rb").read())

    for rid, fname in ((101, "sidebar_icon_sheet.bmp"),
                       (119, "playing_indicator.bmp")):
        dib = open(os.path.join(rsrc, "BITMAP",
                                f"{rid}_{LANG_JP:04X}.bin"), "rb").read()
        open(os.path.join(assets, fname), "wb").write(
            bmp_file_header(dib) + dib)

    # app.ico: reassemble from RT_GROUP_ICON 100 + RT_ICON 1..6
    group = open(os.path.join(rsrc, "GROUP_ICON",
                              f"100_{LANG_JP:04X}.bin"), "rb").read()
    count = struct.unpack_from("<H", group, 4)[0]
    ico = bytearray(group[:6])
    images, off = [], 6 + 16 * count
    for i in range(count):
        entry = bytearray(group[6 + i * 14:6 + i * 14 + 14])
        rid = struct.unpack_from("<H", entry, 12)[0]
        blob = open(os.path.join(rsrc, "ICON",
                                 f"{rid}_{LANG_JP:04X}.bin"), "rb").read()
        images.append(blob)
        ico += entry[:12] + struct.pack("<I", off)   # ICONDIRENTRY = 16 bytes
        off += len(blob)
    for blob in images:
        ico += blob
    open(os.path.join(assets, "app.ico"), "wb").write(bytes(ico))

    # x64 manifest: extract the <assembly> blob from the committed x64 .res
    res64 = open(os.path.join(RES, "gen_resources_x64.res"), "rb").read()
    i = res64.find(b"<assembly")
    j = res64.find(b"</assembly>", i)
    open(os.path.join(RES, "mmd_manifest_x64.xml"), "wb").write(
        res64[i:j + len(b"</assembly>")])
    print(f"init: wrote res/assets/, res/mmd_manifest_x64.xml")


def run_gen(verify_only=False, output_dir=None, profile="full", compile_effects=False, use_cache=True):
    output_dir = output_dir or RES
    cache_dir = None
    if compile_effects and use_cache and os.path.normcase(os.path.realpath(output_dir)) != os.path.normcase(os.path.realpath(RES)):
        cache_dir = os.path.join(output_dir, "effect-cache")
    if not verify_only:
        os.makedirs(output_dir, exist_ok=True)
    ok = True
    for manifest, out in (("mmd_manifest.xml", "gen_resources.res"),
                          ("mmd_manifest_x64.xml", "gen_resources_x64.res")):
        want = render_res(build_records(manifest, profile, compile_effects, cache_dir, verify_only))
        out_path = os.path.join(output_dir, out)
        try:
            with open(out_path, "rb") as existing:
                have = existing.read()
        except FileNotFoundError:
            if verify_only:
                print(f"{out}: MISSING")
                ok = False
                continue
            have = None
        if want == have:
            print(f"{out}: byte-identical ({len(have)} bytes)")
        elif verify_only:
            first_diff = next((i for i, (a, b) in enumerate(zip(want, have))
                               if a != b), min(len(want), len(have)))
            print(f"{out}: MISMATCH (first diff at {first_diff})")
            ok = False
        else:
            open(out_path, "wb").write(want)
            print(f"{out}: rewritten ({len(want)} bytes)")
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cmd", choices=["init", "gen", "verify"])
    ap.add_argument("--output-dir", help="Generated resource directory; defaults to res/")
    ap.add_argument("--profile", choices=["full", "mmd932"], default="full")
    ap.add_argument("--compile-effects", action="store_true", help="Embed precompiled D3DX9 effects")
    ap.add_argument("--no-effect-cache", action="store_true", help="Ignore the build directory's FX cache")
    args = ap.parse_args()
    if args.cmd == "init":
        cmd_init()
        return 0
    return 0 if run_gen(verify_only=(args.cmd == "verify"),
                       output_dir=args.output_dir, profile=args.profile,
                       compile_effects=args.compile_effects, use_cache=not args.no_effect_cache) else 1


if __name__ == "__main__":
    sys.exit(main())
