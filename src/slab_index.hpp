#pragma once

#include "geometry.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>

namespace hfpr {

constexpr double SLAB_PITCH = 2.0;
constexpr double SLAB_PAD = 0.501;   // 2 * 0.501 = 1.002 > 1.0 mm vertical separation guarantee
constexpr double SLAB_GAP = 1.001;   // Horizontal separation guarantee

struct Span {
    double lo, hi;
};

struct SlabVariant {
    int varIdx = 0;
    double angle = 0.0;
    double minX = 0.0, minY = 0.0;
    double w = 0.0, h = 0.0;
    // Slab s (0..numSlabs-1) covers local y in [(s-1)*SLAB_PITCH - SLAB_PAD, s*SLAB_PITCH + SLAB_PAD]
    std::vector<std::vector<Span>> bands;
    std::vector<double> left;
    std::vector<double> right;
    std::vector<int> probeOrder;
    double maxBandWidth = 0.0;
    int widestSlab = 0;
};

inline SlabVariant buildSlabVariant(const PieceType& pt, double angle, int varIdx) {
    SlabVariant sv;
    sv.varIdx = varIdx;
    sv.angle = angle;

    std::vector<Pt> local;
    if (pt.isCircle) {
        sv.minX = -pt.radius;
        sv.minY = -pt.radius;
        sv.w = 2.0 * pt.radius;
        sv.h = 2.0 * pt.radius;
    } else {
        double c = std::cos(angle), s = std::sin(angle);
        double minX = 1e18, maxX = -1e18, minY = 1e18, maxY = -1e18;
        local.reserve(pt.origVerts.size());
        for (const auto& q : pt.origVerts) {
            double rx = q.x * c - q.y * s;
            double ry = q.x * s + q.y * c;
            minX = std::min(minX, rx);
            maxX = std::max(maxX, rx);
            minY = std::min(minY, ry);
            maxY = std::max(maxY, ry);
            local.push_back({rx, ry});
        }
        sv.minX = minX;
        sv.minY = minY;
        sv.w = maxX - minX;
        sv.h = maxY - minY;
        for (auto& q : local) {
            q.x -= minX;
            q.y -= minY;
        }
    }

    int maxJ = (int)std::floor((sv.h + SLAB_PAD) / SLAB_PITCH);
    // j goes from -1 to maxJ inclusive -> slab index s = j + 1
    int numSlabs = maxJ + 2;
    sv.bands.resize(numSlabs);
    sv.left.assign(numSlabs, 1e18);
    sv.right.assign(numSlabs, -1e18);

    std::vector<Span> spans;
    std::vector<double> crossX;

    for (int s = 0; s < numSlabs; ++s) {
        int j = s - 1;
        double loY = j * SLAB_PITCH - SLAB_PAD;
        double hiY = (j + 1) * SLAB_PITCH + SLAB_PAD;
        spans.clear();

        if (pt.isCircle) {
            double r = pt.radius;
            double dy = std::max({0.0, loY - r, r - hiY});
            if (dy <= r + 1e-12) {
                double dx = std::sqrt(std::max(0.0, r * r - dy * dy));
                spans.push_back({r - dx, r + dx});
            }
        } else {
            const size_t n = local.size();
            // Project all edges intersecting [loY, hiY]
            for (size_t i = 0; i < n; ++i) {
                double x1 = local[i].x, y1 = local[i].y;
                double x2 = local[(i + 1) % n].x, y2 = local[(i + 1) % n].y;
                if (y1 > y2) { std::swap(x1, x2); std::swap(y1, y2); }
                if (y1 > hiY || y2 < loY) continue;
                double xa = (y1 == y2) ? x1 : x1 + (x2 - x1) * (std::max(y1, loY) - y1) / (y2 - y1);
                double xb = (y1 == y2) ? x2 : x1 + (x2 - x1) * (std::min(y2, hiY) - y1) / (y2 - y1);
                spans.push_back({std::min(xa, xb), std::max(xa, xb)});
            }
            // Sample interior scanlines at 3 vertical levels inside the slab to preserve exact interior + concave bays
            double sampleYs[3] = {
                loY + 0.25 * (hiY - loY),
                0.5 * (loY + hiY),
                loY + 0.75 * (hiY - loY)
            };
            for (double sy : sampleYs) {
                if (sy < 0.0 || sy > sv.h) continue;
                crossX.clear();
                for (size_t i = 0; i < n; ++i) {
                    double x1 = local[i].x, y1 = local[i].y;
                    double x2 = local[(i + 1) % n].x, y2 = local[(i + 1) % n].y;
                    if (y1 > y2) { std::swap(x1, x2); std::swap(y1, y2); }
                    if (y1 <= sy && y2 > sy) {
                        crossX.push_back(x1 + (x2 - x1) * (sy - y1) / (y2 - y1));
                    }
                }
                if (crossX.size() >= 2) {
                    std::sort(crossX.begin(), crossX.end());
                    for (size_t k = 0; k + 1 < crossX.size(); k += 2) {
                        spans.push_back({crossX[k], crossX[k + 1]});
                    }
                }
            }
        }

        if (spans.empty()) continue;
        std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) {
            return a.lo < b.lo;
        });
        auto& merged = sv.bands[s];
        merged.push_back(spans[0]);
        for (size_t k = 1; k < spans.size(); ++k) {
            if (spans[k].lo <= merged.back().hi + 1e-8) {
                merged.back().hi = std::max(merged.back().hi, spans[k].hi);
            } else {
                merged.push_back(spans[k]);
            }
        }
        sv.left[s] = merged.front().lo;
        sv.right[s] = merged.back().hi;
    }

    sv.probeOrder.reserve(numSlabs);
    for (int s = 0; s < numSlabs; ++s) {
        if (!sv.bands[s].empty()) sv.probeOrder.push_back(s);
    }
    std::sort(sv.probeOrder.begin(), sv.probeOrder.end(), [&](int a, int b) {
        return (sv.right[a] - sv.left[a]) > (sv.right[b] - sv.left[b]);
    });
    if (!sv.probeOrder.empty()) {
        sv.widestSlab = sv.probeOrder[0];
        sv.maxBandWidth = sv.bands[sv.widestSlab][0].hi - sv.bands[sv.widestSlab][0].lo;
        // Take largest single span width in widestSlab for safe lower-bound pruning
        for (const auto& sp : sv.bands[sv.widestSlab]) {
            sv.maxBandWidth = std::max(sv.maxBandWidth, sp.hi - sp.lo);
        }
    }
    return sv;
}

