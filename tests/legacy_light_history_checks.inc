static_assert(offsetof(Reference, light_direction) == 0x9F040);
static_assert(offsetof(Reference, light) == 0x9F04C);
struct LightScene : MorphScene {
    LightScene() {
        app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
        app->SceneLight() = {}; app->SceneLight().Type = D3DLIGHT_DIRECTIONAL;
        app->LightDirection()[0] = -.5f; app->LightDirection()[1] = -1.f; app->LightDirection()[2] = .5f;
        for (unsigned i = 0; i < 3; ++i) app->LightColor()[i] = .602f;
        app->ApplyTimelineLightState(); Refresh(true);
    }
    ~LightScene() { history.Reset(); mdl::KeyPoolDestroy(app->LightKeys()); app->LightKeys() = nullptr; }
    void EditLight() {
        Root().light_direction.x = -.27f; Root().light.ambient[0] = .75f;
        Root().light.direction[1] = -2.f; Root().light.diffuse[2] = 10.f;
        Root().light.ambient[3] = .9f; Root().light.specular[1] = .33f;
    }
};
void LightHistory() {
    LightScene f; f.EditAll(); f.EditMorphs(); f.EditLight(); auto transaction = f.PrepareAll();
    Check(f.app->LightDirection()[0] == -.5f && f.app->LightColor()[0] == .602f && !f.history.UndoCount(), "light preparation mutated source");
    f.view.reset(); f.edits.reset();
    failAfter = 0; const auto result = f.history.CommitNative(std::move(transaction)); failAfter = -1;
    Check(result == MMS_OK && f.history.UndoCount() == 1 && f.app->LightDirection()[0] == -.27f &&
          f.app->SceneLight().Direction.x == -.5f && f.app->SceneLight().Direction.y == -2.f &&
          f.app->LightColor()[0] == .75f && f.app->SceneLight().Ambient.r == .75f &&
          f.app->SceneLight().Specular.r == .602f && f.app->SceneLight().Specular.g == .33f &&
          f.app->SceneLight().Diffuse.b == 10.f && f.app->SceneLight().Ambient.a == .9f,
          "mixed light publication allocated, clamped or synthesized untouched fields");
    f.app->CurrentFrame() = 23; f.app->SceneLight().Range = 55.f; f.app->LightColor()[2] = .12f;
    for (bool redo : {false, true, false, true}) {
        Check(f.history.History(redo) == MMS_OK && f.app->LightDirection()[0] == (redo ? -.27f : -.5f) &&
              f.app->SceneLight().Ambient.r == (redo ? .75f : .602f) && f.app->LightColor()[0] == (redo ? .75f : .602f) &&
              f.app->SceneLight().Direction.y == (redo ? -2.f : -1.f) && f.app->SceneLight().Range == 55.f &&
              f.app->LightColor()[2] == .12f && f.app->CurrentFrame() == 23 && f.app->CameraPositionX() == (redo ? 19.f : 1.f),
              "mixed light replay lost unrelated fields or playhead");
    }
    // Every device float is copied by lane, including ignored directional
    // fields and alpha. No alias normalization may change these bytes.
    LightScene all;
    auto* bytes = reinterpret_cast<unsigned char*>(&all.Root().light);
    for (unsigned i = 1; i < sizeof(D3DLIGHT9) / 4; ++i) {
        const float value = float(i) / 8.f; std::memcpy(bytes + i * 4, &value, sizeof(value));
    }
    const auto wanted = all.Root().light;
    Check(all.history.CommitNative(all.PrepareAll()) == MMS_OK &&
        !std::memcmp(&wanted, &all.app->SceneLight(), sizeof(wanted)) && !all.history.LastPublicationRequiresPhysicsReset(),
        "complete directional light image did not roundtrip");
    Check(all.history.History(false) == MMS_OK && all.history.History(true) == MMS_OK &&
        !std::memcmp(&wanted, &all.app->SceneLight(), sizeof(wanted)), "full light redo");
    // Native authored colour can differ from the device cache before a call.
    // The undo delta restores that actual source, not an inferred mirror.
    LightScene alias; alias.app->LightColor()[0] = .2f; alias.Refresh(true); alias.EditLight();
    Check(alias.history.CommitNative(alias.PrepareAll()) == MMS_OK && alias.history.History(false) == MMS_OK &&
        alias.app->LightColor()[0] == .2f && alias.app->SceneLight().Ambient.r == .602f, "light alias undo lost original authored colour");
}
void LightRejection() {
    for (unsigned kind = 0; kind < 8; ++kind) {
        LightScene f; f.EditAll(); f.EditLight();
        if (kind == 0) f.Root().light.ambient[0] = std::numeric_limits<float>::infinity();
        if (kind == 1) f.Root().light.type = 99;
        if (kind == 2) f.Root().fov = 77;
        if (kind == 3) f.app->SceneLight().Ambient.b = .17f;
        if (kind == 4) f.app->LightColor()[1] = .18f;
        if (kind == 5) f.app->LightDirection()[2] = .19f;
        auto* pool = f.app->LightKeys();
        if (kind == 6) f.app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
        if (kind == 7) f.app->SceneLight().Type = D3DLIGHT_POINT;
        std::shared_ptr<HistoryChange> change;
        Check(f.PlanAll(change) != MMS_OK && !change && f.app->CameraPositionX() == 1 &&
            f.app->LightColor()[0] == .602f && !f.history.UndoCount(), "invalid/stale light partially published mixed edit");
        if (kind == 6) { mdl::KeyPoolDestroy(f.app->LightKeys()); f.app->LightKeys() = pool; }
    }
    for (unsigned kind = 0; kind < 3; ++kind) {
        LightScene f; f.EditLight(); auto tx = f.PrepareAll();
        if (kind == 0) f.app->LightColor()[1] = .4f;
        if (kind == 1) f.app->SceneLight().Specular.b = .4f;
        if (kind == 2) f.Root().light.diffuse[0] = .4f;
        Check(f.history.CommitNative(std::move(tx)) == MMS_E_STALE && !f.history.UndoCount() &&
              f.app->LightColor()[0] == .602f, "light changed after prepare was admitted");
    }
    LightScene strict; strict.EditLight(); std::shared_ptr<HistoryChange> change;
    Check(strict.Plan(change) == MMS_E_UNSUPPORTED && !change, "strict camera route accepted light writes");
    Check(strict.history.CommitNative(strict.PrepareAll()) == MMS_OK, "light replay seed");
    auto* pool = strict.app->LightKeys(); strict.app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
    Check(strict.history.History(false) != MMS_OK && strict.history.UndoCount() == 1 && strict.app->LightColor()[0] == .75f,
          "light replay accepted replaced pool");
    mdl::KeyPoolDestroy(strict.app->LightKeys()); strict.app->LightKeys() = pool;
    Check(strict.history.History(false) == MMS_OK, "light rejection damaged history");
    bool completed = false;
    for (int n = 0; n < 120 && !completed; ++n) {
        LightScene f; f.EditLight(); Check(f.PlanAll(change) == MMS_OK && change, "allocation light plan");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        failAfter = n; const auto result = f.history.PrepareNative("light", change, tx); failAfter = -1;
        Check(!f.history.UndoCount() && f.app->LightColor()[0] == .602f, "light preparation allocation failure changed state");
        if (result == MMS_OK) { completed = true; Check(f.history.CommitNative(std::move(tx)) == MMS_OK, "light allocation commit"); }
    }
    Check(completed, "light allocation failure sweep never succeeded");
}
