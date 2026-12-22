// V1 inspection runs before any scene slot or UI control is repopulated.
// The real key readers check frame and text encoding exactly as on replay.
static bool InspectV1Model(PmmV1LoadContext& ctx, const char* name, const char* rawPath) {
    using Scope = project_relocation::LoadScope;
    auto& app = *ctx.s;
    const auto resolve = [&] {
        return ctx.relocation.Locate(rawPath, ctx.projectDirectory, project_model::Source::ModelStream);
    };
    auto ref = resolve();
    std::wstring path = ref.exactPath;
    if (path.empty() && ref.tryLegacy) {
        wchar_t wide[kPathFieldCapacity]{};
        if (ResolveAnsiUserFile(nullptr, rawPath, wide, std::size(wide), ctx.inspectionPaths))
            path = project_relocation::LoadScope::FreezePath(wide).native();
    }
    bool manual = false;
    const auto label = text_encoding::Display(name);
    while (ctx.relocation.Current(app)) {
        pmm_v1::ModelShape shape;
        bool badSignature = false;
        const bool inspected = pmm_v1::ReadShape(path, shape, badSignature);
        if (!ctx.relocation.Current(app)) return false;
        if (inspected) {
            if (manual) {
                ctx.relocation.Confirm(ref, path);
                if (Scope::RememberPickerDirectory(ctx.main))
                    Scope::StagePickerDirectory(app, Scope::Picker::Model, path.c_str());
            }
            ctx.models.push_back(std::move(shape));
            return true;
        }
        if (badSignature)
            model_import::InvalidModelFile(ctx.main, app.EnglishUI());
        if (!ctx.relocation.Current(app)) return false;
        const auto answer = ShowProjectModelDialog(&app, GetModuleHandleW(nullptr), ctx.main,
                                                  ProjectModelIssue::MissingV1Model, label.c_str());
        if (!ctx.relocation.Current(app)) return false;
        if (answer == kLocateProjectEffect) {
            project_relocation::RecoverProjectEffect(app, ctx.main);
            ref = resolve();
            path = ref.exactPath;
            manual = false;
            continue;
        }
        if (answer != 1) return false;
        const auto defaultFolder = std::filesystem::path(
            reinterpret_cast<const wchar_t*>(app.state.exeDir)) / kWUserModel;
        wchar_t selected[kPathFieldCapacity]{};
        OPENFILENAMEW picker{sizeof(picker)};
        picker.hwndOwner = app.FloatingWindow() ? app.FloatingWindow() : ctx.main;
        picker.lpstrFilter = kWFilterModel;
        picker.lpstrFile = selected;
        picker.nMaxFile = std::size(selected);
        picker.lpstrInitialDir = Scope::RememberPickerDirectory(ctx.main)
            ? Scope::PickerDirectory(app, Scope::Picker::Model) : defaultFolder.c_str();
        picker.lpstrDefExt = L"pmd;pmx";
        picker.lpstrTitle = app.EnglishUI() == kUiChinese ? L"加载模型" :
            app.EnglishUI() == kUiJapanese ? L"モデル読み込み" : L"Load model";
        picker.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetUiOpenFileNameW(&picker)) return false;
        path = selected;
        manual = true;
    }
    return false;
}

// Validate every record in the declared arrays. A dense root and a sparse
// item share the same payload, but only a sparse item has a slot prefix.
template<class Read>
static void InspectV1Sparse(PreflightCursor& wire, Read read, bool nonnegativeSlot = true) {
    const auto count = wire.Scalar<std::int32_t>();
    if (count < 0) throw std::runtime_error("Negative PMM sparse count");
    for (int i = 0; i < count; ++i) {
        const auto slot = wire.Scalar<std::int32_t>();
        if (nonnegativeSlot && (slot < 0 || slot == INT_MAX))
            throw std::runtime_error("Invalid PMM key slot"); // KeyPoolEnsure takes slot + 1.
        read();
    }
}

static void InspectV1ModelState(PreflightCursor& wire, int fd, const pmm_v1::ModelShape& model) {
    wire.Skip(2 + 5 * 4); // order/visible, selected bone and four morph selectors
    wire.Skip(wire.Scalar<unsigned char>());
    wire.Skip(8); // first displayed bone, max frame
    mdl::BoneKey bone{};
    const auto readBone = [&] { ReadPmmBoneKey<PmmStream::V1>(fd, bone); };
    for (std::uint32_t i = 0; i < model.bones; ++i) readBone();
    InspectV1Sparse(wire, readBone, false); // negative bone/morph slots are consumed and discarded
    mdl::MorphKey morph{};
    const auto readMorph = [&] { ReadPmmMorphKey(fd, morph); };
    for (std::uint32_t i = 0; i < model.morphs; ++i) readMorph();
    InspectV1Sparse(wire, readMorph, false);
    const auto readDisplay = [&] {
        std::uint32_t frame;
        ReadFrame(fd, frame);
        wire.Skip(8ull + 1 + model.ik + 1);
    };
    readDisplay();
    InspectV1Sparse(wire, readDisplay);
    wire.Skip(34ull * model.bones + 4ull * model.morphs + model.ik);
}