struct OccInterval {
    double lo, hi;
    int itemUid;
};

struct ProbeResult {
    bool found = false;
    int varIdx = -1;
    double x = 0.0;
    int row = 0;
    double cost = 1e18;
    double regret = 0.0;
};

// Dynamic Multi-Interval Horizontal Slab Index supporting O(H/pitch) add & remove for live HFPR state
class DynamicSlabGrid {
public:
    int L = 6000;
    int W = 1500;
    int numRows = 0;
    std::vector<std::vector<OccInterval>> grid;
    std::vector<double> maxFreeWidth;
    double activeMaxX = 0.0;

    DynamicSlabGrid() = default;
    DynamicSlabGrid(int fabricL, int fabricW) : L(fabricL), W(fabricW) {
        numRows = (int)std::ceil(W / SLAB_PITCH) + 5;
        grid.resize(numRows);
        maxFreeWidth.assign(numRows, (double)L);
        activeMaxX = 0.0;
    }

    void clear() {
        for (auto& line : grid) line.clear();
        std::fill(maxFreeWidth.begin(), maxFreeWidth.end(), (double)L);
        activeMaxX = 0.0;
    }

    inline void recomputeRowFree(int r) {
        const auto& line = grid[r];
        if (line.empty()) {
            maxFreeWidth[r] = (double)L;
            return;
        }
        double bestFree = line[0].lo - SLAB_GAP;
        double curRight = line[0].hi;
        for (size_t i = 1; i < line.size(); ++i) {
            if (line[i].lo > curRight) {
                bestFree = std::max(bestFree, line[i].lo - curRight - 2.0 * SLAB_GAP);
            }
            curRight = std::max(curRight, line[i].hi);
        }
        bestFree = std::max(bestFree, (double)L - curRight - SLAB_GAP);
        maxFreeWidth[r] = std::max(0.0, bestFree);
    }

    void addItem(int itemUid, const SlabVariant& sv, double x, int row) {
        int ns = (int)sv.bands.size();
        for (int s = 0; s < ns; ++s) {
            const auto& band = sv.bands[s];
            if (band.empty()) continue;
            int r = row + s;
            if (r < 0 || r >= numRows) continue;
            auto& line = grid[r];
            for (const auto& sp : band) {
                double lo = sp.lo + x;
                double hi = sp.hi + x;
                auto it = std::lower_bound(line.begin(), line.end(), lo,
                    [](const OccInterval& o, double val) { return o.lo < val; });
                line.insert(it, {lo, hi, itemUid});
            }
            recomputeRowFree(r);
        }
        activeMaxX = std::max(activeMaxX, x + sv.w);
    }

    void removeItem(int itemUid, int row, int numSlabs) {
        int r0 = std::max(0, row);
        int r1 = std::min(numRows - 1, row + numSlabs - 1);
        for (int r = r0; r <= r1; ++r) {
            auto& line = grid[r];
            auto newEnd = std::remove_if(line.begin(), line.end(),
                [itemUid](const OccInterval& o) { return o.itemUid == itemUid; });
            if (newEnd != line.end()) {
                line.erase(newEnd, line.end());
                recomputeRowFree(r);
            }
        }
    }

