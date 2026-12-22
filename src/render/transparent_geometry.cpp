#include "mikumikustudio/transparent_geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <queue>
#include <utility>

namespace mikumikustudio::transparent_geometry {
namespace {
struct Plane { double n[3]{}, d = 0; };
struct Limits { std::size_t extra; unsigned depth; double epsilon; };
double Distance(const Plane& p, const Vertex& v) {
    return p.n[0]*v.p[0] + p.n[1]*v.p[1] + p.n[2]*v.p[2] + p.d;
}
bool Valid(const Triangle& t) {
    for (const auto& v : t.v) {
        if (!(v.inverseW > 0) || !std::isfinite(v.inverseW)) return false;
        for (auto p : v.p) if (!std::isfinite(p)) return false;
    }
    return true;
}
bool VisibleArea(const Triangle& t) {
    const auto* a = t.v[0].p; const auto* b = t.v[1].p; const auto* c = t.v[2].p;
    return std::abs((b[0]-a[0])*(c[1]-a[1]) - (b[1]-a[1])*(c[0]-a[0])) > 1e-24;
}
bool FacePlane(const Triangle& t, Plane& plane) {
    double a[3], b[3];
    for (int i = 0; i < 3; ++i) { a[i] = t.v[1].p[i]-t.v[0].p[i]; b[i] = t.v[2].p[i]-t.v[0].p[i]; }
    plane.n[0] = a[1]*b[2] - a[2]*b[1];
    plane.n[1] = a[2]*b[0] - a[0]*b[2];
    plane.n[2] = a[0]*b[1] - a[1]*b[0];
    const double length = std::sqrt(plane.n[0]*plane.n[0] + plane.n[1]*plane.n[1] + plane.n[2]*plane.n[2]);
    if (!(length > 1e-30) || !std::isfinite(length)) return false;
    plane.d = 0;
    for (int i = 0; i < 3; ++i) { plane.n[i] /= length; plane.d -= plane.n[i]*t.v[0].p[i]; }
    return true;
}
// -1: negative, 0: coplanar, 1: positive, 2: straddling.
int Classify(const Triangle& t, const Plane& plane, double epsilon) {
    bool positive = false, negative = false;
    for (const auto& v : t.v) {
        const double d = Distance(plane, v);
        positive |= d > epsilon; negative |= d < -epsilon;
    }
    return positive && negative ? 2 : positive ? 1 : negative ? -1 : 0;
}
// Maximum's whole-face fallback uses projected depth. Bucket tiers use the
// original face's linear camera depth, avoiding perspective compression.
double Depth(const Triangle& t) {
    return t.v[0].p[2]+t.v[1].p[2]+t.v[2].p[2];
}
double BucketDepth(const Triangle& t) {
    return std::isfinite(t.linearDepth) ? t.linearDepth : Depth(t);
}
void Approximate(std::vector<Triangle>& triangles,std::size_t first=0,
                 std::size_t last=std::numeric_limits<std::size_t>::max()) {
    last=std::min(last,triangles.size());
    std::stable_sort(triangles.begin()+first, triangles.begin()+last, [](const Triangle& a, const Triangle& b) {
        const double za = Depth(a), zb = Depth(b);
        return za == zb ? a.ordinal < b.ordinal : za > zb;
    });
}
// One stable counting pass over a fixed number of depth buckets, far to near.
// Every triangle lands in exactly one bucket, so the result holds the same
// triangles as the input, only reordered, and the input order is preserved
// inside a bucket.  A zero span collapses to a single bucket and a non-finite
// depth leaves the order untouched; both are safe, not errors.  Returns how
// many buckets the pass filled.
template<std::size_t kBuckets>
std::size_t BucketOrder(std::vector<Triangle>& triangles, std::size_t first = 0,
                        std::size_t last = std::numeric_limits<std::size_t>::max()) {
    last=std::min(last,triangles.size());
    if (first>=last) return 0;
    double nearDepth = std::numeric_limits<double>::infinity();
    double farDepth = -std::numeric_limits<double>::infinity();
    for (std::size_t i=first;i<last;++i) {
        const auto& t=triangles[i];
        const double depth = BucketDepth(t);
        if (!std::isfinite(depth)) return 0;
        nearDepth = std::min(nearDepth, depth);
        farDepth = std::max(farDepth, depth);
    }
    // Halve opposite extremes before subtraction. For tiny spans divide the
    // offset by the span first so that the reciprocal cannot overflow.
    const bool halve = nearDepth < 0 && farDepth >= std::numeric_limits<double>::max() + nearDepth;
    const double origin = halve ? nearDepth * 0.5 : nearDepth;
    const double span = (halve ? farDepth * 0.5 : farDepth) - origin;
    const double scale = span >= kBuckets * std::numeric_limits<double>::min() ? double(kBuckets)/span : 0;
    // Bucket 0 holds the farthest depth, bucket kBuckets-1 the nearest.
    const auto bucketOf = [&](const Triangle& t) {
        if (span == 0) return std::size_t{0};
        const double depth = BucketDepth(t);
        const double offset = (halve ? depth * 0.5 : depth) - origin;
        const double forward = scale > 0 ? offset * scale : (offset / span) * kBuckets;
        const std::size_t step = forward > 0 ? std::size_t(std::min(forward, double(kBuckets))) : 0;
        return kBuckets - 1 - std::min(kBuckets - 1, step);
    };
    std::array<std::size_t, kBuckets> counts{};
    for (std::size_t i=first;i<last;++i)
        if (!(triangles[i].flags & kOutsideFrustum)) ++counts[bucketOf(triangles[i])];
    std::array<std::size_t, kBuckets> write{};
    std::size_t running = 0, used = 0;
    for (std::size_t b = 0; b < kBuckets; ++b) {
        write[b] = running;
        running += counts[b];
        if (counts[b]) ++used;
    }
    // Writing the input in its own order is what keeps each bucket stable.
    std::vector<Triangle> ordered(running);
    for (std::size_t i=first;i<last;++i)
        if (!(triangles[i].flags & kOutsideFrustum)) ordered[write[bucketOf(triangles[i])]++] = triangles[i];
    // Leave offscreen faces in their source slots. Native callers subsequently
    // compact them away; MME keeps the unmodified submissions and vertex IDs.
    std::size_t at=0;
    for (std::size_t i=first;i<last;++i)
        if (!(triangles[i].flags & kOutsideFrustum)) triangles[i]=std::move(ordered[at++]);
    return used;
}
Plane ChoosePlane(const std::vector<Triangle>& triangles, double epsilon) {
    Plane best{};
    double bestScore = std::numeric_limits<double>::infinity();
    const auto consider = [&](const Plane& candidate) {
        std::size_t positive = 0, negative = 0, crossing = 0, coplanar = 0;
        for (const auto& t : triangles) {
            switch (Classify(t, candidate, epsilon)) {
            case -1: ++negative; break;
            case 1: ++positive; break;
            case 2: ++crossing; break;
            default: ++coplanar; break;
            }
        }
        // A plane with no progress cannot partition this leaf.
        if (!coplanar && (!positive || !negative) && !crossing) return;
        const double score = crossing * 4.0 + std::abs(double(positive)-double(negative)) * .5 - coplanar;
        if (score < bestScore) { bestScore = score; best = candidate; }
    };
    const std::size_t samples = std::min<std::size_t>(12, triangles.size());
    for (std::size_t i = 0; i < samples; ++i) {
        Plane p;
        if (FacePlane(triangles[i*(triangles.size()-1)/std::max<std::size_t>(1, samples-1)], p)) consider(p);
    }
    if (triangles.size() > 64) {
        std::vector<double> centers(triangles.size());
        for (int axis = 0; axis < 3; ++axis) {
            for (std::size_t i = 0; i < triangles.size(); ++i)
                centers[i] = (triangles[i].v[0].p[axis]+triangles[i].v[1].p[axis]+triangles[i].v[2].p[axis])/3;
            auto mid = centers.begin() + centers.size()/2;
            std::nth_element(centers.begin(), mid, centers.end());
            Plane p; p.n[axis] = 1; p.d = -*mid; consider(p);
        }
    }
    return best;
}
Vertex Intersection(const Vertex& a, const Vertex& b, double da, double db) {
    const double t = std::clamp(da/(da-db), 0.0, 1.0);
    Vertex out{};
    out.inverseW = a.inverseW + t*(b.inverseW-a.inverseW);
    const double lambda = t*b.inverseW/out.inverseW;
    for (int i = 0; i < 3; ++i) out.p[i] = a.p[i] + t*(b.p[i]-a.p[i]);
    for (int i = 0; i < 24; ++i) out.data[i] = float(a.data[i] + lambda*(double(b.data[i])-a.data[i]));
    return out;
}
void EmitPolygon(const std::array<Vertex, 5>& polygon, unsigned count, const Triangle& original,
                 std::vector<Triangle>& destination) {
    for (unsigned i = 1; i + 1 < count; ++i) {
        Triangle t{}; t.v[0] = polygon[0]; t.v[1] = polygon[i]; t.v[2] = polygon[i+1];
        t.draw = original.draw; t.ordinal = original.ordinal; t.object = original.object; t.flags = original.flags;
        if (VisibleArea(t)) destination.push_back(t);
    }
}
void Split(const Triangle& triangle, const Plane& plane,
           std::vector<Triangle>& positive, std::vector<Triangle>& negative) {
    // Use exact distances here, not the classification tolerance: moving an
    // endpoint to a plane can introduce cracks or erase very thin fragments.
    std::array<Vertex, 5> front{}, back{}; unsigned nf = 0, nb = 0;
    auto previous = triangle.v[2]; double dp = Distance(plane, previous);
    for (const auto& current : triangle.v) {
        const double dc = Distance(plane, current);
        if ((dp < 0 && dc > 0) || (dp > 0 && dc < 0)) {
            auto crossing = Intersection(previous, current, dp, dc);
            front[nf++] = crossing; back[nb++] = crossing;
        }
        if (dc >= 0) front[nf++] = current;
        if (dc <= 0) back[nb++] = current;
        previous = current; dp = dc;
    }
    EmitPolygon(front, nf, triangle, positive);
    EmitPolygon(back, nb, triangle, negative);
}
struct Work { std::vector<Triangle> triangles; unsigned depth = 0; bool emit = false; };
} // namespace

unsigned FrustumOutsidePlanes(const double clip[4]) noexcept {
    if (!clip) return 0;
    double scale=1;
    for(int i=0;i<4;++i) {
        if(!std::isfinite(clip[i]))return 0;
        scale=std::max(scale,std::abs(clip[i]));
    }
    const double epsilon=scale*1e-9;
    const double distances[]={clip[3]+clip[0],clip[3]-clip[0],clip[3]+clip[1],
        clip[3]-clip[1],clip[2],clip[3]-clip[2]};
    unsigned mask=0;
    for(unsigned i=0;i<6;++i)if(distances[i]<-epsilon)mask|=1u<<i;
    return mask;
}

namespace {
std::vector<Triangle> OrderImpl(const std::vector<Triangle>& input,
                               TransparentSortPrecision precision, Statistics& stats, bool crossObjects,
                               bool splitIntersections, bool retainOutside) {
    const bool bucketed = precision == TransparentSortPrecision::Low ||
        precision == TransparentSortPrecision::Standard || precision == TransparentSortPrecision::High;
    if (!bucketed && precision != TransparentSortPrecision::Maximum) {
        stats.limited = precision != TransparentSortPrecision::Off;
        return input;
    }
    if (!crossObjects && precision == TransparentSortPrecision::Maximum && splitIntersections) {
        std::vector<Triangle> output;output.reserve(input.size());
        for(std::size_t first=0;first<input.size();) {
            std::size_t end=first+1;
            while(end<input.size() && input[end].object==input[first].object)++end;
            Statistics part{};
            auto ordered = OrderImpl(std::vector<Triangle>(input.begin()+first,input.begin()+end),
                                     precision, part, true, splitIntersections, retainOutside);
            output.insert(output.end(),ordered.begin(),ordered.end());
            stats.splitCount+=part.splitCount;stats.limited|=part.limited;first=end;
        }
        return output;
    }
    std::vector<Triangle> filtered; filtered.reserve(input.size());
    // An entirely rejected object still separates two runs of the same ID.
    for (std::size_t i = 0; i < input.size();) {
        const auto object = input[i].object;
        const auto first = filtered.size();
        do {
            const auto& t = input[i++];
            if (!Valid(t)) { stats.limited = true; continue; }
            if (!VisibleArea(t)) continue;
            if (bucketed && (t.flags & kOutsideFrustum)) ++stats.offscreenTriangles;
            filtered.push_back(t);
        } while (i < input.size() && (crossObjects || input[i].object == object));
        if (first == filtered.size()) continue;
        if (bucketed) {
            const auto used = precision == TransparentSortPrecision::Low ?
                BucketOrder<16>(filtered,first) : precision == TransparentSortPrecision::Standard ?
                BucketOrder<64>(filtered,first) : BucketOrder<256>(filtered,first);
            stats.bucketCount = std::max(stats.bucketCount,used);
        } else if (!splitIntersections) {
            // Vertex-history MME effects require intact faces and exact depth order.
            Approximate(filtered,first);
        }
    }
    if (bucketed || !splitIntersections) {
        if (stats.offscreenTriangles && !retainOutside) {
            filtered.erase(std::remove_if(filtered.begin(),filtered.end(),[](const Triangle& t) {
                return (t.flags & kOutsideFrustum)!=0;
            }),filtered.end());
        }
        return filtered;
    }
    constexpr Limits limit{4000000, 512, 2e-13};
    std::size_t extra = 0;
    std::vector<Triangle> output; output.reserve(filtered.size());
    std::vector<Work> stack;
    stack.push_back({std::move(filtered), 0, false});
    while (!stack.empty()) {
        auto work = std::move(stack.back()); stack.pop_back();
        auto& triangles = work.triangles;
        if (triangles.empty()) continue;
        if (work.emit || triangles.size() == 1) {
            output.insert(output.end(), triangles.begin(), triangles.end()); continue;
        }
        if (work.depth >= limit.depth || extra >= limit.extra) {
            stats.limited = true; Approximate(triangles);
            output.insert(output.end(), triangles.begin(), triangles.end()); continue;
        }
        const Plane plane = ChoosePlane(triangles, limit.epsilon);
        std::size_t crossings = 0;
        for (const auto& t : triangles) crossings += Classify(t, plane, limit.epsilon) == 2;
        if (crossings > (limit.extra-extra)/2) {
            stats.limited = true; Approximate(triangles);
            output.insert(output.end(), triangles.begin(), triangles.end()); continue;
        }
        std::vector<Triangle> positive, negative, coplanar;
        positive.reserve(triangles.size()/2); negative.reserve(triangles.size()/2);
        for (const auto& t : triangles) {
            switch (Classify(t, plane, limit.epsilon)) {
            case -1: negative.push_back(t); break;
            case 1: positive.push_back(t); break;
            case 2: Split(t, plane, positive, negative); ++stats.splitCount; break;
            default: coplanar.push_back(t); break;
            }
        }
        const auto generated = positive.size()+negative.size()+coplanar.size();
        if (generated > triangles.size()) extra += generated-triangles.size();
        if (coplanar.empty() && (positive.empty() || negative.empty())) {
            stats.limited = true; Approximate(triangles);
            output.insert(output.end(), triangles.begin(), triangles.end()); continue;
        }
        std::stable_sort(coplanar.begin(), coplanar.end(), [](const Triangle& a, const Triangle& b) { return a.ordinal < b.ordinal; });
        // Viewing rays point along +Z in NDC. Stack is LIFO: near, coplanar,
        // far are pushed in that order so the farther child is emitted first.
        if (plane.n[2] >= 0) {
            stack.push_back({std::move(negative), work.depth+1, false});
            stack.push_back({std::move(coplanar), work.depth+1, true});
            stack.push_back({std::move(positive), work.depth+1, false});
        } else {
            stack.push_back({std::move(positive), work.depth+1, false});
            stack.push_back({std::move(coplanar), work.depth+1, true});
            stack.push_back({std::move(negative), work.depth+1, false});
        }
    }
    return output;
}
} // namespace

std::vector<Triangle> Order(const std::vector<Triangle>& input,
                           TransparentSortPrecision precision, Statistics& stats, bool crossObjects,
                           bool splitIntersections, bool retainOutside) {
    // Publish only after all allocations, including a pass-through copy, succeed.
    Statistics completed{};
    auto output = OrderImpl(input, precision, completed, crossObjects, splitIntersections, retainOutside);
    completed.inputTriangles = input.size();
    completed.outputTriangles = output.size();
    stats = completed;
    return output;
}

bool BatchDraws(std::vector<Triangle>& ordered, unsigned width, unsigned height,
                std::size_t budget) {
    const std::size_t n = ordered.size();
    if (n < 2 || !width || !height || n > budget) return false;
    const auto runs = [](const auto& sequence) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < sequence.size(); ++i)
            count += i == 0 || sequence[i].draw != sequence[i - 1].draw;
        return count;
    };
    const auto originalRuns = runs(ordered);
    if (originalRuns < 3) return false;

    // Each screen tile carries a chain in original order. Sharing a tile can
    // add an unnecessary dependency, but never removes a visible dependency.
    // This bounds work by covered tiles rather than overlapping triangle pairs
    // (thousands of small overlapping faces made pairwise analysis expensive).
    constexpr unsigned grid = 256;
    struct Bounds { unsigned x0, x1, y0, y1; };
    std::vector<Bounds> bounds;
    bounds.reserve(n);
    std::vector<std::uint32_t> owners;
    owners.reserve(n);
    const auto cell = [](double p) {
        return static_cast<unsigned>(std::clamp((p + 1) * (grid / 2), 0.0, double(grid - 1)));
    };
    for (std::size_t i = 0; i < n; ++i) {
        double minX = 1, maxX = -1, minY = 1, maxY = -1;
        for (int v = 0; v < 3; ++v) {
            const auto& p = ordered[i].v[v].p;
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) ||
                !std::isfinite(p[2])) return false;
            minX = std::min(minX, p[0]); maxX = std::max(maxX, p[0]);
            minY = std::min(minY, p[1]); maxY = std::max(maxY, p[1]);
        }
        // One pixel on each side includes multisample and rounding margins.
        Bounds b{cell(minX - 2.0 / width), cell(maxX + 2.0 / width),
                 cell(minY - 2.0 / height), cell(maxY + 2.0 / height)};
        const std::size_t visits = std::size_t(b.x1 - b.x0 + 1) * (b.y1 - b.y0 + 1);
        if (visits > budget) return false;
        budget -= visits;
        bounds.push_back(b);
        owners.push_back(ordered[i].draw);
    }
    // Draw identities may be sparse UINTs. Never size an array by the largest.
    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    if (owners.size() < 2) return false;
    std::vector<std::size_t> owner(n);
    for (std::size_t i = 0; i < n; ++i)
        owner[i] = std::lower_bound(owners.begin(), owners.end(), ordered[i].draw) - owners.begin();

    std::vector<std::size_t> degree(n, 0);
    std::vector<std::pair<std::size_t, std::size_t>> edges;
    std::vector<std::size_t> last(grid * grid, n), seen(n, n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto b = bounds[i];
        for (unsigned y = b.y0; y <= b.y1; ++y) for (unsigned x = b.x0; x <= b.x1; ++x) {
            auto& previous = last[y * grid + x];
            if (previous != n && seen[previous] != i) {
                seen[previous] = i;
                edges.push_back({previous, i});
                ++degree[i];
            }
            previous = i;
        }
    }

    // Edges follow sequence positions, not source ordinals (split pieces can
    // share an ordinal). The resulting graph is acyclic by construction.
    std::vector<std::size_t> offsets(n + 1, 0);
    for (const auto& edge : edges) ++offsets[edge.first + 1];
    std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
    auto write = offsets;
    std::vector<std::size_t> targets(edges.size());
    for (const auto& edge : edges) targets[write[edge.first]++] = edge.second;
    using Queue = std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<std::size_t>>;
    std::vector<Queue> ready(owners.size());
    Queue earliest;
    const auto enqueue = [&](std::size_t i) { ready[owner[i]].push(i); earliest.push(i); };
    for (std::size_t i = 0; i < n; ++i) if (!degree[i]) enqueue(i);
    std::vector<bool> emitted(n, false);
    std::vector<std::size_t> permutation;
    permutation.reserve(n);
    std::size_t current = owners.size(), outputRuns = 0;
    while (permutation.size() < n) {
        if (current == owners.size() || ready[current].empty()) {
            while (!earliest.empty() && emitted[earliest.top()]) earliest.pop();
            if (earliest.empty()) return false;
            current = owner[earliest.top()];
            if (++outputRuns >= originalRuns) return false;
        }
        const auto i = ready[current].top(); ready[current].pop();
        emitted[i] = true;
        permutation.push_back(i);
        for (auto at = offsets[i]; at < offsets[i + 1]; ++at)
            if (--degree[targets[at]] == 0) enqueue(targets[at]);
    }
    std::vector<Triangle> result;
    result.reserve(n);
    for (auto i : permutation) result.push_back(ordered[i]);
    ordered.swap(result);
    return true;
}
} // namespace mikumikustudio::transparent_geometry
