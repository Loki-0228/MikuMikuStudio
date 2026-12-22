// Opt-in Windows integration test. Reuse the host registry adapter and the
// exact model/cloth fixtures exercised by the synthetic routing tests.
#define main inherited_hybrid_physics_backend_tests_main
#include "hybrid_physics_backend_tests.cpp"
#undef main
#include "mikumikustudio/pmx21.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/d3d_wrapper.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include <algorithm>
#include <fcntl.h>
#include <io.h>

namespace {
using namespace mikumikustudio;

// Preserve the DLL's capabilities and all its outputs. Counting inside the
// service distinguishes a real solver step from a successful native fallback.
struct Plugin final : BulletHostPlugin {
    MmsPhysicsSolverV1 solver{};
    unsigned creates = 0, destroys = 0, rigid = 0, soft = 0;
    unsigned nodes = 0, anchors = 0, bodies = 0;
    unsigned contacts = 0;
    float velocityY = 0, impulseY = 0, contactOffset = 0, freeY = 0;
    float pinnedX = 0, freeX = 0, impulseX = 0, velocityX = 0, inputForceY = 0;
    bool firstDynamic = false;
    unsigned unsupported = 0;
    MmsPhysicsWorld rigidWorld = nullptr;
    const wchar_t* path = nullptr;

    static MmsResult MMS_CALL RegisterObserved(void* context, const MmsPhysicsSolverV1* table, MmsHandle* out) {
        auto& plugin = *static_cast<Plugin*>(static_cast<BulletHostPlugin*>(context));
        if (!table || table->h.size < sizeof(*table) || !table->create || !table->step || !table->destroy)
            return MMS_E_ARGUMENT;
        plugin.solver = *table;
        auto observed = *table;
        observed.user = &plugin;
        observed.create = [](void* u, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* world) {
            auto& p = *static_cast<Plugin*>(u);
            const auto result = p.solver.create(p.solver.user, scene, world);
            Check(result == MMS_OK && *world, "DLL accepted the host scene");
            if (result == MMS_OK) {
                ++p.creates;
                p.bodies = scene->bodyCount;
                p.firstDynamic = p.bodies && scene->bodies[0].motion == MMS_PHYSICS_MOTION_DYNAMIC;
            }
            return result;
        };
        observed.destroy = [](void* u, MmsPhysicsWorld world) {
            auto& p = *static_cast<Plugin*>(u);
            p.solver.destroy(p.solver.user, world);
            ++p.destroys;
            if (p.rigidWorld == world) p.rigidWorld = nullptr;
        };
        observed.step = [](void* u, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) {
            auto& p = *static_cast<Plugin*>(u);
            const auto result = p.solver.step(p.solver.user, world, step);
            if (result == MMS_E_UNSUPPORTED) {
                ++p.unsupported;
                return result;
            }
            Check(result == MMS_OK, "DLL accepted the host rigid step");
            if (result == MMS_OK) {
                ++p.rigid;
                p.rigidWorld = world;
                if (p.firstDynamic) {
                    p.velocityX = step->output[0].linearVelocity[0];
                    p.velocityY = step->output[0].linearVelocity[1];
                    p.inputForceY = step->input[0].force[1];
                }
            }
            return result;
        };
        if (table->stepSoftWorld) observed.stepSoftWorld =
            [](void* u, MmsPhysicsWorld world, const MmsPhysicsSoftStepV1* step) {
                auto& p = *static_cast<Plugin*>(u);
                Check(!p.bodies || p.rigidWorld == world, "soft and rigid use the same live DLL world");
                const auto result = p.solver.stepSoftWorld(p.solver.user, world, step);
                Check(result == MMS_OK, "DLL accepted the host cloth step");
                if (result == MMS_OK) {
                    ++p.soft;
                    p.nodes = step->nodeCount;
                    p.anchors = step->anchorCount;
                    p.contacts = step->contactCount;
                    p.contactOffset = p.contacts ? step->contacts[0].offset : 0.f;
                    p.impulseY = p.contacts ? step->contactReactions[0].impulse[1] : 0.f;
                    if (p.nodes > 1) {
                        p.pinnedX = step->positions[0].position[0];
                        p.freeX = step->positions[1].position[0];
                        p.freeY = step->positions[1].position[1];
                    }
                    p.impulseX = p.anchors ? step->anchorReactions[0].impulse[0] : 0.f;
                }
                return result;
            };
        if (table->settingsSchema) observed.settingsSchema = [](void* u) {
            auto& p = *static_cast<Plugin*>(u);
            return p.solver.settingsSchema(p.solver.user);
        };
        if (table->applySettings) observed.applySettings = [](void* u, const char* json) {
            auto& p = *static_cast<Plugin*>(u);
            return p.solver.applySettings(p.solver.user, json);
        };
        return BulletHostPlugin::Register(context, &observed, out);
    }