    void recomputeActiveMaxX() {
        double mx = 0.0;
        for (const auto& line : grid) {
            for (const auto& o : line) mx = std::max(mx, o.hi);
        }
        activeMaxX = mx;
    }

    // Check feasibility and find minimum valid x >= startX for variant sv at fixed row, bounded by x <= maxAllowedX.
    // Always writes the exact reached x into outNextX (for monotonic hint advancement without skipping valid positions).
    inline double findMinXAtRow(const SlabVariant& sv, int row, double startX, double maxAllowedX, double* outNextX = nullptr) const {
        if (row + sv.widestSlab >= numRows) return 1e18;
        if (maxFreeWidth[row + sv.widestSlab] < sv.maxBandWidth - 1e-8) return 1e18;

        double x = startX;
        const auto& order = sv.probeOrder;
        const size_t m = order.size();
        size_t j = 0;
        while (x <= maxAllowedX && j < m) {
            int s = order[j];
            int r = row + s;
            if (r < 0 || r >= numRows) return 1e18;
            const auto& line = grid[r];
            if (line.empty()) {
                ++j;
                continue;
            }
            const auto& band = sv.bands[s];
            double jump = x;
            for (const auto& sp : band) {
                double needLo = x + sp.lo;
                double needHi = x + sp.hi;
                size_t lo = 0, hi = line.size();
                while (lo < hi) {
                    size_t mid = (lo + hi) >> 1;
                    if (line[mid].hi + SLAB_GAP <= needLo + 1e-9) lo = mid + 1;
                    else hi = mid;
                }
                if (lo < line.size() && line[lo].lo < needHi + SLAB_GAP - 1e-9) {
                    jump = std::max(jump, line[lo].hi + SLAB_GAP - sp.lo);
                }
            }
            if (jump > x + 1e-9) {
                x = jump;
                j = 0;
            } else {
                ++j;
            }
        }
        if (outNextX) *outNextX = x;
        return (j == m && x <= maxAllowedX) ? x : 1e18;
    }

    // Probe across a list of candidate variants
    // costMode: 0 = minimize x + w (rightmost extent), 1 = minimize x (leftmost)
    ProbeResult probeVariants(
        const std::vector<SlabVariant>& vars,
        const std::vector<int>& varIndices,
        int stride,
        double capX,
        int costMode = 0,
        double yTieBreak = 1e-4,
        std::vector<std::vector<double>>* rowHint = nullptr
    ) const {
        ProbeResult best;
        double secondBestCost = 1e18;

        for (int vi : varIndices) {
            const auto& sv = vars[vi];
            if (sv.w > capX - 2.0 * EDGE_PAD || sv.h > (double)W - 2.0 * EDGE_PAD) continue;
            int maxRow = (int)std::floor(((double)W - 2.0 * EDGE_PAD - sv.h) / SLAB_PITCH);
            double localBestX = 1e18;
            double* hints = (rowHint && vi < (int)rowHint->size()) ? (*rowHint)[vi].data() : nullptr;

            for (int row = 0; row <= maxRow; row += stride) {
                double maxAllowedX = std::min(capX - EDGE_PAD - sv.w, localBestX);
                if (costMode == 0 && best.found) {
                    maxAllowedX = std::min(maxAllowedX, best.cost - sv.w);
                } else if (costMode == 1 && best.found) {
                    maxAllowedX = std::min(maxAllowedX, best.cost);
                }
                if (maxAllowedX < EDGE_PAD) continue;

                double startX = hints ? std::max(EDGE_PAD, hints[row]) : EDGE_PAD;
                if (startX > maxAllowedX) continue;

                double reachedX = startX;
                double x = findMinXAtRow(sv, row, startX, maxAllowedX, &reachedX);
                if (hints) {
                    hints[row] = std::max(hints[row], reachedX);
                }
                if (x >= 1e17) continue;

                double y = row * SLAB_PITCH + EDGE_PAD;
                double cost = (costMode == 1)
                    ? (x + yTieBreak * y)
                    : (x + sv.w + yTieBreak * y);

                if (x < localBestX) localBestX = x;

                if (!best.found || cost < best.cost) {
                    if (best.found && std::fabs(best.row - row) * SLAB_PITCH > sv.h * 0.4) {
                        secondBestCost = std::min(secondBestCost, best.cost);
                    }
                    best.found = true;
                    best.varIdx = vi;
                    best.x = x;
                    best.row = row;
                    best.cost = cost;
                } else if (std::fabs(best.row - row) * SLAB_PITCH > sv.h * 0.4) {
                    secondBestCost = std::min(secondBestCost, cost);
                }
                if (x <= EDGE_PAD + 1e-6 && costMode == 1) break;
            }
        }
        if (best.found) {
            best.regret = (secondBestCost < 1e17) ? (secondBestCost - best.cost) : (double)L;
        }
        return best;
    }
};

} // namespace hfpr
