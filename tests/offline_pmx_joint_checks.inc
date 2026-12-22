// Compare both endpoints of the live joint with the private playback joint.
// The source body can already be at a different pose when export starts.
bool SameJointPose(const btTransform& a, const btTransform& b) {
    const auto nearVector = [](const btVector3& x, const btVector3& y) {
        return (x - y).length2() < 1.e-10f;
    };
    return nearVector(a.getOrigin(), b.getOrigin()) &&
           nearVector(a.getBasis()[0], b.getBasis()[0]) &&
           nearVector(a.getBasis()[1], b.getBasis()[1]) &&
           nearVector(a.getBasis()[2], b.getBasis()[2]);
}

bool SamePmxJointFrames(btTypedConstraint& live, btTypedConstraint& copy) {
    if (live.getConstraintType() != copy.getConstraintType()) return false;
    const auto offsets = [&](auto& source) {
        auto& target = static_cast<decltype(source)>(copy);
        return SameJointPose(source.getFrameOffsetA(), target.getFrameOffsetA()) &&
               SameJointPose(source.getFrameOffsetB(), target.getFrameOffsetB());
    };
    const auto frames = [&](auto& source) {
        auto& target = static_cast<decltype(source)>(copy);
        return SameJointPose(source.getAFrame(), target.getAFrame()) &&
               SameJointPose(source.getBFrame(), target.getBFrame());
    };
    switch (live.getConstraintType()) {
    case D6_CONSTRAINT_TYPE: return offsets(static_cast<btGeneric6DofConstraint&>(live));
    case SLIDER_CONSTRAINT_TYPE: return offsets(static_cast<btSliderConstraint&>(live));
    case CONETWIST_CONSTRAINT_TYPE: return frames(static_cast<btConeTwistConstraint&>(live));
    case HINGE_CONSTRAINT_TYPE: return frames(static_cast<btHingeConstraint&>(live));
    case POINT2POINT_CONSTRAINT_TYPE: {
        auto& a = static_cast<btPoint2PointConstraint&>(live);
        auto& b = static_cast<btPoint2PointConstraint&>(copy);
        return a.getPivotInA() == b.getPivotInA() && a.getPivotInB() == b.getPivotInB() &&
               std::abs(b.getPivotInB().x() + 1.f) < 1.e-6f;
    }
    default: return false;
    }
}