    static MmsResult MMS_CALL QueryService(void* user, MmsString id, uint32_t major, uint32_t minor,
                                           uint32_t bytes, void* output) {
        const auto result = Service(user, id, major, minor, bytes, output);
        if (result == MMS_OK) static_cast<MmsPhysicsBackendApiV1*>(output)->registerSolver = RegisterObserved;
        return result;
    }

    bool Open(const wchar_t* input) {
        path = input;
        module = LoadLibraryExW(std::filesystem::absolute(input).c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) return false;
        const auto get = reinterpret_cast<MmsPluginGetApiFn>(GetProcAddress(module, "MMSPluginGetApi"));
        MmsHostV1 host{{sizeof(host), 1, 0}, static_cast<BulletHostPlugin*>(this), QueryService};
        MmsCreateInfoV1 info{{sizeof(info), 1, 0}};
        return get && get(1, 0, sizeof(api), &api) == MMS_OK &&
               api.create(&host, &info, &instance) == MMS_OK && instance && api.start(instance) == MMS_OK && handle;
    }

    ~Plugin() {
        if (instance) {
            Check(api.stop(instance) == MMS_OK && !handle, "plugin stopped and unregistered");
            api.destroy(instance);
            instance = nullptr;
        }
        physics_solver::RevokeOwner(static_cast<BulletHostPlugin*>(this));
        Check(creates == destroys, "all DLL worlds retired");
        if (module) {
            Check(FreeLibrary(module) && !GetModuleHandleW(std::filesystem::absolute(path).c_str()),
                  "plugin unmapped after release");
            module = nullptr;
        }
        std::printf("rigid=%u soft=%u created=%u destroyed=%u %ls\n", rigid, soft, creates, destroys, path);
    }
};

void Configure(Fixture& scene) {
    physics_backend::EngineOverride options;
    options.skipPersistedSettings = true;
    scene.world.SetEngineOverride(options);
}

void CheckOffline(Plugin& ppf) {
    Fixture scene(1);
    Configure(scene);
    Check(physics_solver::OfflineBakeOnly(ppf.handle) && physics_solver::SupportsOfflineBake(ppf.handle),
          "PPF declares offline-only operation");
    Check(physics_solver::SelectFromHost(ppf.handle) == MMS_OK, "select PPF");
    scene.Step();
    Check(!ppf.rigid && !ppf.creates, "real-time host skips offline-only plugin");
    auto options = scene.world.EngineOverride();
    options.active = true;
    options.solver = ppf.handle;
    scene.world.SetEngineOverride(options);
    scene.bodies[0]->setLinearVelocity(btVector3(1.f, 0.f, 0.f));
    scene.Step();
    scene.Step();
    Check(ppf.rigid == 2 && ppf.creates == 1 && scene.X(0) > 0.f &&
          scene.bodies[0]->getLinearVelocity().x() == ppf.velocityX, "offline PPF writes back host state");
    auto& body = *scene.bodies[0];
    std::printf("PPF zero force %.6f y %.6f vy %.6f\n", ppf.inputForceY, body.getWorldTransform().getOrigin().y(),
                body.getLinearVelocity().y());
    Check(ppf.inputForceY == 0.f && std::abs(body.getWorldTransform().getOrigin().y() - 10.f) < 1e-4f &&
          std::abs(body.getLinearVelocity().y()) < 1e-3f, "PPF leaves zero host gravity unchanged");
    for (int i = 1; i <= 2; ++i) {
        body.applyCentralForce(btVector3(0.f, -9.81f, 0.f));
        scene.Step();
        std::printf("PPF step %d force %.6f y %.6f vy %.6f\n", i, ppf.inputForceY, body.getWorldTransform().getOrigin().y(),
                    body.getLinearVelocity().y());
        Check(ppf.rigid == 2 + i && ppf.inputForceY == -9.81f &&
              std::abs(body.getLinearVelocity().y() + i * 9.81f / 60.f) < .002f,
              "PPF integrates each host gravity force exactly once");
    }
    body.setLinearVelocity(btVector3(0.f, 0.f, 0.f));
    scene.Step();
    Check(ppf.rigid == 5 && ppf.inputForceY == 0.f && std::abs(body.getLinearVelocity().y()) < .001f,
          "PPF respects a host reset of force and velocity");
    Check(physics_solver::SelectFromHost(0) == MMS_OK, "release PPF selection");
}

void CheckRootedOffline(Plugin& ppf) {
    Fixture scene(3);
    physics_backend::EngineOverride options;
    options.active = true;
    options.solver = ppf.handle;
    options.skipPersistedSettings = true;
    scene.world.SetEngineOverride(options);
    auto& root = *scene.bodies[0];
    root.setCollisionFlags(root.getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
    PlaybackSpringConstraint spring(root, *scene.bodies[1], btTransform::getIdentity(), btTransform::getIdentity(), true);
    spring.setLinearLowerLimit(btVector3(1.f, 1.f, 1.f));
    spring.setLinearUpperLimit(btVector3(-1.f, -1.f, -1.f));
    scene.world.addConstraint(&spring);
    const auto accepted = ppf.rigid;
    scene.world.setGravity(btVector3(0.f, -9.81f, 0.f));
    for (int i = 0; i < 8; ++i) scene.Step();
    auto& free = *scene.bodies[2];
    const float start = free.getWorldTransform().getOrigin().y();
    Check(ppf.rigid == accepted + 8 && !ppf.unsupported && start < 9.95f,
          "a kinematic root permits uniform gravity on all dynamic bodies");
    free.setGravity(btVector3(0, 0, 0));
    free.setLinearVelocity(btVector3(0, 0, 0));
    scene.Step();
    Check(!ppf.unsupported && ppf.rigid == accepted + 9 &&
          std::abs(free.getWorldTransform().getOrigin().y() - start) < .0001f,
          "rooted PPF handles a one-body reset without a fallback or extra gravity step");
    free.setGravity(btVector3(0.f, -9.81f, 0.f));
    for (int i = 0; i < 3; ++i) scene.Step();
    Check(ppf.rigid == accepted + 12 && free.getWorldTransform().getOrigin().y() < start - .01f,
          "rooted solver resumes after a one-frame reset");
    std::printf("PPF root gravity %u accepted, %u unsupported, y %.6f\n", ppf.rigid - accepted, ppf.unsupported, start);
    scene.world.removeConstraint(&spring);
}

void CheckRouting(Plugin& nedo, Plugin& bullet) {
    Fixture scene(2);
    Configure(scene);
    mesh_hull_source::Scope source(scene.models);
    Cloth left(scene, -5.f, scene.bodies[0].get(), true), right(scene, 5.f, scene.bodies[1].get(), true);
    const auto model = scene.models[1].modelIdentity;
    scene.bodies[0]->setLinearVelocity(btVector3(.5f, 0.f, 0.f));
    scene.bodies[1]->setLinearVelocity(btVector3(-.5f, 0.f, 0.f));
    Check(physics_solver::SelectFromHost(nedo.handle) == MMS_OK, "select NeDO");
    scene.Step();
    scene.Step();
    Check(nedo.rigid == 2 && nedo.soft == 2 && nedo.creates == 1 && nedo.nodes == 6 && nedo.anchors == 2,
          "global NeDO reuses one world and one cloth batch");
    physics_backend::SetModelSolver(model, nedo.handle);
    scene.Step();
    Check(nedo.rigid == 3 && nedo.soft == 3 && nedo.nodes == 6 && nedo.anchors == 2,
          "explicit same solver keeps both cloths together");
    physics_backend::SetModelSolver(model, bullet.handle);
    const float x = scene.X(1);
    scene.Step();
    Check(nedo.rigid == 4 && nedo.soft == 4 && nedo.nodes == 3 && nedo.anchors == 1 &&
          nedo.pinnedX == -5.f && left.body.m_nodes[1].m_x.x() == nedo.freeX &&
          bullet.rigid == 1 && scene.X(1) != x && right.body.m_nodes[0].m_x.x() == 5.f,
          "Bullet3 advances its rigid while only NeDO receives the left triangle");
    Check(std::isfinite(nedo.impulseX) && nedo.impulseX != 0.f &&
          std::abs(scene.bodies[0]->getLinearVelocity().x() - nedo.velocityX - nedo.impulseX) < 1e-6f,
          "apply NeDO anchor impulse once to its unit-mass owner");
    const auto retired = nedo.destroys;
    // Inject the same cross-model contact as the synthetic host test.
    scene.world.setInternalTickCallback([](btDynamicsWorld* base, btScalar) {
        const auto& cloth = static_cast<DynamicsWorld*>(base)->getSoftBodyArray();
        btSoftBody::SContact contact{};
        contact.m_node = &cloth[0]->m_nodes[1];
        contact.m_face = &cloth[1]->m_faces[0];
        contact.m_weights = btVector3(1, 0, 0);
        contact.m_normal = btVector3(0, 1, 0);
        cloth[0]->m_scontacts.push_back(contact);
    });
    scene.Step();
    scene.world.setInternalTickCallback(nullptr);
    Check(nedo.rigid == 5 && bullet.rigid == 2 && nedo.soft == 4 && nedo.destroys == retired + 1,
          "coupled cloth stays native while both DLLs advance rigids");
    const auto created = nedo.creates;
    scene.Step();
    Check(nedo.creates == created + 1 && nedo.soft == 5 && nedo.nodes == 3,
          "separated cloth resumes in a fresh DLL world");
    physics_backend::SetModelSolver(model, nedo.handle);
    scene.Step();
    Check(nedo.soft == 6 && nedo.nodes == 6 && nedo.anchors == 2 && bullet.rigid == 3,
          "reassigned cloths merge and Bullet3 retires");
    physics_backend::ClearModelSolvers();
    Check(physics_solver::SelectFromHost(0) == MMS_OK, "clear global NeDO selection");
}

void CheckClothOnly(Plugin& nedo) {
    Fixture scene(0);
    Configure(scene);
    Cloth cloth(scene, 1.f, nullptr, true);
    auto record = std::make_unique<mdl::ModelRecord>();
    record->displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(1);
    const mdl::ModelRecord* records[]{record.get()};
    physics_backend::LiveModelScope live(records, 1);
    cloth.body.setUserPointer(record.get());
    cloth.body.m_nodes[1].m_v = btVector3(1.f, 0.f, 0.f);
    const auto before = nedo.soft, rigid = nedo.rigid;
    physics_backend::SetModelSolver(mdl::KeyPoolIdentity(record->displayKeys), nedo.handle);
    scene.Step();
    scene.Step();
    Check(nedo.soft == before + 2 && nedo.rigid == rigid && !nedo.bodies &&
          nedo.nodes == 3 && !nedo.anchors && nedo.freeX != 2.f && cloth.body.m_nodes[1].m_x.x() == nedo.freeX,
          "cloth-only model writes back NeDO nodes without rigid callbacks");
    physics_backend::ClearModelSolvers();
    cloth.body.setUserPointer(nullptr);
    mdl::KeyPoolDestroy(record->displayKeys);
}
#include "production_solver_pmx.inc"
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4) {
        std::fputs("usage: production_solver_tests MmsBullet3.dll MmsPPFBone.dll MmsNedoPhysics.dll\n", stderr);
        return 2;
    }
    {
        Plugin bullet, ppf, nedo;
        if (!bullet.Open(argv[1]) || !ppf.Open(argv[2]) || !nedo.Open(argv[3])) {
            std::fprintf(stderr, "FAIL: load/register solver (win32 %lu)\n", GetLastError());
            return 1;
        }
        Check(!physics_solver::HasWorldSoftSolver(bullet.handle) && !physics_solver::HasWorldSoftSolver(ppf.handle) &&
              physics_solver::HasWorldSoftSolver(nedo.handle), "only NeDO advertises a world soft callback");
        CheckOffline(ppf);
        CheckRootedOffline(ppf);
        CheckRouting(nedo, bullet);
        CheckClothOnly(nedo);
        CheckPmxContacts(nedo);
    }
    if (gFailures) return 1;
    std::puts("PASS real DLL routing, PMX contact and mask, soft writeback, anchor impulse, coupled fallback, offline override and unload");
    return 0;
}
