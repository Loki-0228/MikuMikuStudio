// Validate the native V2 stream up to its model-selection tail without creating
// scene objects. The optional MMS extension is interpreted by the normal loader.
template<class Key>
static void PreflightV2Track(int fd, void (*readKey)(int, Key&)) {
    Key key{};
    readKey(fd, key);
    const auto count = ReadV2Nonnegative(fd);
    for (std::int32_t i = 0; i < count; ++i) {
        CheckV2KeySlot(fd);
        readKey(fd, key);
    }
}

static void PreflightV2(int fd) {
    pmm_io::PreflightCursor cursor(fd);
    cursor.Skip(4 * sizeof(std::int32_t) + 7 + 1); // viewport, flags, selected model
    const auto modelCount = cursor.Scalar<std::uint8_t>();
    bool modelSlots[kModelSlotCount]{};
    char text[256]{};
    for (unsigned i = 0; i < modelCount; ++i) {
        const auto slot = cursor.Scalar<std::uint8_t>();
        if (slot < kModelSlotCount) {
            if (modelSlots[slot]) throw std::runtime_error("Duplicate PMM model slot");
            modelSlots[slot] = true;
        }
        PmmModelLoadWorkspace model{};
        pmm_io::ReadText(fd, text, cursor.Scalar<std::uint8_t>(), sizeof model.modelName - 1);
        pmm_io::ReadText(fd, text, cursor.Scalar<std::uint8_t>(), sizeof model.sourceName - 1);
        pmm_io::ReadText(fd, text, sizeof text, sizeof text - 1);
        if (slot < kModelSlotCount && !std::memchr(text, 0, sizeof text))
            throw std::runtime_error("Unterminated PMM model path");
        model.boneGroupCount = cursor.Scalar<std::uint8_t>();
        LoadSceneV2_SkipRecordConsumption(fd, model, text, false);
    }

    PreflightV2Track(fd, ReadPmmCameraKey<PmmStream::V2>);
    cursor.Skip(9 * sizeof(float) + 1);
    PreflightV2Track(fd, ReadPmmLightKey);
    cursor.Skip(6 * sizeof(float) + 1 + sizeof(std::int32_t)); // light, accessory selection and scroll
    const auto accessoryCount = cursor.Scalar<std::uint8_t>();
    for (unsigned i = 0; i < accessoryCount; ++i)
        pmm_io::ReadText(fd, text, 100, 99);
    bool accessorySlots[kModelSlotCount]{};
    for (unsigned i = 0; i < accessoryCount; ++i) {
        const auto slot = cursor.Scalar<std::uint8_t>();
        if (slot < kModelSlotCount) {
            if (accessorySlots[slot]) throw DuplicateAccessorySlot{};
            accessorySlots[slot] = true;
            pmm_io::ReadText(fd, text, 100, 99);
            pmm_io::ReadText(fd, text, 256, 255);
            cursor.Skip(1); // display order
        } else {
            cursor.Skip(100 + 256); // native skipped-slot record
        }
        PreflightV2Track(fd, ReadPmmAccessoryKey);
        cursor.Skip(1 + 9 * sizeof(std::int32_t) + 2);
    }

    cursor.Skip(4 * sizeof(std::int32_t) + 4 + 2 * sizeof(std::int32_t) + 1);
    pmm_io::ReadText(fd, text, 256, 255); // wave
    cursor.Skip(3 * sizeof(float));
    pmm_io::ReadText(fd, text, 256, 255); // AVI
    cursor.Skip(sizeof(std::int32_t) + 3 * sizeof(float));
    pmm_io::ReadText(fd, text, 256, 255); // picture
    cursor.Skip(4); // picture, FPS overlay, ground grid and shadow
    cursor.Skip(sizeof(float)); // FPS limit
    (void)cursor.Scalar<std::int32_t>(); // mandatory screen capture mode
    cursor.Skip(2 * sizeof(std::int32_t) + 2); // accessory split, shadow intensity, blend, physics mode
    cursor.Skip(5 * sizeof(float) + 1); // gravity parameters
    PreflightV2Track(fd, ReadPmmGravityKey);
    cursor.Skip(1 + sizeof(float)); // self-shadow mode and physics interval
    PreflightV2Track(fd, ReadPmmSelfShadowKey);
    cursor.Skip(3 * sizeof(float) + 1); // outline and background
    cursor.Skip(2 * sizeof(std::int32_t) + 16 * sizeof(float)); // camera parent and attachment basis
    cursor.Skip(3 + sizeof(std::int32_t)); // settings flags and maximum frame
    if (cursor.Scalar<std::uint8_t>() == 1)
        cursor.Skip(modelCount * (1 + sizeof(std::int32_t)));
    cursor.Rewind();
}
