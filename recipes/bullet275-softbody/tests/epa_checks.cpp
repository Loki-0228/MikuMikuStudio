// Dependency-level check. Compile against each staged Bullet source and its
// corresponding libraries. The face pool is private to this translation unit.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "BulletCollision/NarrowPhaseCollision/btGjkEpa2.cpp"
#include "BulletCollision/CollisionShapes/btBoxShape.h"
#include "BulletCollision/CollisionShapes/btCapsuleShape.h"

namespace {
void Check(bool pass, const char* message) {
    if (!pass) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

void CheckFacePool() {
    using namespace gjkepa2_impl;
    EPA e;
    GJK::sSV x{}, y{}, z{};
    x.w = btVector3(0, 0, 0);
    y.w = btVector3(1, 0, 0);
    z.w = btVector3(0, 1, 0);
    const auto take = [&] { return e.newface(&x, &y, &z, true); };
    const auto recycle = [&](unsigned index) {
        auto* face = &e.m_fc_store[index];
        EPA::remove(e.m_hull, face);
        EPA::append(e.m_stock, face);
    };
    constexpr unsigned capacity = sizeof(e.m_fc_store) / sizeof(*e.m_fc_store);
    static_assert(capacity == 128, "Recheck the Bullet 2.75 face pool");
    for (unsigned i = 0; i < 17; ++i) Check(take() == &e.m_fc_store[i], "initial slot order");
    recycle(0);
    recycle(9);
    recycle(8);
    Check(take() == &e.m_fc_store[8] && take() == &e.m_fc_store[9] &&
          take() == &e.m_fc_store[0], "recycle before allocating");
    Check(!e.newface(&x, &x, &x, false) && e.m_hull.count == 17, "degenerate face rollback");
    for (unsigned i = 17; i < capacity; ++i) Check(take() == &e.m_fc_store[i], "remaining slots");
    Check(e.m_hull.count == capacity && !take() && e.m_status == EPA::eStatus::OutOfFaces, "exhaustion");
    recycle(14);
    recycle(127);
    Check(take() == &e.m_fc_store[127] && take() == &e.m_fc_store[14] && !take(), "reuse at capacity");
    unsigned count = 0;
    for (auto* face = e.m_hull.root; face; face = face->l[1]) {
        Check(!face->l[1] || face->l[1]->l[0] == face, "hull links");
        Check(++count <= capacity, "hull cycle");
    }
    Check(count == capacity, "full hull");
}

void CheckQueries(std::FILE* output) {
    using Solver = btGjkEpaSolver2;
    btBoxShape box(btVector3(.35f, .4f, .3f));
    btSphereShape sphere(.35f);
    btCapsuleShape capsule(.3f, .8f);
    const auto record = [&](btScalar value) {
        Check(std::isfinite(value), "finite witness");
        Check(std::fwrite(&value, sizeof(value), 1, output) == 1, "write scalar");
    };
    unsigned seed = 217;
    const auto coordinate = [&] {
        seed = 1664525u * seed + 1013904223u;
        return float(seed >> 8) * 0x1p-23f - 1.f;
    };
    constexpr unsigned trials = 4096;
    unsigned hits[3]{};
    for (unsigned k = 0; k < trials; ++k) {
        const btConvexShape* a = &capsule;
        const btConvexShape* b = &box;
        if (k & 1) b = &sphere;
        if (k & 2) btSwap(a, b);
        btTransform pa = btTransform::getIdentity(), pb = pa;
        pa.setRotation(btQuaternion(btVector3(.3f, .6f, .8f), coordinate() * 3));
        pb.setRotation(btQuaternion(btVector3(.7f, .2f, .6f), coordinate() * 3));
        const btScalar x = coordinate(), y = coordinate(), z = coordinate();
        pb.setOrigin(btVector3(x * .86f, y * .65f, z * .75f));
        const btVector3 dir = pa.getOrigin() - pb.getOrigin();
        for (int mode = 0; mode < 3; ++mode) {
            Solver::sResults r{};
            const bool hit = mode < 2 ? Solver::Penetration(a, pa, b, pb, dir, r, mode == 1)
                                      : Solver::Distance(a, pa, b, pb, dir, r);
            hits[mode] += hit;
            // Compare defined components only. Vector padding is unspecified.
            Check(std::fputc(int(r.status), output) != EOF && std::fputc(hit, output) != EOF, "write status");
            if (!hit) continue;
            for (int i = 0; i < 3; ++i) {
                record(r.witnesses[0][i]);
                record(r.witnesses[1][i]);
                record(r.normal[i]);
            }
            record(r.distance);
        }
    }
    for (unsigned n : hits) Check(n && n < trials, "hit and miss coverage");
    std::printf("PASS pool=%u queries=%u hits=%u/%u/%u\n", 128u, 3 * trials, hits[0], hits[1], hits[2]);
}
}

int wmain(int argc, wchar_t** argv) {
    Check(argc == 2, "provide a new binary output path");
    CheckFacePool();
    std::FILE* output = nullptr;
    Check(_wfopen_s(&output, argv[1], L"wbx") == 0, "create result file");
    CheckQueries(output);
    Check(std::fclose(output) == 0, "close result file");
}
