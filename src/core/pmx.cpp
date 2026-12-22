#include "mikumikustudio/core_scene.hpp"
#include "../model/pmx_vertex_prepare.hpp"
#include "pmx_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::core {
namespace {

class PmxReader {
public:
    PmxReader(const Bytes& input, Model& model) : bytes_(input), model_(model) {}

    // The packed vertex reader uses this same checked cursor for both reads.
    int Read(void* dst, unsigned length) {
        Check(length <= Remaining(), "truncated record");
        std::memcpy(dst, bytes_.data() + pos_, length);
        pos_ += length;
        return static_cast<int>(length);
    }

    void Parse() {
        Header();
        Geometry();
        Materials();
        Bones();
        Morphs();
        DisplayFrames();
        Physics();
        if (pmx21_) SoftBodies();
        Check(!Remaining(), "unsupported trailing data");
    }

private:
    const Bytes& bytes_;
    Model& model_;
    std::size_t pos_ = 0;
    bool utf8_ = false, pmx21_ = false;
    std::uint8_t extraUv_ = 0, vertexWidth_ = 0, textureWidth_ = 0, materialWidth_ = 0;
    std::uint8_t boneWidth_ = 0, morphWidth_ = 0, rigidWidth_ = 0;
    std::vector<std::uint32_t> materialEnds_;
    std::int32_t lastImpulseBody_ = -1;

    std::size_t Remaining() const { return bytes_.size() - pos_; }
    void Check(bool ok, const char* reason) const {
        if (!ok) throw std::runtime_error("PMX byte " + std::to_string(pos_) + ": " + reason);
    }

    template<class T> T Value() {
        T value;
        Read(&value, sizeof(value));
        return value;
    }

    std::uint8_t Byte() { return Value<std::uint8_t>(); }
    bool Flag() {
        const auto value = Byte();
        Check(value <= 1, "invalid flag");
        return value != 0;
    }

    // Bound every variable-length section by its shortest complete encoding
    // before allocating. Division avoids overflow even on 32-bit targets.
    std::uint32_t Count(std::size_t stride) {
        const auto n = Value<std::int32_t>();
        Check(n >= 0 && static_cast<std::size_t>(n) <= Remaining() / stride, "invalid count or length");
        return static_cast<std::uint32_t>(n);
    }

    float Real() {
        const auto value = Value<float>();
        Check(std::isfinite(value), "non-finite value");
        return value;
    }
    Vec3 Vector() { return {Real(), Real(), Real()}; }
    void SkipFloats(unsigned n) {
        for (unsigned i = 0; i < n; ++i) Real();
    }

    std::u32string Text() {
        const auto length = Count(1);
        const std::string_view bytes(reinterpret_cast<const char*>(bytes_.data() + pos_), length);
        std::u32string text;
        namespace encoding = format_probe::pmx_metadata_detail;
        Check(utf8_ ? encoding::DecodeUtf8(bytes, text) : encoding::DecodeUtf16Le(bytes, text),
              "invalid text encoding");
        pos_ += length;
        return text;
    }
    std::u32string Name() {
        auto name = Text();
        Text(); // English name
        return name;
    }

    std::uint8_t Width() {
        const auto width = Byte();
        Check(width == 1 || width == 2 || width == 4, "invalid index width");
        return width;
    }
    std::int32_t Index(std::uint8_t width, std::size_t size, bool optional = false) {
        const auto value = pmx_prepare::ReadBoneIndex(*this, width);
        Check((optional && value == -1) || (value >= 0 && static_cast<std::size_t>(value) < size),
              "index out of range");
        return value;
    }
    std::uint32_t VertexIndex() {
        // Only vertex references are unsigned, including morphs, anchors and pins.
        const auto id = vertexWidth_ == 1 ? Byte() :
                        vertexWidth_ == 2 ? Value<std::uint16_t>() : Value<std::uint32_t>();
        Check(id < model_.vertices.size(), "vertex index out of range");
        return id;
    }

    void Header() {
        const std::uint16_t one = 1;
        Check(*reinterpret_cast<const unsigned char*>(&one) == 1, "unsupported byte order");
        char signature[4];
        Read(signature, 4);
        Check(std::memcmp(signature, "PMX ", 4) == 0, "bad signature");
        const float version = Real();
        pmx21_ = version == 2.1f;
        Check(version == 2.0f || pmx21_, "unsupported version");
        const auto length = Byte();
        Check(length >= 8 && length <= Remaining(), "invalid header length");
        utf8_ = Flag();
        extraUv_ = Byte();
        Check(extraUv_ <= 4, "invalid extended UV count");
        vertexWidth_ = Width();
        textureWidth_ = Width();
        materialWidth_ = Width();
        boneWidth_ = Width();
        morphWidth_ = Width();
        rigidWidth_ = Width();
        pos_ += length - 8;
        model_.name = Name();
        Text();
        Text();
    }

