"""Generate original PMX/PMD/X fixtures and exercise the real scene ABI."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import sys

p = struct.pack
def text(value):
    encoded = value.encode("utf-16-le")
    return p("<i", len(encoded)) + encoded

VSQ_FACES = ("あ", "い", "う", "お")

def pmx(include_face_row=False, include_vsq_faces=False, include_bone_row=False, materials=((15, 6),),
        texture_name="color.bmp", morph21=False):
    if morph21 and include_bone_row:
        raise ValueError("The PMX 2.1 impulse fixture needs the rigid body table")
    data = bytearray(b"PMX " + p("<f", 2.1 if morph21 else 2.0) + bytes([8, 0, 1, 1, 1, 1, 1, 1, 1]))
    for name in ("接口测试", "ABI geometry", "", ""):
        data += text(name)
    data += p("<i", 5)
    for kind in range(5):
        data += p("<12fB", kind, kind + 4, 0, 0, 0, -1, .25, .75, 1, 2, 3, 4, min(kind, 2) if kind == 4 else kind)
        if kind == 0:
            data += p("<b", 0)
        elif kind in (1, 3):
            data += p("<2bf", 0, 1, .25)
            if kind == 3:
                data += p("<9f", 1, 2, 3, 4, 5, 6, 8, 9, 10)
        else:
            data += p("<4b4f", 0, 1, 2, 3, .1, .2, .3, .4)
        data += p("<f", .5)
    data += p("<i6Bi", 6, 0, 1, 2, 2, 3, 4, 1) + text(texture_name)
    data += p("<i", len(materials))
    for flags, count in materials:
        data += text("材质") + text("material")
        data += p("<11fB5fbbBBB", .8, .7, .6, 1, .1, .2, .3, 8, .4, .3, .2,
                  flags, 0, 0, 0, 1, .5, 0, -1, 0, 1, 0)
        data += text("") + p("<i", count)
    data += p("<i", 4)
    for i in range(4):
        data += text("骨骼" + str(i)) + text("bone" + str(i))
        flags = 30 if include_bone_row and i == 1 else 26
        data += p("<3fbiH3f", 0, i, 0, i - 1, 0, flags, 0, 1, 0)
    data += p("<i", 6 + (4 if morph21 else 0) + (len(VSQ_FACES) if include_vsq_faces else 0))
    data += text("vertex") + text("") + p("<BBiB3f", 4, 1, 1, 0, 1, 0, 0)
    data += text("uv") + text("") + p("<BBiB4f", 4, 3, 1, 0, .1, .2, 0, 0)
    data += text("uv1") + text("") + p("<BBiB4f", 4, 4, 1, 0, .1, .2, .3, .4)
    data += text("material") + text("") + p("<BBibB28f", 4, 8, 1, 0, 1, *([.1] * 28))
    data += text("bone") + text("") + p("<BBib7f", 4, 2, 1, 1, 1, 2, 3, 0, 0, 0, 1)
    data += text("group") + text("") + p("<BBibf", 4, 0, 1, 0, .5)
    if morph21:
        data += text("flip") + text("") + p("<BBibfbfbf", 3, 9, 3, 4, -.125, 0, 1.375, 4, .25)
        data += text("impulse") + text("") + p("<BBi", 2, 10, 3)
        data += p("<bB6f", 2, 1, 1, -2, 3.5, -4.25, 5, -6)
        data += p("<bB6f", 1, 0, *([0.] * 6))
        data += p("<bB6f", -1, 0, 0, .125, .5, 0, -.5, .25)
        data += text("empty-flip") + text("") + p("<BBi", 4, 9, 0)
        data += text("empty-impulse") + text("") + p("<BBi", 4, 10, 0)
    if include_vsq_faces:
        for face in VSQ_FACES:
            data += text(face) + text("") + p("<BBiB3f", 3, 1, 1, 0, .1, 0, 0)
    if include_face_row or include_bone_row:
        data += p("<i", 2 + include_bone_row)
        data += text("Root") + text("Root") + p("<Bi", 1, 0)
        if include_face_row:
            data += text("Expressions") + text("Expressions") + p("<BiBb", 1, 1, 1, 0)
        else:
            data += text("Facial") + text("Facial") + p("<Bi", 1, 0)
        if include_bone_row:
            data += text("Bones") + text("Bones") + p("<BiBb", 0, 1, 0, 1)
    else:
        data += p("<i", 0)
    if include_bone_row:
        data += p("<ii", 0, 0)
        return data
    data += p("<i", 3)
    for i in range(3):
        data += text("rigid" + str(i)) + text("")
        data += p("<bBHB14fB", i, i, 0xffff, i, .5, 1, 1.5,
                  i, i + 4, 0, .1 * i, .2 * i, .3 * i, 2, .1, .2, .3, .4, i)
    data += p("<i", 1) + text("joint") + text("") + p("<Bbb24f", 0, 0, 1,
        .5, 4.5, 0, .05, .1, .15, -1, -2, -3, 1, 2, 3, -.1, -.2, -.3, .1, .2, .3, 2, 3, 4, 5, 6, 7)
    if morph21:
        data += p("<i", 0)  # soft bodies
    return data

def pmd(include_vsq_faces=False, include_bone_row=False, material_index_counts=(6,), material_edges=None,
        texture_name="color.bmp"):
    fixed = lambda value, size: value.encode("cp932").ljust(size, b"\0")
    data = bytearray(b"Pmd" + p("<f", 1.) + fixed("ABI PMD", 20) + bytes(256))
    positions = [(-6, 4, 0), (-6, 16, 0), (6, 4, 0), (6, 16, 0)]
    data += p("<I", 4)
    for pos in positions:
        data += p("<8fHHBB", *pos, 0, 0, -1, 0, 0, 0, 0, 100, 0)
    data += p("<I6HI", 6, 0, 1, 2, 2, 1, 3, len(material_index_counts))
    if material_edges is None:
        material_edges = [0] * len(material_index_counts)
    for count, edge in zip(material_index_counts, material_edges, strict=True):
        data += p("<11fBBI", .8, .8, .8, 1, 1, 0, 0, 0, .4, .4, .4, 255, edge, count) + fixed(texture_name, 20)
    data += p("<H", 1 + include_bone_row) + fixed("root", 20) + p("<HHBH3f", 65535, 0, 0, 0, 0, 0, 0)
    if include_bone_row:
        data += fixed("move", 20) + p("<HHBH3f", 0, 0, 1, 0, 0, 3, 0)
    data += p("<HH", 0, 2 + (len(VSQ_FACES) if include_vsq_faces else 0))
    data += fixed("base", 20) + p("<IB", 4, 0)
    for i, pos in enumerate(positions):
        data += p("<I3f", i, *pos)
    data += fixed("smile", 20) + p("<IBI3f", 1, 4, 0, 1, 2, 3)
    if include_vsq_faces:
        for face in VSQ_FACES:
            data += fixed(face, 20) + p("<IBI3f", 1, 3, 0, .1, 0, 0)
    data += p("<BHB", 1, 1, include_bone_row)
    if include_bone_row:
        data += fixed("Bones", 50) + p("<IHB", 1, 1, 1)
    else:
        data += p("<I", 0)
    data += p("<B", 0) + bytes(1000) + p("<II", 0, 0)
    return data

def accessory(texture_name="color.bmp"):
    return """xof 0303txt 0032
