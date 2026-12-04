"""Compare full accessory motion records against the separately enumerated live scene."""
from hashlib import sha256
import struct


def read_capture(path):
    payload = path.read_bytes()
    cursor = 0

    def take(size):
        nonlocal cursor
        start = cursor
        cursor += size
        if cursor > len(payload):
            raise ValueError(f"Short capture in {path} at {start}")
        return payload[start:cursor]

    if take(8) != b"PKEY0001" or take(4) != struct.pack("<I", 2):
        raise ValueError(f"Unexpected capture envelope in {path}")
    model = take(24)
    bones = [take(16), take(16)]
    children = []
    for _ in range(2):
        child, relation = take(24), take(56)
        count, = struct.unpack("<I", take(4))
        if count > 65536:
            raise ValueError(f"Invalid key count in {path}")
        children.append((child, relation, [take(112) for _ in range(count)]))
    ids = [model[:16], *(child[:16] for child, _, _ in children)]
    if (cursor != len(payload) or len(set(ids)) != 3 or bytes(16) in ids or
            bytes(16) in bones or bones[0] == bones[1] or
            any(ref[16:] == bytes(8) for ref in [model, *(row[0] for row in children)])):
        raise ValueError(f"Invalid live census or unexpected trailing bytes in {path}")
    return model, bones, children


def compare_captures(before, after):
    old_model, old_bones, old_children = read_capture(before)
    new_model, new_bones, new_children = read_capture(after)
    if old_model[:16] != new_model[:16] or old_bones != new_bones:
        raise ValueError("The independently enumerated live model or stable bone IDs changed")
    if old_model[16:] == new_model[16:]:
        raise ValueError("The fixture did not exercise a changed parent generation")
    result = dict(before=str(before), reopened=str(after), oldModelRef=old_model.hex(),
                  reopenedModelRef=new_model.hex(), boneIds=[b.hex() for b in old_bones],
                  keyRecordSize=112, tracks=[], keyBytesCompared=0, currentRelationBytesCompared=0)
    header = lambda size: struct.pack("<IHH", size, 1, 0)
    # These are the fixture's authored signed frames and registered parent bone
    # indices. At frame zero both *registered* keys are detached, independently
    # of the two currently bound live rows.
    fixture = [[(-8, 0), (-4, None), (0, None), (10, 1), (11, None)], [(0, None)]]
    passed = True
    for index, ((old_ref, old_rel, old_keys), (new_ref, new_rel, new_keys)) in enumerate(zip(old_children, new_children)):
        if old_ref[:16] != new_ref[:16] or len(old_keys) != len(new_keys) or len(old_keys) != len(fixture[index]):
            raise ValueError(f"Child identity, order, or registered key count changed at index {index}")
        bone_index = 1 - index
        for relation, model, bones in ((old_rel, old_model, old_bones), (new_rel, new_model, new_bones)):
            expected = header(56) + model + bones[bone_index] + struct.pack("<II", bone_index, 0)
            if relation != expected:
                raise ValueError(f"Unregistered live parent/bone does not match live census at child {index}")
        result["currentRelationBytesCompared"] += len(old_rel)
        track = dict(childId=old_ref[:16].hex(), oldRef=old_ref.hex(), reopenedRef=new_ref.hex(),
                     liveParentBoneIndex=bone_index, beforeRelation=old_rel.hex(),
                     reopenedRelation=new_rel.hex(), keys=[])
        result["tracks"].append(track)
        for (frame, bone), source, target in zip(fixture[index], old_keys, new_keys):
            expected = bytearray(source)
            for key, model, bones in ((source, old_model, old_bones), (target, new_model, new_bones)):
                if (key[:8] != header(112) or key[16:24] != header(96) or
                        struct.unpack_from("<i", key, 8)[0] != frame):
                    raise ValueError(f"Key header, signed frame, or record ordering changed at {index}/{frame}")
                parent_kind, reserved = struct.unpack_from("<II", key, 64)
                if (parent_kind != int(bone is not None) or reserved != 0 or
                        key[72:96] != (model if bone is not None else bytes(24)) or
                        key[96:112] != (bones[bone] if bone is not None else bytes(16))):
                    raise ValueError(f"Key parent does not resolve against the live census at {index}/{frame}")
            if bone is not None:
                expected[88:96] = new_model[16:24]
            mismatch = [i for i, (x, y) in enumerate(zip(expected, target)) if x != y]
            passed &= not mismatch
            result["keyBytesCompared"] += len(target)
            track["keys"].append(dict(frame=frame, registeredParentBoneIndex=bone,
                generationFieldRebound=bone is not None, beforeSha256=sha256(source).hexdigest(),
                expectedSha256=sha256(expected).hexdigest(), reopenedSha256=sha256(target).hexdigest(),
                rawDifferenceOffsets=[i for i, (x, y) in enumerate(zip(source, target)) if x != y],
                mismatchOffsets=mismatch))
    result["crossReloadKeyBytesCompared"] = bool(passed)
    return result
