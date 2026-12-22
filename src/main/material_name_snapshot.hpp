#pragma once
#include "mikumikustudio/text_encoding.hpp"

namespace mikumikustudio::text_encoding {
// Acquire on the model owner thread. Renaming a material publishes a new
// table without invalidating strings borrowed from an earlier display pose.
using MaterialNameSnapshot = std::shared_ptr<const MaterialNames>;
MaterialNameSnapshot CaptureMaterialNames(const mdl::ModelRecord& model) noexcept;
}
