#pragma once

namespace mikumikustudio::antialias {

// Each backend creates its own GPU textures from the same immutable tables.
struct SmaaTable {
    unsigned width, height, channels;
    const unsigned char* bytes;
};

extern const SmaaTable kSmaaArea;
extern const SmaaTable kSmaaSearch;

} // namespace mikumikustudio::antialias
