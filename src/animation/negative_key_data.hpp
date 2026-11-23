#pragma once
#include "negative_authoring.hpp"
#include <array>
#include <cstdint>
#include <limits>
#include <vector>

namespace mikumikustudio::negative_frames::detail {
// Internal storage row, not a public plugin ABI. Original v1 rows carry a null
// author and retain their old interpolation semantics. Extended producers must
// supply the complete immutable author; current-pose inference is not a fallback.
struct Key {
    unsigned char* model=nullptr;
    const void* identity=nullptr;
    int target=0,frame=0;
    bool morph=false,selected=false;
    std::array<double,16> values{};
    std::int64_t clipboardOffset=0;
    authoring::Ptr author;
    // The terminal global interval belongs to frame zero. Its immutable
    // author stays on the source row but may be dormant after a topology edit.
    authoring::Ptr zeroIncoming;
    int zeroIncomingFrom=0;
};
// Caller supplies the last registered negative row of this global track.
// Moving the carrier does not rebase authored points or reactivate this edge
// at a different frame.
inline authoring::Ptr ActiveZeroIncoming(const Key& last,authoring::Family family) noexcept {
    using Family=authoring::Family;
    const int target=family==Family::Light?3:family==Family::Shadow?4:family==Family::Gravity?5:0;
    const bool matches=family==Family::Accessory ? last.target>=1000&&last.target<1255 : target&&last.target==target;
    if(!matches||last.model||last.morph||last.frame>=0||
        last.frame<frame_limits::minimum||last.frame!=last.zeroIncomingFrom||!last.zeroIncoming||
        last.zeroIncoming->FamilyKind()!=family)return {};
    return last.zeroIncoming;
}
inline bool SameKeyData(const Key& a,const Key& b) noexcept {
    // Selection and clipboard offsets are transient UI data.
    return a.model==b.model && a.identity==b.identity && a.target==b.target &&
        a.frame==b.frame && a.morph==b.morph && a.values==b.values && authoring::Same(a.author,b.author) &&
        a.zeroIncomingFrom==b.zeroIncomingFrom && authoring::Same(a.zeroIncoming,b.zeroIncoming);
}
inline std::uint64_t AddBytes(std::uint64_t a,std::uint64_t b) noexcept {
    return b>UINT64_MAX-a?UINT64_MAX:a+b;
}
inline std::uint64_t RetainedKeyBytes(const std::vector<Key>& keys) noexcept {
    std::uint64_t bytes=keys.capacity()>UINT64_MAX/sizeof(Key)?UINT64_MAX:
        std::uint64_t(keys.capacity())*sizeof(Key);
    // Charge each reference conservatively. Sharing must not hide retained
    // payloads; globally deduplicated resource accounting is a separate layer.
    for(const auto& key:keys){
        bytes=AddBytes(bytes,authoring::RetainedBytes(key.author));
        bytes=AddBytes(bytes,authoring::RetainedBytes(key.zeroIncoming));
    }
    return bytes;
}
}
