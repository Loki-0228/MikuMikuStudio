// Control the fence without assuming a particular GPU completion delay.
void ShadowBoundsHistoryChecks() {
    {
        struct Range {
            unsigned first, count, binding;
            bool operator==(const Range& r) const {
                return first == r.first && count == r.count && binding == r.binding;
            }
        };
        using Recordings = dx12_detail::ShadowBoundsRecordings<Range, unsigned, 3>;
        std::array<Recordings, 2> slots;
        std::vector<Range> layout{{0, 12, 1}, {12, 6, 2}};
        unsigned resets = 0, records = 0;
        bool fail = false;
        const auto submit = [&](unsigned i, unsigned slot, unsigned allocation = 1, unsigned count = 18) {
            return slots[i].Get(layout, slot, allocation, count, [&] { ++resets; }, [&] {
                if (fail) throw std::runtime_error("failed to close");
                return ++records;
            });
        };
        for (unsigned frame = 0; frame < 18; ++frame)
            Check(submit(frame % 2, frame % 3) == frame % 6 + 1, "reuse only the matching pair of slots");
        Check(resets == 2 && records == 6, "three closed lists share each idle allocator");
        const auto rejected = [&](unsigned slot, unsigned allocation, unsigned count) {
            try { submit(0, slot, allocation, count); }
            catch (const std::runtime_error&) { return true; }
            return false;
        };
        Check(rejected(3, 1, 18) && rejected(0, 0, 18) && rejected(0, 1, 17) && records == 6,
            "reject invalid slot, expired output and truncated range even on a hit");
        Check(submit(0, 0, 2) == 7 && submit(0, 2) == 8 && submit(1, 1) == 2 && resets == 3,
            "replacing an output invalidates all lists on its allocator only");
        ++layout[0].binding;
        Check(submit(0, 0, 2) == 9, "same count with different binding");
        --layout[1].count;
        Check(submit(0, 0, 2) == 10, "dispatch size changed");
        slots[0].Clear();
        Check(submit(0, 0, 2) == 11, "replaced readback resources");
        fail = true;
        Check(rejected(1, 1, 18), "propagate failed recording");
        fail = false;
        Check(submit(0, 0, 2) == 12 && resets == 7, "reset after a failed recording before retry");
    }

    struct Bounds { int pose; };
    using History = dx12_detail::ShadowBoundsHistory<unsigned, gpu::Bone, Bounds>;
    struct Trial {
        History history;
        std::vector<unsigned> layout{17};
        std::vector<gpu::Bone> bones{gpu::Bone{}};
        std::array<int, History::slotCount> values{};
        std::array<std::uint64_t, History::slotCount> busy{};
        std::uint64_t sequence = 0, completed = 0, revision = 1;
        unsigned reads = 0, waits = 0;
        bool failRead = false;
        int Frame(int pose, bool playing = true) {
            bones[0].matrix[12] = static_cast<float>(pose);
            const auto result = history.Resolve(layout, revision, bones, playing, completed,
                [&](std::uint64_t value) {
                    Check(value <= sequence, "wait on a signalled bounds request");
                    ++waits;
                    completed = value;
                },
                [&](unsigned i) {
                    Check(busy[i] <= completed, "do not overwrite in-flight bounds resources");
                    values[i] = pose;
                    return busy[i] = ++sequence;
                },
                [&](unsigned i, std::vector<Bounds>& out) {
                    Check(busy[i] <= completed, "map only completed bounds");
                    ++reads;
                    out.assign(layout.size(), Bounds{values[i]});
                    if (failRead) throw std::runtime_error("simulate failed bounds read");
                });
            if (result.objects.empty()) return 0;
            return result.delayed ? -result.objects[0].pose : result.objects[0].pose;
        }
    };
    {
        Trial t;
        Check(t.Frame(1) == 1 && t.Frame(2) == -1 && t.Frame(3) == -1, "only delayed poses need expansion");
        t.completed = t.sequence;
        Check(t.Frame(3) == 3 && t.reads == 2 && t.sequence == 3,
            "both slots ready publish latest fence once regardless of slot order");
        Check(t.Frame(3, false) == 3 && t.sequence == 3, "exact stop reuses raw bounds");
    }
    {
        Trial t;
        t.Frame(1); t.Frame(2);
        Check(t.Frame(2) == -1 && t.sequence == 2, "identical pending pose avoids another GPU submission");
        Check(t.Frame(2, false) == 2 && t.sequence == 2 && t.waits == 2,
            "exact stop waits for the matching pending pose");
        ++t.revision;
        Check(t.Frame(2) == -2 && t.sequence == 3, "vertex revision invalidates an unchanged bone pose");
        t.revision = 0;
        Check(t.Frame(2, false) == 2 && t.Frame(2, false) == 2 && t.sequence == 5,
            "zero geometry revision never proves an exact match");
    }
    {
        Trial t;
        t.Frame(1); t.Frame(2);
        Check(t.Frame(3, false) == 3 && t.Frame(3, false) == 3 && t.sequence == 3 && t.reads == 2,
            "older pending result cannot overwrite a synchronous result");
        t.Frame(4); t.Frame(5);
        t.layout[0] = 42;
        Check(t.Frame(6) == 6, "same count with a replaced model forces a fresh read");
        t.Frame(7); t.Frame(8);
        t.history.Invalidate();
        t.completed = t.sequence;
        Check(t.Frame(15) == 15, "reenabling shadows with the same layout rejects pre-disable results");
        t.Frame(16); t.Frame(17);
        t.layout.clear();
        Check(t.Frame(9) == 0, "empty scene has no reusable bounds");
        t.layout.push_back(42);
        Check(t.Frame(10) == 10, "restore after empty scene retires old slots safely");
    }
    {
        Trial t;
        t.Frame(1); t.Frame(2);
        t.completed = t.sequence;
        t.failRead = true;
        bool failed = false;
        try { t.Frame(2); } catch (const std::runtime_error&) { failed = true; }
        t.failRead = false;
        Check(failed && t.Frame(2, false) == 2 && t.sequence == 2, "failed mapping retries before publishing");
    }
}