Mesh triangle {
3;
0.0;0.0;0.0;,1.0;0.0;0.0;,0.0;1.0;0.0;;
1;3;0,1,2;;
MeshNormals {3;0.0;0.0;-1.0;,0.0;0.0;-1.0;,0.0;0.0;-1.0;;1;3;0,1,2;;}
MeshTextureCoords {3;0.0;0.0;,1.0;0.0;,0.0;1.0;;}
MeshMaterialList {1;1;0;;Material {1.0;1.0;1.0;1.0;;8.0;0.2;0.2;0.2;;0.0;0.0;0.0;;TextureFilename {"%s";}}}
}
""" % texture_name

def main():
    binary, output = [Path(value).resolve() for value in sys.argv[1:]]
    output.mkdir(exist_ok=False)
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from pmd_selection_fixtures import make_fixture
    from private_ui_desktop import gui_test_host, private_desktop
    report = {"binary": str(binary), "sha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "cases": []}
    for kind, variant in (("pmx", "morph21"), ("pmx", ""), ("pmd", ""), ("pmx", "missing"), ("pmd", "missing"), ("pmd", "screen")):
        missing, screen = variant == "missing", variant == "screen"
        case = f"{kind}-{variant}" if variant else kind
        folder = output / case
        make_fixture(folder, 255, [""] * 10)
        model = folder / ("model.pmx" if kind == "pmx" else "fixture.pmd")
        model_name = "missing-model.bmp" if missing else "color.bmp"
        accessory_name = "missing-accessory.bmp" if missing else "accessory.bmp"
        if screen:
            model_name = accessory_name = "screen.bmp"
            shutil.copyfile(folder / "color.bmp", folder / model_name)
        model.write_bytes(pmx(texture_name=model_name, morph21=variant == "morph21") if kind == "pmx"
                          else pmd(texture_name=model_name))
        (folder / "triangle.x").write_text(accessory(accessory_name), encoding="ascii")
        if not missing and not screen:
            pixels = bytes((20, 50, 80)) * (8 * 4)
            header = p("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
            header += p("<IiiHHIIiiII", 40, 8, 4, 1, 24, 0, len(pixels), 0, 0, 0, 0)
            (folder / "accessory.bmp").write_bytes(header + pixels)
        (folder / "Data").mkdir()
        (folder / "local").mkdir()
        shutil.copy2(binary, folder / "probe.exe")
        env = os.environ.copy()
        if screen:
            env["MMS_GEOMETRY_SCREEN_TEXTURE"] = "1"
        else:
            env.pop("MMS_GEOMETRY_SCREEN_TEXTURE", None)
        env.update(LOCALAPPDATA=str(folder / "local"), MMS_GEOMETRY_MORPH21=str(int(variant == "morph21")),
                   MMS_SCENE_TEST_MODEL=str(model),
                   MMS_SCENE_TEST_ACCESSORY=str(folder / "triangle.x"), MMS_GEOMETRY_MISSING_TEXTURES=str(int(missing)))
        with private_desktop() as desktop:
            command = [str(folder / "probe.exe"), "--geometry-only", "--test-ui=isolated", "--test-desktop=" + desktop]
            with gui_test_host(command, folder, desktop, env, folder / "result.log") as child:
                status = child.wait(120)
        report["cases"].append({"kind": kind, "variant": variant, "missingTextures": missing, "virtualScreen": screen,
                                 "command": command, "exitCode": status,
                                 "verifiedDesktop": child.actual_desktop,
                                 "modelSha256": hashlib.sha256(model.read_bytes()).hexdigest()})
        print(case, (folder / "result.log").read_text(encoding="utf-8", errors="replace"))
    (output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    sys.exit(any(case["exitCode"] for case in report["cases"]))


if __name__ == '__main__':
    main()
