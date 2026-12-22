#include "../src/plugins/ui_gesture_recognizer.hpp"

#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>

namespace {
constexpr uint32_t navigation = MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH | MMS_UI_GESTURE_ROTATE;
constexpr uint32_t all = navigation | MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_LONG_PRESS | MMS_UI_GESTURE_DRAG;
constexpr double pi = 3.14159265358979323846;
constexpr uint64_t holdUs = 500000;
constexpr double slopDip = 5;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); return false; } } while (false)

MmsUiContactV1 contact(uint64_t id, uint32_t phase, double x, double y) {
    MmsUiContactV1 c{};
    c.h = {sizeof(c), 1, 0};
    c.contactId = id;
    c.phase = phase;
    c.localDip = {x, y};
    return c;
}

struct Sequence {
    mms_gesture::Recognizer recognizer;
    MmsUiGestureEventV1 event{};
    MmsUiContactV1 contacts[2]{};
    uint32_t allowed = all;

    bool frame(uint32_t phase, uint64_t timeUs, MmsUiContactV1 a, MmsUiContactV1 b = {}) {
        contacts[0] = a;
        contacts[1] = b;
        event.h = {sizeof(event), 1, 0};
        event.phase = phase;
        event.timeUs = timeUs;
        event.contacts = {contacts, b.phase ? 2u : 1u, sizeof(a), 1};
        return recognizer.update(event, allowed, slopDip, holdUs);
    }

    bool neutral() const {
        return !event.gesture && event.translationDip.x == 0 && event.translationDip.y == 0 &&
               event.scale == 1 && event.rotationRad == 0;
    }
};

bool singleContact() {
    Sequence s;
    const auto down = contact(2, MMS_UI_CONTACT_DOWN, -20, 40);
    const auto up = contact(2, MMS_UI_CONTACT_UP, -17, 44);
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down) && s.neutral());
    CHECK(s.frame(MMS_UI_GESTURE_END, holdUs, up));
    CHECK(s.event.gesture == MMS_UI_GESTURE_TAP && s.event.centerDip.x == -17 && s.event.centerDip.y == 44);
    CHECK(!s.frame(MMS_UI_GESTURE_END, holdUs, up));

    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down));
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 1 + holdUs, contact(2, MMS_UI_CONTACT_STATIONARY, -20, 40)));
    CHECK(s.neutral());
    CHECK(s.frame(MMS_UI_GESTURE_END, 1 + holdUs, up));
    CHECK(s.event.gesture == MMS_UI_GESTURE_LONG_PRESS);

    // Movement can occur exclusively in the final sample.
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down));
    CHECK(s.frame(MMS_UI_GESTURE_END, 1, contact(2, MMS_UI_CONTACT_UP, -26, 48)));
    CHECK(s.event.gesture == MMS_UI_GESTURE_DRAG);
    CHECK(s.event.translationDip.x == -6 && s.event.translationDip.y == 8);
    const auto move = contact(2, MMS_UI_CONTACT_MOVE, -20, 56);
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down));
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 2, move));
    CHECK(s.frame(MMS_UI_GESTURE_END, 2 + holdUs, contact(2, MMS_UI_CONTACT_UP, -20, 40)));
    CHECK(s.event.gesture == MMS_UI_GESTURE_DRAG && s.event.translationDip.y == 0);

    s.allowed = MMS_UI_GESTURE_TAP;
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down));
    CHECK(!s.frame(MMS_UI_GESTURE_END, 1 + holdUs, up));
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down));
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 2, move) && s.neutral());
    CHECK(!s.frame(MMS_UI_GESTURE_END, 3, up));
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down));
    CHECK(!s.frame(MMS_UI_GESTURE_UPDATE, 2, move, contact(3, MMS_UI_CONTACT_DOWN, 0, 0)));
    CHECK(!s.frame(MMS_UI_GESTURE_END, 3, up));
    return true;
}

bool navigationAfterDrag() {
    Sequence s;
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, contact(1, MMS_UI_CONTACT_DOWN, 0, 0)));
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 1, contact(1, MMS_UI_CONTACT_MOVE, 12, 0)));
    CHECK(s.event.gesture == MMS_UI_GESTURE_DRAG);
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 2, contact(1, MMS_UI_CONTACT_MOVE, 20, 0),
                  contact(2, MMS_UI_CONTACT_DOWN, 40, 0)));
    CHECK(s.neutral() && s.event.centerDip.x == 30 && s.event.centerDip.y == 0);
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 3, contact(1, MMS_UI_CONTACT_MOVE, 40, -25),
                  contact(2, MMS_UI_CONTACT_MOVE, 40, 15)));
    CHECK(s.event.gesture == navigation);
    CHECK(s.event.translationDip.x == 10 && s.event.translationDip.y == -5);
    CHECK(s.event.scale == 2 && std::abs(s.event.rotationRad - pi / 2) < 1e-12);
    CHECK(s.frame(MMS_UI_GESTURE_END, 4, contact(1, MMS_UI_CONTACT_UP, 40, -45),
                  contact(2, MMS_UI_CONTACT_STATIONARY, 40, 15)));
    CHECK(s.event.gesture == navigation && s.event.scale == 3 && s.event.translationDip.y == -15);
    CHECK(!s.frame(MMS_UI_GESTURE_END, 5, contact(2, MMS_UI_CONTACT_UP, 40, 15)));
    return true;
}