    void Geometry() {
        using Weight = mdl::PmxWeightType;
        const auto finite = [](const auto& values) {
            for (float value : values) if (!std::isfinite(value)) return false;
            return true;
        };
        model_.vertices.resize(Count(37 + 16 * extraUv_ + boneWidth_));
        for (auto& v : model_.vertices) {
            Check(pmx_prepare::ReadPackedVertex(*this, extraUv_, boneWidth_, v), "invalid vertex");
            Check(v.weightType <= (pmx21_ ? Weight::qdef : Weight::sdef), "invalid weight type");
            if (v.weightType == Weight::bdef1) v.weight[0] = 1;
            if (v.weightType == Weight::bdef2 || v.weightType == Weight::sdef)
                v.weight[1] = 1 - v.weight[0];
            Check(finite(v.position) && finite(v.normal) && finite(v.uv) && finite(v.weight) &&
                  std::isfinite(v.edgeScale), "non-finite vertex");
            for (const auto& uv : v.additionalUvByComponent)
                Check(finite(uv), "non-finite extended UV");
            if (v.weightType == Weight::sdef)
                Check(finite(v.sdef.center) && finite(v.sdef.r0Offset) && finite(v.sdef.r1Offset),
                      "non-finite SDEF");
        }
        const auto indices = Count(vertexWidth_);
        Check(indices % 3 == 0, "incomplete triangle");
        model_.indices.resize(indices);
        for (auto& id : model_.indices) id = VertexIndex();
    }

    void Materials() {
        const auto textures = Count(4);
        model_.textures.reserve(textures);
        for (std::uint32_t i = 0; i < textures; ++i) model_.textures.push_back(Text());
        materialEnds_.resize(Count(84 + 2 * textureWidth_));
        model_.materials.resize(materialEnds_.size());
        // Match the host's first-wins tie break for shared outline vertices.
        std::vector<float> edges(model_.vertices.size(), 999.79999f);
        std::uint32_t cursor = 0;
        for (std::uint32_t i = 0; i < materialEnds_.size(); ++i) {
            auto& material = model_.materials[i];
            material.name = Name();
            for (float& channel : material.diffuse) channel = Real();
            material.specular = Vector();
            material.power = Real();
            material.ambient = Vector();
            material.flags = Byte();
            for (float& channel : material.edgeColor) channel = Real();
            material.edgeSize = Real();
            material.texture = Index(textureWidth_, textures, true);
            material.sphereTexture = Index(textureWidth_, textures, true);
            material.sphereMode = Byte();
            Check(material.sphereMode <= 3, "invalid sphere mode");
            material.sharedToon = Flag();
            if (material.sharedToon) {
                const auto toon = Byte();
                Check(toon < 10 || toon == 0xff, "invalid shared toon");
                material.toonTexture = toon == 0xff ? -1 : toon;
            } else {
                material.toonTexture = Index(textureWidth_, textures, true);
            }
            Text(); // memo
            const auto n = Value<std::int32_t>();
            Check(n >= 0 && n % 3 == 0 && static_cast<std::size_t>(n) <= model_.indices.size() - cursor,
                  "invalid material face range");
            material.firstIndex = cursor;
            material.indexCount = static_cast<std::uint32_t>(n);
            materialEnds_[i] = cursor + material.indexCount;
            while (cursor < materialEnds_[i]) {
                const auto vertex = model_.indices[cursor++];
                if (material.edgeSize < edges[vertex]) {
                    edges[vertex] = material.edgeSize;
                    model_.vertices[vertex].materialIndex = static_cast<std::int32_t>(i);
                }
            }
        }
        Check(cursor == model_.indices.size(), "incomplete material face ranges");
    }

    // Reject cycles without recursing on an untrusted hierarchy depth. The
    // caller enumerates existing references, so no edge list is duplicated.
    template<class Edges>
    void CheckAcyclic(std::size_t count, Edges edges, const char* reason) const {
        std::vector<std::size_t> incoming(count);
        for (std::uint32_t i = 0; i < count; ++i)
            edges(i, [&](std::uint32_t next) { ++incoming[next]; });
        std::vector<std::uint32_t> ready;
        for (std::uint32_t i = 0; i < count; ++i)
            if (!incoming[i]) ready.push_back(i);
        for (std::size_t i = 0; i < ready.size(); ++i)
            edges(ready[i], [&](std::uint32_t next) {
                if (--incoming[next] == 0) ready.push_back(next);
            });
        Check(ready.size() == count, reason);
    }

