#include "smaa_tables.hpp"
#include "../../third_party/smaa/AreaTex.h"
#include "../../third_party/smaa/SearchTex.h"

namespace mikumikustudio::antialias {

static_assert(sizeof(areaTexBytes) == AREATEX_WIDTH * AREATEX_HEIGHT * 2);
static_assert(sizeof(searchTexBytes) == SEARCHTEX_WIDTH * SEARCHTEX_HEIGHT);
const SmaaTable kSmaaArea{AREATEX_WIDTH, AREATEX_HEIGHT, 2, areaTexBytes};
const SmaaTable kSmaaSearch{SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1, searchTexBytes};

} // namespace mikumikustudio::antialias
