#pragma once
#include <cstdlib>
#include <new>

namespace mikumikustudio::startup_scene {
// D3D initialization can pump messages before the editor controls or world exist.
inline thread_local bool constructing = false;

class Construction {
public:
    Construction() noexcept : previous_(constructing) { constructing = true; }
    ~Construction() { constructing = previous_; }
    Construction(const Construction&) = delete;
    Construction& operator=(const Construction&) = delete;
private:
    bool previous_;
};

template<auto Allocate>
void* BulletAllocate(std::size_t size) {
    void* block = Allocate(size);
    if (!block && size && constructing) throw std::bad_alloc();
    return block;
}

void InstallBulletAllocator() noexcept;
}