bool pairThresholds() {
    Sequence s;
    const auto left = contact(2, MMS_UI_CONTACT_DOWN, -20, 0);
    const auto right = contact(1, MMS_UI_CONTACT_DOWN, 20, 0);
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, left, right) && s.neutral());
    CHECK(!s.frame(MMS_UI_GESTURE_END, 1, contact(2, MMS_UI_CONTACT_UP, -20, 1),
                   contact(1, MMS_UI_CONTACT_UP, 19, -1)));
    s.allowed = MMS_UI_GESTURE_PAN;
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, left, right));
    CHECK(s.frame(MMS_UI_GESTURE_END, 1, contact(2, MMS_UI_CONTACT_UP, 0, 0),
                  contact(1, MMS_UI_CONTACT_UP, 0, 60)));
    CHECK(s.event.gesture == MMS_UI_GESTURE_PAN && s.event.translationDip.y == 30);
    CHECK(s.event.rotationRad == 0 && s.event.scale == 1);

    s.allowed = navigation;
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, contact(2, MMS_UI_CONTACT_DOWN, 0, 0),
                  contact(1, MMS_UI_CONTACT_DOWN, 0, 0)));
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 1, contact(2, MMS_UI_CONTACT_MOVE, -20, 0),
                  contact(1, MMS_UI_CONTACT_MOVE, 20, 0)) && s.neutral());
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 2, contact(2, MMS_UI_CONTACT_MOVE, -10, 0),
                  contact(1, MMS_UI_CONTACT_MOVE, 10, 0)));
    CHECK(s.event.gesture == MMS_UI_GESTURE_PINCH && s.event.scale == 0.5);
    CHECK(s.frame(MMS_UI_GESTURE_UPDATE, 3, contact(2, MMS_UI_CONTACT_MOVE, 0, 0),
                  contact(1, MMS_UI_CONTACT_MOVE, 0, 0)));
    CHECK(s.event.scale == 0.5);
    CHECK(s.frame(MMS_UI_GESTURE_END, 4, contact(2, MMS_UI_CONTACT_MOVE, 10, 0),
                  contact(1, MMS_UI_CONTACT_UP, -10, 0)));
    CHECK(s.event.gesture == MMS_UI_GESTURE_PINCH && s.event.rotationRad == 0);
    return true;
}

bool rotationWrap() {
    Sequence s;
    for (int direction : {-1, 1}) {
        for (int i = 0; i <= 12; ++i) {
            const double angle = direction * i * pi / 4;
            const double x = 20 * std::cos(angle), y = 20 * std::sin(angle);
            const auto phase = !i ? MMS_UI_CONTACT_DOWN : i == 12 ? MMS_UI_CONTACT_UP : MMS_UI_CONTACT_MOVE;
            CHECK(s.frame(!i ? MMS_UI_GESTURE_BEGIN : i == 12 ? MMS_UI_GESTURE_END : MMS_UI_GESTURE_UPDATE,
                          i, contact(1, phase, -x, -y), contact(2, phase, x, y)));
            CHECK(s.event.gesture == (i ? MMS_UI_GESTURE_ROTATE : 0u));
            CHECK(std::abs(s.event.rotationRad - angle) < 1e-12);
        }
    }
    return true;
}

bool invalidFrames() {
    Sequence s;
    const auto down = contact(1, MMS_UI_CONTACT_DOWN, 0, 0);
    const auto up = contact(1, MMS_UI_CONTACT_UP, 0, 0);
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, down));
    CHECK(s.frame(MMS_UI_GESTURE_CANCEL, 1, contact(1, MMS_UI_CONTACT_CANCEL, 0, 0)));
    CHECK(!s.frame(MMS_UI_GESTURE_END, 2, up));
    CHECK(!s.frame(MMS_UI_GESTURE_BEGIN, 0, down, down));
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 1, down));
    CHECK(!s.frame(MMS_UI_GESTURE_END, 0, up));
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, down));
    CHECK(!s.frame(MMS_UI_GESTURE_END, 1, contact(2, MMS_UI_CONTACT_UP, 0, 0)));
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, down));
    CHECK(!s.frame(MMS_UI_GESTURE_UPDATE, 1, up));
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, down, contact(2, MMS_UI_CONTACT_DOWN, 20, 0)));
    CHECK(!s.frame(MMS_UI_GESTURE_END, 1, up));
    CHECK(!s.frame(MMS_UI_GESTURE_BEGIN, 0, contact(1, MMS_UI_CONTACT_DOWN, NAN, 0)));
    constexpr double limit = (std::numeric_limits<double>::max)();
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, contact(1, MMS_UI_CONTACT_DOWN, -limit, 0)));
    CHECK(!s.frame(MMS_UI_GESTURE_END, 1, contact(1, MMS_UI_CONTACT_UP, limit, 0)));
    CHECK(s.frame(MMS_UI_GESTURE_BEGIN, 0, down));
    s.event.contacts.count = 3;
    CHECK(!s.recognizer.update(s.event, all, slopDip, holdUs));
    return true;
}
} // namespace

int main() {
    return singleContact() && navigationAfterDrag() && pairThresholds() && rotationWrap() && invalidFrames() ? 0 : 1;
}
