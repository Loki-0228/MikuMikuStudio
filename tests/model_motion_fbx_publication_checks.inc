// Included after the source-curve fixtures.
void FbxSourcePublication() {
    Scene f;
    plugins::NativePoseTestBinding bound(*f.app, f.history);
    fbx_source_test::SeedCurves(f);
    const auto path = std::filesystem::current_path() /
        (L"source-publication-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()) + L".fbx");
    const std::string original = "keep the approved previous export";
    const auto read = [](const std::filesystem::path& file) {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    { std::ofstream out(path, std::ios::binary); out << original; }
    recording_output_path::Selection dest;
    Check(recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS && dest.existing,
          "approve an existing FBX destination for publication checks");
    bake::Request request;
    request.mode = bake::Mode::FbxSourceCurves;
    request.last = 12;
    request.bones = {0, 1};
    request.destination = &dest;
    const auto staging = [&] {
        std::vector<std::filesystem::path> result;
        const auto prefix = path.filename().wstring() + L".bake-";
        for (const auto& entry : std::filesystem::directory_iterator(path.parent_path()))
            if (entry.path().filename().wstring().compare(0, prefix.size(), prefix) == 0) result.push_back(entry.path());
        return result;
    };
    bool sawWrittenStage = false;
    std::uintmax_t cancelledBytes = 0;
    const auto cancelled = bake::Run(*f.app, request, [&](int, int) {
        for (const auto& temporary : staging()) {
            if (std::filesystem::file_size(temporary) > 0) {
                sawWrittenStage = true;
                cancelledBytes = std::filesystem::file_size(temporary);
                return false;
            }
        }
        return true;
    });
    Check(sawWrittenStage && cancelled.cancelled && !cancelled.success,
          "cancel after FBX serialization has written part of its staging file");
    Check(read(path) == original && staging().empty(),
          "cancel during serialization preserves the old export and removes the partial staging file");

    const auto parked = path.wstring() + L".user";
    const std::string replacement = "independently replaced export";
    bool replaced = false;
    const auto raced = bake::Run(*f.app, request, [&](int, int) {
        if (!replaced) for (const auto& temporary : staging()) {
            if (std::filesystem::file_size(temporary) == 0) continue;
            std::filesystem::rename(path, parked);
            { std::ofstream out(path, std::ios::binary); out << replacement; }
            replaced = true;
            break;
        }
        return true;
    });
    Check(replaced && !raced.success && !raced.cancelled && !raced.message.empty(),
          "reject a destination replaced after export was approved");
    Check(read(path) == replacement && read(parked) == original && staging().empty(),
          "a destination race preserves both independently owned files and clears only the failed stage");
    Check(recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS && dest.existing,
          "approve the replacement export explicitly");
    const auto exported = f.Apply(request);
    Check(exported.success && exported.retainedOutput.empty() && staging().empty() &&
          read(path).compare(0, 5, "; FBX") == 0, "publish a completed source-key FBX over the newly approved destination");
    Check(cancelledBytes < std::filesystem::file_size(path), "cancellation happened before the complete FBX was serialized");
    Check(std::filesystem::remove(path) && std::filesystem::remove(parked), "remove owned publication fixtures");

    f.first.m->displayKeys[0].next = 1;
    f.first.m->displayKeys[1].frame = 30;
    f.first.m->displayKeys[1].previous = 0;
    f.first.m->displayKeys[1].next = 0;
    f.first.m->displayKeys[1].selectorStates[0] = {1, 0};
    recording_output_path::Selection futureParentDestination;
    Check(recording_output_path::ReadSelection(path.c_str(), futureParentDestination) == ERROR_SUCCESS &&
          !futureParentDestination.existing, "prepare a new clip ending before an external-parent attachment");
    request.destination = &futureParentDestination;
    const auto futureParent = f.Apply(request);
    Check(futureParent.fbxBakedChannels == 0,
          "whole-model external parenting outside the clip does not replace sparse source curves with samples");
    Check(std::filesystem::remove(path), "remove owned future-parent clip");
}
