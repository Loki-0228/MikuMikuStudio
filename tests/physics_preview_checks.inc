// Keep preview overload regressions beside the deterministic playback checks.
#if !MMD_ORIGINAL_PROFILE
void CheckPreviewBudget() {
    physics_preview::Budget budget;
    auto plan = budget.Begin(960, 1.f / 60);
    Check(plan.maxSteps == 1 && std::abs(plan.rate - 60) < 1e-4,
          "an unmeasured preview starts with one bounded tick");
    physics_preview::Budget fast;
    fast.Begin(960, 1.f / 60);
    fast.Observe(.0001, 1);
    Check(fast.Begin(960, 1.f / 60).rate > 900,
          "a cheap first measured tick immediately restores the requested quality");
    budget.Observe(.02, 1);
    plan = budget.Begin(960, .5f);
    Check(plan.maxSteps == 1 && plan.rate == 60 && plan.seconds == .1f,
          "a slow preview drops suspended wall time and retains a stable step size");
    for (int frame = 0; frame < 600; ++frame) {
        budget.Observe(.0001, 1);
        plan = budget.Begin(960, 1.f / 60);
        Check(plan.maxSteps <= physics_preview::Budget::kMaxSteps && plan.rate <= 960,
              "preview recovery stays within the step and requested rate limits");
    }
    Check(plan.rate > 900, "sustained solver headroom restores preview quality");
    budget.Observe(.02, 1);
    plan = budget.Begin(960, 1.f / 60);
    Check(plan.maxSteps == 1 && plan.rate < 61,
          "an expensive solver immediately reduces preview rate and step allowance");
    plan = budget.Begin(15, 1.f / 60);
    Check(plan.rate == 15, "preview preserves deliberately low authored rates");
    plan = budget.Begin(60, std::numeric_limits<float>::infinity());
    Check(plan.seconds == 0 && plan.rate == 60, "invalid wall time cannot advance preview physics");
}

int previewSteps = 0;
void CheckIdlePhysicsPreview() {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    btSphereShape shape(1);
    btVector3 inertia;
    shape.calculateLocalInertia(1, inertia);
    btTransform initial = btTransform::getIdentity();
    initial.setOrigin(btVector3(0, 100, 0));
    btDefaultMotionState motion(initial);
    btRigidBody body(btRigidBody::btRigidBodyConstructionInfo(1, &motion, &shape, inertia));
    world.addRigidBody(&body);
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::RigidRecord rigid{};
    rigid.mode = 1; rigid.boneIndex = -1; rigid.position[1] = 100; rigid.body = &body;
    model->rigidTable = &rigid; model->rigidCount = 1;
    model->centerBone = -1; model->maxBoneLayer = -1; model->scenePtr = &scene;
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    app->Physics() = &scene;
    app->PlaybackPhysicsMode() = 1;
    app->state.messageSeen = 1;
    app->GravityY() = -1; app->GravityMagnitude() = 9.8f;
    auto& timing = app->PlaybackTiming();
    timing.physics.baseRateHz = 960;
    timing.physics.substeps = 4;
    timing.physics.rateMultiplier = 2;
    timing.physics.erp = .3f; timing.physics.cfm = .001f;
    timing.physics.solverIterations = 23;
    const auto authored = bake::EncodePreset(timing.physics);
    const auto oldHook = DynamicsWorld::beforeStep;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) { ++previewSteps; };
    const float oldBudget = g_CatchupDtBudget;
    world.previewBudget.Begin(playback_timing::PhysicsRate(timing), .1f);
    world.previewBudget.Observe(.02, 1);
    for (float dt : {.1f, .2f, .4f}) {
        previewSteps = 0;
        g_CatchupDtBudget = dt;
        PhysicsFrame(app.get(), 0);
        Check(previewSteps == 1, "idle overload cannot multiply slow solver ticks to catch up");
        world.previewBudget.Observe(.02, 1);
    }
    const auto tuned = bake::SolverSettings(timing.physics, 60);
    Check(world.getSolverInfo().m_erp == tuned.erp && world.getSolverInfo().m_globalCfm == tuned.cfm &&
          world.getSolverInfo().m_numIterations == 23,
          "preview fallback compensates ERP and CFM while retaining solver iterations");
    Check(body.getWorldTransform().getOrigin().y() < 100 && std::isfinite(body.getLinearVelocity().y()),
          "overloaded idle preview continues finite physical motion");
    previewSteps = 0;
    app->PhysicsResetPending() = 1; app->state.physicsBodiesMoved = 1;
    PhysicsFrame(app.get(), 0);
    Check(previewSteps == 1 && !app->PhysicsResetPending() && !app->state.physicsBodiesMoved,
          "preview reseats and reads back without extra unbudgeted settle ticks");
    previewSteps = 0;
    app->PlaybackPhysicsMode() = 3; app->state.physicsBodiesMoved = 1;
    PhysicsFrame(app.get(), 0);
    Check(previewSteps == 1, "dragged trace preview shares the same solver budget");
    previewSteps = 0;
    PhysicsFrame(app.get(), 0);
    Check(previewSteps == 0, "paused trace preview stays frozen without edits");

    // An output world that was throttled in preview must immediately use every
    // requested fixed sample, even with a measured cost beyond the preview budget.
    app->PlaybackPhysicsMode() = 1;
    app->PlaybackActive() = 1; app->FrameStepPlayback() = 1;
    app->PlaybackEndSeconds() = 1; app->AviRecordEndFrame() = 30; app->AviRecordFps() = 30;
    app->PlaybackPhysicsClock().Reset(0);
    PreparePlaybackPhysics(app.get(), 0);
    previewSteps = 0;
    PlaybackCatchup(app.get(), 0);
    const auto recorded = app->PlaybackPhysicsClock().step;
    Check(recorded == 256 && previewSteps == 256,
          "recording ignores preview throttling and completes all requested substeps");
    const auto outputTuned = bake::SolverSettings(timing.physics, playback_timing::PhysicsRate(timing));
    Check(world.getSolverInfo().m_erp == outputTuned.erp && world.getSolverInfo().m_globalCfm == outputTuned.cfm,
          "recording restores the exact requested rate compensation");
    Check(bake::EncodePreset(timing.physics) == authored,
          "preview fallback never rewrites the authored physics settings");
    DynamicsWorld::beforeStep = oldHook;
    g_CatchupDtBudget = oldBudget;
    app->ModelSlot(0) = nullptr; app->Physics() = nullptr;
    world.removeRigidBody(&body);
}
#endif