// EOF between historical extension blocks is a valid shorter version. Once
// a block has been announced its own fields and variable-length records fit.
static void InspectV1Tail(PreflightCursor& wire, int fd, unsigned models, unsigned accessories) {
    const auto more = [&] { return wire.Remaining() && wire.Scalar<unsigned char>() == 1; };
    if (!wire.Remaining()) return;
    wire.Skip(8 + models + accessories); // render split, shadow ambient, blend flags
    if (!wire.Remaining()) return;
    wire.Skip(5); // common edge scale and shadow-blend flag
    if (!more()) return;
    wire.Skip(4 * models);
    if (!more()) return;
    wire.Skip(1 + 5 * 4 + 1); // playback physics, gravity magnitude/noise/vector, noise enable
    if (!more()) return;
    wire.Skip(1 + 4 + models); // shadow mode, simulation interval, per-model physics flags
    if (!more()) return;
    mdl::SelfShadowKey shadow{};
    const auto readShadow = [&] { ReadPmmSelfShadowKey(fd, shadow); };
    readShadow();
    InspectV1Sparse(wire, readShadow);
    if (!more()) return;
    wire.Skip(3 * 4); // outline colour
    if (!more()) return;
    wire.Skip(1); // black background
    if (!more()) return;
    const auto parent = wire.Scalar<std::int32_t>();
    const auto bone = wire.Scalar<std::int32_t>();
    if (bone >= 0 && bone < 10000 && parent >= 0 && parent < 1000) {
        InspectV1Sparse(wire, [&] { wire.Skip(8); });
        wire.Skip(8); // current camera targets
    }
    if (!more()) return;
    wire.Skip(16 * 4 + 2); // basis, follow camera, suppress transform
    if (!more()) return;
    wire.Skip(1); // floor visibility
    if (more()) wire.Skip(models);
}

static bool PreflightV1(PmmV1LoadContext& ctx, int fd) {
    PreflightCursor wire(fd);
    ctx.relocation = project_relocation::LoadScope::InspectModels(*ctx.s);
    wire.Skip(4 * 4 + 6 + 1); // header, six options and selected model
    const auto models = wire.Scalar<unsigned char>();
    char name[256]{}, path[257]{};
    for (unsigned i = 0; i < models; ++i) ReadText(fd, name, 20, 20);
    unsigned liveModels = 0;
    std::array<bool, kModelSlotCount> modelSlots{};
    for (unsigned i = 0; i < models; ++i) {
        const auto slot = wire.Scalar<unsigned char>();
        if (slot < modelSlots.size()) {
            if (modelSlots[slot]) throw std::runtime_error("Duplicate PMM model slot");
            modelSlots[slot] = true;
            ++liveModels;
        }
        ReadText(fd, name, 20, 20);
        name[20] = 0;
        ReadText(fd, path, 256, 255);
        if (!std::memchr(path, 0, 256)) throw std::runtime_error("Unterminated PMM model path");
        if (!InspectV1Model(ctx, name, path)) return false;
        InspectV1ModelState(wire, fd, ctx.models.back());
    }
    mdl::CameraKey camera{};
    const auto readCamera = [&] { ReadPmmCameraKey<PmmStream::V1>(fd, camera); };
    readCamera();
    InspectV1Sparse(wire, readCamera);
    wire.Skip(9 * 4 + 1);
    mdl::LightKey light{};
    const auto readLight = [&] { ReadPmmLightKey(fd, light); };
    readLight();
    InspectV1Sparse(wire, readLight);
    wire.Skip(6 * 4 + 1 + 4); // light colour/direction, accessory selection and scroll
    const auto accessories = wire.Scalar<unsigned char>();
    for (unsigned i = 0; i < accessories; ++i) ReadText(fd, name, 100, 99);
    std::array<bool, 255> accessorySlots{};
    unsigned liveAccessories = 0;
    for (unsigned i = 0; i < accessories; ++i) {
        const auto slot = wire.Scalar<unsigned char>();
        if (slot < accessorySlots.size()) {
            if (accessorySlots[slot]) throw std::runtime_error("Duplicate PMM accessory slot");
            accessorySlots[slot] = true;
            ++liveAccessories;
        }
        ReadText(fd, name, 100, 99);
        ReadText(fd, path, 256, 255);
        wire.Skip(1);
        mdl::AccessoryKey key{};
        const auto readKey = [&] { ReadPmmAccessoryKey(fd, key); };
        readKey();
        InspectV1Sparse(wire, readKey, slot < accessorySlots.size());
        wire.Skip(1 + 9 * 4 + 1); // opacity, parents, rotation, scale, position, shadow
    }
    wire.Skip(4 * 4 + 4 + 2 * 4 + 1); // timeline, edit mode, playback and WAVE enable
    ReadText(fd, path, 256, 255);
    wire.Skip(3 * 4);
    ReadText(fd, path, 256, 255);
    wire.Skip(4 + 3 * 4);
    ReadText(fd, path, 256, 255);
    wire.Skip(4 + 4); // picture enable, three view flags, FPS
    (void)wire.Scalar<std::int32_t>(); // mandatory capture mode
    InspectV1Tail(wire, fd, liveModels, liveAccessories);
    wire.Rewind();
    return ctx.relocation.Current(*ctx.s);
}