    void Bones();
    void Morphs();
    void DisplayFrames();
    void Physics();
    void SoftBodies();
};

void PmxReader::Bones() {
    const auto count = Count(26 + 2 * boneWidth_);
    for (const auto& v : model_.vertices) {
        for (unsigned i = 0; i < 4; ++i) {
            if (v.bone[i] == -1 && v.weight[i] == 0) continue;
            Check(v.bone[i] >= 0 && static_cast<std::uint32_t>(v.bone[i]) < count,
                  "invalid skinning bone");
        }
    }
    model_.bones.resize(count);
    for (auto& bone : model_.bones) {
        bone.name = Name();
        bone.position = Vector();
        bone.parent = Index(boneWidth_, count, true);
        bone.layer = Value<std::int32_t>();
        bone.flags = Value<std::uint16_t>();
        if (bone.flags & 0x0001) Index(boneWidth_, count, true);
        else SkipFloats(3); // tail offset
        if (bone.flags & 0x0300) {
            bone.appendParent = Index(boneWidth_, count);
            bone.appendWeight = Real();
        }
        if (bone.flags & 0x0400) SkipFloats(3); // fixed axis
        if (bone.flags & 0x0800) SkipFloats(6); // local X and Z
        if (bone.flags & 0x2000) Value<std::int32_t>(); // external parent key
        if (!(bone.flags & 0x0020)) continue;
        bone.ikTarget = Index(boneWidth_, count);
        const auto iterations = Value<std::int32_t>();
        Check(iterations >= 0, "invalid IK iteration count");
        bone.iterations = static_cast<std::uint32_t>(iterations);
        bone.limit = Real();
        bone.links.resize(Count(boneWidth_ + 1));
        for (auto& link : bone.links) {
            link.bone = static_cast<std::uint32_t>(Index(boneWidth_, count));
            link.limited = Flag();
            if (link.limited) {
                link.lower = Vector();
                link.upper = Vector();
            }
        }
    }
    CheckAcyclic(count, [&](std::uint32_t i, auto visit) {
        const auto parent = model_.bones[i].parent;
        if (parent >= 0) visit(static_cast<std::uint32_t>(parent));
    }, "bone parent cycle");
}

void PmxReader::Morphs() {
    const auto count = Count(14);
    model_.morphs.resize(count);
    for (auto& morph : model_.morphs) {
        morph.name = Name();
        Check(Byte() <= 4, "invalid morph panel");
        morph.type = Byte();
        Check(morph.type <= (pmx21_ ? 10 : 8), "unsupported morph type");
        switch (morph.type) {
        case 0: // group
        case 9: // flip
            morph.links.resize(Count(morphWidth_ + 4));
            for (auto& link : morph.links) {
                link.morph = static_cast<std::uint32_t>(Index(morphWidth_, count));
                link.weight = Real();
            }
            break;
        case 1:
            morph.vertices.resize(Count(vertexWidth_ + 12));
            for (auto& item : morph.vertices) {
                item.vertex = VertexIndex();
                item.delta = Vector();
            }
            break;
        case 2:
            morph.bones.resize(Count(boneWidth_ + 28));
            for (auto& item : morph.bones) {
                item.bone = static_cast<std::uint32_t>(Index(boneWidth_, model_.bones.size()));
                item.delta = Vector();
                item.rotation = {Real(), Real(), Real(), Real()};
            }
            break;
        case 3: case 4: case 5: case 6: case 7:
            for (auto n = Count(vertexWidth_ + 16); n; --n) {
                VertexIndex();
                SkipFloats(4);
            }
            break;
        case 8:
            for (auto n = Count(materialWidth_ + 113); n; --n) {
                Index(materialWidth_, materialEnds_.size(), true);
                Flag(); // multiply or add
                SkipFloats(28);
            }
            break;
        case 10:
            morph.impulses.resize(Count(rigidWidth_ + 25));
            for (auto& entry : morph.impulses) {
                // The rigid body table follows the morph and display sections.
                const auto body = pmx_prepare::ReadBoneIndex(*this, rigidWidth_);
                Check(body >= 0, "invalid impulse body");
                lastImpulseBody_ = std::max(lastImpulseBody_, body);
                entry.rigid = static_cast<std::uint32_t>(body);
                entry.local = Flag();
                entry.velocity = Vector();
                entry.torque = Vector();
            }
            break;
        }
    }
    CheckAcyclic(count, [&](std::uint32_t i, auto visit) {
        for (const auto& link : model_.morphs[i].links) visit(link.morph);
    }, "morph cycle");
}

void PmxReader::DisplayFrames() {
    for (auto frames = Count(13); frames; --frames) {
        Name();
        Flag(); // special frame
        for (auto n = Count(1 + std::min(boneWidth_, morphWidth_)); n; --n) {
            if (Flag()) Index(morphWidth_, model_.morphs.size());
            else Index(boneWidth_, model_.bones.size());
        }
    }
}

void PmxReader::Physics() {
    const auto bodies = Count(69 + boneWidth_);
    Check(lastImpulseBody_ < static_cast<std::int32_t>(bodies), "impulse body out of range");
    model_.bodies.resize(bodies);
    for (auto& body : model_.bodies) {
        Name();
        body.bone = Index(boneWidth_, model_.bones.size(), true);
        body.group = Byte();
        body.mask = Value<std::uint16_t>();
        body.shape = Byte();
        Check(body.group <= 15 && body.shape <= 2, "invalid rigid body group or shape");
        body.size = Vector();
        body.position = Vector();
        body.rotation = Vector();
        body.mass = Real();
        body.linearDamping = Real();
        body.angularDamping = Real();
        body.restitution = Real();
        body.friction = Real();
        body.mode = Byte();
        Check(body.mass >= 0 && body.mode <= 2, "invalid rigid body mass or mode");
    }
    model_.joints.resize(Count(105 + 2 * rigidWidth_));
    for (auto& joint : model_.joints) {
        Name();
        joint.type = Byte();
        Check(joint.type <= (pmx21_ ? 5 : 0), "unsupported joint type");
        joint.a = Index(rigidWidth_, bodies, true);
        joint.b = Index(rigidWidth_, bodies, true);
        joint.position = Vector();
        joint.rotation = Vector();
        joint.linearMin = Vector();
        joint.linearMax = Vector();
        joint.angularMin = Vector();
        joint.angularMax = Vector();
        joint.linearSpring = Vector();
        joint.angularSpring = Vector();
    }
}

void PmxReader::SoftBodies() {
    model_.softBodies.resize(Count(141 + materialWidth_));
    if (model_.softBodies.empty()) return;

    // A shared vertex may belong to several materials regardless of which
    // material supplies its outline. Sort each referenced index range once,
    // leaving the original triangle order intact.
    std::vector<std::uint32_t> sorted;
    std::vector<bool> prepared(materialEnds_.size());
    for (auto& soft : model_.softBodies) {
        Name();
        soft.shape = Byte();
        Check(soft.shape <= 1, "invalid soft body shape");
        const auto material = static_cast<std::uint32_t>(Index(materialWidth_, materialEnds_.size()));
        soft.firstIndex = material ? materialEnds_[material - 1] : 0;
        soft.indexCount = materialEnds_[material] - soft.firstIndex;
        soft.group = Byte();
        soft.mask = Value<std::uint16_t>();
        soft.flags = Byte();
        Check(soft.group <= 15, "invalid soft body group");
        Check(soft.flags <= 7, "invalid soft body flags");
        soft.bending = Value<std::int32_t>();
        soft.clusters = Value<std::int32_t>();
        for (const auto n : {soft.bending,soft.clusters}) {
            Check(n >= 0 && static_cast<std::size_t>(n) <= model_.vertices.size(),
                  "invalid bending distance or cluster count");
        }
        soft.mass = Real();
        soft.margin = Real();
        Check(soft.mass >= 0 && soft.margin >= 0, "invalid soft body mass or margin");
        soft.aero = Value<std::int32_t>();
        Check(soft.aero >= 0 && soft.aero <= 4, "invalid soft body aero model");
        for (float& v : soft.config) v = Real();
        for (auto& iterations : soft.iterations) {
            iterations = Value<std::int32_t>();
            Check(iterations >= 0 && iterations <= 8192, "invalid soft body iteration count");
        }
        soft.stiffness = Vector();
        const auto checkVertex = [&] {
            const auto vertex = VertexIndex();
            if (sorted.empty()) sorted = model_.indices;
            const auto first = sorted.begin() + (material ? materialEnds_[material - 1] : 0);
            const auto end = sorted.begin() + materialEnds_[material];
            if (!prepared[material]) {
                std::sort(first, end);
                prepared[material] = true;
            }
            Check(std::binary_search(first, end, vertex), "soft body vertex outside material");
            return vertex;
        };
        soft.anchors.resize(Count(rigidWidth_ + vertexWidth_ + 1));
        for (auto& anchor : soft.anchors) {
            anchor.rigid = static_cast<std::uint32_t>(Index(rigidWidth_, model_.bodies.size()));
            anchor.vertex = checkVertex();
            anchor.near = Flag();
        }
        soft.pins.resize(Count(vertexWidth_));
        for (auto& pin : soft.pins) pin = checkVertex();
    }
}

} // namespace

bool DecodePmx(const Bytes& bytes, Model& output, std::string& error) {
    try {
        Model candidate;
        PmxReader(bytes, candidate).Parse();
        output = std::move(candidate);
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

} // namespace mikumikustudio::core