void OfflinePmxJointChecks() {
    Fixture f;
    auto app = std::make_unique<MMDApp>();
    std::memset(&app->state, 0, sizeof app->state);
    mdl::CameraKey camera{};
    camera.parentModel = -1;
    camera.fov = 45;
    mdl::LightKey light{};
    mdl::SelfShadowKey shadow{};
    app->CameraKeys() = &camera;
    app->LightKeys() = &light;
    app->ShadowKeys() = &shadow;
    app->ModelSlot(0) = f.raw();
    app->GravityY() = -1;
    app->GravityMagnitude() = 9.8f;
    app->PlaybackTiming().physics.baseRateHz = 30;
    app->PlaybackPhysicsMode() = 2;
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    btDiscreteDynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    scene.constraintId = 7;
    app->Physics() = f.model->scenePtr = &scene;
    f.model->physicsMode = 2;
    mdl::BoneOrderEntry order{0, 0, 0, -1, -1};
    mdl::BoneReference attachment{-1, -1};
    f.model->boneOrderTable = &order;
    f.model->boneOrderCount = 1;
    f.displayKeys[0].selectorStates = &attachment;
    unsigned cursors[2]{};
    unsigned char active[2]{};
    f.model->boneKeyCursors = cursors;
    f.model->boneTrackActive = active;
    btSphereShape shape(.25f);
    btVector3 inertia;
    shape.calculateLocalInertia(1, inertia);
    const btTransform rest(btQuaternion::getIdentity(), btVector3(2, 0, 0));
    const btTransform moved(btQuaternion(btVector3(1, 0, 0), .4f), btVector3(3, 0, 0));
    btDefaultMotionState motionA(btTransform::getIdentity()), motionB(rest);
    btRigidBody a(btRigidBody::btRigidBodyConstructionInfo(1, &motionA, &shape, inertia));
    btRigidBody b(btRigidBody::btRigidBodyConstructionInfo(1, &motionB, &shape, inertia));
    world.addRigidBody(&a);
    world.addRigidBody(&b);
    mdl::RigidRecord rigids[2]{};
    f.model->rigidTable = rigids;
    f.model->rigidCount = 2;
    for (int i = 0; i < 2; ++i) {
        auto& body = i ? b : a;
        auto& rigid = rigids[i];
        auto& bone = f.bones[i];
        rigid.body = &body;
        rigid.keyData = body.getMotionState();
        rigid.boneIndex = bone.rigidIdx = i;
        rigid.mode = bone.hasRigidBody = 1;
        rigid.position[0] = 2.f * i;
        bone.parent = bone.slotIndex = bone.tailIdx = -1;
        bone.type = mdl::BoneType::RotateMove;
        bone.rotQuat2[3] = bone.ikBackup[6] = 1;
        for (int j = 0; j < 16; j += 5)
            rigid.invTransform[j] = bone.matInit[j] = bone.matWorld[j] = bone.matLocal[j] = 1;
        rigid.invTransform[12] = -rigid.position[0];
    }
    mdl::JointRecord joint{};
    joint.rigidB = 1;
    joint.position[0] = 1;
    joint.rotation[2] = .25f;
    f.model->jointTable = &joint;
    f.model->jointCount = 1;
    auto* saved = g_Block;
    g_Block = app.get();
    for (unsigned type = 1; type <= 5; ++type) {
        b.setWorldTransform(rest);
        motionB.setWorldTransform(rest);
        joint.constraint = pmx21::CreateJoint(scene, *f.model, joint, type);
        Check(joint.constraint >= 0 && world.getNumConstraints() == 1, "create PMX 2.1 reference joint");
        if (world.getNumConstraints() != 1) break;
        std::unique_ptr<btTypedConstraint> source(world.getConstraint(0));
        btTransform reference[2][2];
        for (bool edited : {false, true}) {
            const auto& pose = edited ? moved : rest;
            b.setWorldTransform(pose);
            motionB.setWorldTransform(pose);
            unsigned n = 0;
            std::string error;
            const bool ok = scene_sampling::VisitPlaybackModels(*app, 0, 1, 30,
                [&](const scene_sampling::ModelSlots& slots) {
                    if (n >= 2 || slots.empty() || !slots[0] || slots[0] == f.raw()) return false;
                    auto* model = mdl::Mdl(slots[0]);
                    auto* copy = model->scenePtr ? model->scenePtr->world : nullptr;
                    if (!copy || copy == &world || copy->getNumConstraints() != 1) return false;
                    auto* constraint = copy->getConstraint(0);
                    if (constraint == source.get() || !SamePmxJointFrames(*source, *constraint)) return false;
                    for (int i = 0; i < 2; ++i) {
                        auto& body = i ? constraint->getRigidBodyB() : constraint->getRigidBodyA();
                        if (&body == rigids[i].body || &body != model->rigidTable[i].body) return false;
                        const auto& transform = body.getWorldTransform();
                        if (!edited) reference[n][i] = transform;
                        else if (!SameJointPose(transform, reference[n][i])) return false;
                    }
                    ++n;
                    return true;
                }, error);
            if (!ok) std::printf("PMX joint type=%u edited=%d sample=%u %s\n", type, edited, n, error.c_str());
            Check(ok && n == 2, "offline PMX joint keeps both frames and the same initial and first-step body poses");
            Check(app->Physics() == &scene && app->ModelSlot(0) == f.raw() && SameJointPose(b.getWorldTransform(), pose),
                  "offline joint sampling leaves the editor world and body pose intact");
            if (!ok || n != 2) break;
            Check(SameJointPose(reference[0][1], rest) &&
                  reference[1][1].getOrigin().y() < reference[0][1].getOrigin().y(),
                  "PMX joint starts at the authored pose and advances under gravity");
        }
        world.removeConstraint(source.get());
    }
    g_Block = saved;
    world.removeRigidBody(&b);
    world.removeRigidBody(&a);
}
