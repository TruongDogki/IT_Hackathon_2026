#pragma once

#include "geometry.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace flab {

struct V3State {
    std::vector<PlacedItem> placed;
    std::vector<ItemRef> missing;
};

struct SlabSpan {
    double lo = 0.0;
    double hi = 0.0;
    uint64_t itemUid = 0;
};

struct SlabGrid {
    int rows = 0;
    int L = 0;
    std::vector<std::vector<SlabSpan>> grid;
    std::vector<double> widths;
    std::unordered_map<uint64_t, std::vector<double>> starts;

    SlabGrid() = default;
    SlabGrid(int r, int len) : rows(r), L(len), grid(r), widths(r, 0.0) {}

    void add(Problem& prob, Stats& stats, const PlacedItem& a) {
        PieceType& t = prob.types[a.typeIdx];
        Variant& v = t.views[a.varIdx];
        const auto& bands = ensureShape(t, v, stats).bands;
        for (size_t j = 0; j < bands.size(); ++j) {
            int r = a.row + static_cast<int>(j);
            if (r < 0 || r >= rows) continue;
            auto& line = grid[r];
            const auto& band = bands[j];
            for (size_t z = 0; z + 1 < band.size(); z += 2) {
                double lo = band[z] + a.x;
                double hi = band[z + 1] + a.x;
                size_t pos = line.size();
                while (pos > 0 && line[pos - 1].lo > lo) --pos;
                line.insert(line.begin() + static_cast<std::ptrdiff_t>(pos), {lo, hi, a.uid});
            }
        }
    }

    void recomputeWidths() {
        for (int r = 0; r < rows; ++r) {
            double free = 0.0, x = -GAP;
            for (const auto& sp : grid[r]) {
                free = std::max(free, sp.lo - x - 2.0 * GAP);
                x = sp.hi;
            }
            widths[r] = std::max(free, static_cast<double>(L) - x - GAP);
        }
    }
};

struct ProbeShape {
    uint64_t cacheKey = 0;
    double w = 0.0;
    double h = 0.0;
    int varIdx = 0; // meaningful for single variants
    const Slices* slices = nullptr;
};

struct ProbeHit {
    int shapeIdx = -1;
    int varIdx = -1;
    double x = 0.0;
    double y = 0.0;
    int row = 0;
    double cost = 0.0;
    double regret = 0.0;
    std::vector<Choice> choices;
};

class V3Solver {
public:
    using RememberFn = std::function<void(int, const V3State&)>;

    int rows = 0;

    V3Solver(Problem& prob, Stats& stats, const Clock& clock, uint32_t seed, bool plusMode, bool fixedMode, RememberFn rememberCb = nullptr)
        : prob_(prob), stats_(stats), clock_(clock), rng_(seed), plus_(plusMode), fixed_(fixedMode), rememberCb_(std::move(rememberCb)) {
        rows = static_cast<int>(std::ceil(prob_.W / PITCH)) + 3;
        stats_.hasV3 = true;
        stats_.beam = 0;
        stats_.pairs = 0;
        stats_.pairUses = 0;
        stats_.uphill = 0;
        stats_.compacted = 0;
        stats_.missing.clear();
        stats_.restarts = 0;
        stats_.arms.push_back({"Vật cản", 0, 0.0});

        major_.assign(prob_.types.size(), false);
        std::vector<int> order(prob_.types.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return prob_.types[a].quantity * prob_.types[a].area > prob_.types[b].quantity * prob_.types[b].area;
        });
        double covered = 0.0;
        for (int idx : order) {
            const auto& t = prob_.types[idx];
            if (covered < 0.92 * prob_.setArea || std::max(t.views[0].w, t.views[0].h) > 0.65 * prob_.W) {
                major_[idx] = true;
            }
            covered += t.quantity * t.area;
        }
    }

    uint64_t allocUid() { return ++nextUid_; }
    bool isMajor(int typeIdx) const { return major_[typeIdx]; }

    const Slices& shape(int typeIdx, int varIdx) {
        PieceType& t = prob_.types[typeIdx];
        return ensureShape(t, t.views[varIdx], stats_);
    }

    std::vector<int> angles(int typeIdx, bool fine) const {
        const PieceType& t = prob_.types[typeIdx];
        int end = (!fine || t.isCircle) ? t.baseEnd : t.fineEnd;
        std::vector<int> res(end);
        for (int i = 0; i < end; ++i) res[i] = i;
        return res;
    }

    const std::vector<int>& diagonal(int typeIdx) const {
        return prob_.types[typeIdx].diagIndices;
    }

    SlabGrid buildIndex(const std::vector<PlacedItem>& placed) {
        SlabGrid g(rows, prob_.L);
        for (const auto& a : placed) g.add(prob_, stats_, a);
        g.recomputeWidths();
        return g;
    }

    std::optional<ProbeHit> probeShapes(SlabGrid& idx, const std::vector<ProbeShape>& shapes, int stride, double cap, double untilMs, int typeIdxForItem) {
        (void)typeIdxForItem;
        bool hasBest = false, hasSecond = false;
        ProbeHit best, second;
        std::vector<Choice> choices(shapes.size());

        for (size_t slot = 0; slot < shapes.size(); ++slot) {
            const ProbeShape& sh = shapes[slot];
            if (sh.h > prob_.W || sh.w > cap) continue;
            const auto& bands = sh.slices->bands;
            const auto& order = sh.slices->order;
            auto& starts = idx.starts[sh.cacheKey];
            if (static_cast<int>(starts.size()) != rows) starts.assign(rows, 0.0);

            int first = order[0];
            double probeWidth = bands[first][1] - bands[first][0];
            Choice local;
            int ordLen = static_cast<int>(order.size());

            for (int row = 0; row * PITCH + sh.h <= prob_.W; row += stride) {
                if ((row % 32) == 0 && clock_.expiredAt(untilMs)) return std::nullopt;
                if (idx.widths[row + first] < probeWidth - 1e-8) continue;
                double x = starts[row];
                int j = 0;
                double bound = std::min(cap - sh.w, local.valid ? local.x : INF);
                while (x <= bound && j < ordLen) {
                    int r = order[j];
                    const auto& band = bands[r];
                    const auto& line = idx.grid[row + r];
                    double jump = x;
                    for (size_t z = 0; z + 1 < band.size(); z += 2) {
                        double left = band[z], right = band[z + 1];
                        size_t lo = 0, hi = line.size();
                        while (lo < hi) {
                            size_t mid = (lo + hi) >> 1;
                            if (line[mid].hi + GAP <= x + left + 1e-8) lo = mid + 1;
                            else hi = mid;
                        }
                        if (lo < line.size() && line[lo].lo < x + right + GAP - 1e-8) {
                            jump = std::max(jump, line[lo].hi + GAP - left);
                        }
                    }
                    if (jump > x + 1e-9) {
                        x = jump;
                        j = 0;
                    } else {
                        ++j;
                    }
                }
                starts[row] = x;
                if (j == ordLen && x <= bound) {
                    double cost = x + sh.w;
                    ProbeHit cand;
                    cand.shapeIdx = static_cast<int>(slot);
                    cand.varIdx = sh.varIdx;
                    cand.x = x;
                    cand.y = row * PITCH;
                    cand.row = row;
                    cand.cost = cost;
                    if (!hasBest || cost < best.cost) {
                        if (hasBest && std::abs(best.row - row) * PITCH > sh.h * 0.5) {
                            second = best;
                            hasSecond = true;
                        }
                        best = cand;
                        hasBest = true;
                    } else if (std::abs(row - best.row) * PITCH > sh.h * 0.5 && (!hasSecond || cost < second.cost)) {
                        second = cand;
                        hasSecond = true;
                    }
                    local = {true, cost, x, row * PITCH};
                    if (x == 0.0) break;
                }
            }
            choices[slot] = local;
        }
        if (!hasBest) return std::nullopt;
        best.regret = hasSecond ? (second.cost - best.cost) : static_cast<double>(prob_.L);
        best.choices = std::move(choices);
        return best;
    }

    std::optional<PlacedItem> probe(SlabGrid& idx, const ItemRef& item, int stride, bool fine = false, double cap = -1.0, double untilMs = -1.0, const std::vector<int>* customViews = nullptr) {
        if (cap < 0.0) cap = static_cast<double>(prob_.L);
        if (untilMs < 0.0) untilMs = clock_.budgetMs;
        std::vector<int> defaultViews;
        const std::vector<int>& vlist = customViews ? *customViews : (defaultViews = angles(item.typeIdx, fine), defaultViews);

        PieceType& t = prob_.types[item.typeIdx];
        std::vector<ProbeShape> shapes;
        shapes.reserve(vlist.size());
        for (int vi : vlist) {
            Variant& v = t.views[vi];
            const Slices& sl = ensureShape(t, v, stats_);
            uint64_t key = (static_cast<uint64_t>(item.typeIdx) << 16) | static_cast<uint64_t>(vi);
            shapes.push_back({key, v.w, v.h, vi, &sl});
        }
        auto hit = probeShapes(idx, shapes, stride, cap, untilMs, item.typeIdx);
        if (!hit) return std::nullopt;
        PlacedItem pi;
        pi.uid = allocUid();
        pi.typeIdx = item.typeIdx;
        pi.copy = item.copy;
        pi.varIdx = hit->varIdx;
        pi.x = hit->x;
        pi.y = hit->y;
        pi.row = hit->row;
        pi.hasRow = true;
        pi.hole = true;
        pi.regret = hit->regret;
        pi.choices = std::move(hit->choices);
        return pi;
    }

    std::optional<V3State> fill(const V3State& state, int stride, bool fine) {
        std::vector<PlacedItem> placed = state.placed;
        for (auto& p : placed) if (p.uid == 0) p.uid = allocUid();
        SlabGrid idx = buildIndex(placed);
        std::vector<ItemRef> missing;
        std::vector<ItemRef> todo = state.missing;
        std::stable_sort(todo.begin(), todo.end(), [&](const ItemRef& a, const ItemRef& b) {
            return prob_.types[a.typeIdx].area > prob_.types[b.typeIdx].area;
        });
        std::vector<bool> failed(prob_.types.size(), false);

        while (!todo.empty()) {
            if (clock_.expired()) return std::nullopt;
            std::optional<PlacedItem> win;
            size_t winAt = 0;
            std::vector<bool> tried(prob_.types.size(), false);
            int triedCount = 0;
            for (size_t j = 0; j < todo.size(); ++j) {
                const ItemRef& item = todo[j];
                if (failed[item.typeIdx] || tried[item.typeIdx]) continue;
                tried[item.typeIdx] = true;
                triedCount++;
                auto cand = probe(idx, item, stride, fine);
                if (!cand) {
                    failed[item.typeIdx] = true;
                } else if (!win || cand->regret > win->regret) {
                    win = std::move(cand);
                    winAt = j;
                }
                if (triedCount >= (todo.size() <= 6 ? 3 : 1)) break;
            }
            if (!win) {
                if (triedCount == 0) {
                    missing.insert(missing.end(), todo.begin(), todo.end());
                    break;
                }
                continue;
            }
            todo.erase(todo.begin() + static_cast<std::ptrdiff_t>(winAt));
            idx.add(prob_, stats_, *win);
            placed.push_back(std::move(*win));
            stats_.insertions++;
        }
        return V3State{std::move(placed), std::move(missing)};
    }

    std::optional<std::vector<PlacedItem>> search(int k, int iteration, const std::vector<PlacedItem>* previous = nullptr, bool angled = false) {
        tilt_ = plus_ && angled;
        if (tilt_) tiltedTrials_++;
        if (target_ != k) {
            memory_.clear();
            target_ = k;
        }
        bool resume = !tilt_ && !memory_.empty() && (iteration % 3 == 0);
        std::optional<V3State> stateOpt;
        if (previous) {
            V3State s;
            s.placed = *previous;
            for (const auto& t : prob_.types) {
                for (int i = 0; i < t.quantity; ++i) {
                    s.missing.push_back({t.typeIdx, (k - 1) * t.quantity + i, {}});
                }
            }
            stateOpt = std::move(s);
        } else if (resume) {
            size_t pick = static_cast<size_t>(std::floor(rng_.next() * memory_.size()));
            stateOpt = compact(memory_[pick]);
        } else {
            stateOpt = build(k, iteration);
        }
        if (!stateOpt || clock_.expired()) return std::nullopt;
        stats_.restarts++;
        auto filled = fill(*stateOpt, (tilt_ || resume) ? 1 : 3, false);
        if (!filled || clock_.expired()) return std::nullopt;
        V3State state = std::move(*filled);
        if (!state.missing.empty()) {
            V3State snapshot = state;
            updateMissingStats(state);
            if (!tilt_ && energy(state) < 0.65 && state.missing.size() <= 24) {
                state = repair(state);
            }
            if (!state.missing.empty()) {
                if (rememberCb_) rememberCb_(k, state);
                memory_.push_back(std::move(snapshot));
                if (energy(state) != energy(memory_.back()) || state.placed.size() != memory_.back().placed.size() || state.missing.size() != memory_.back().missing.size()) {
                    memory_.push_back(state);
                }
                std::stable_sort(memory_.begin(), memory_.end(), [&](const V3State& a, const V3State& b) {
                    return energy(a) < energy(b);
                });
                if (memory_.size() > 3) memory_.resize(3);
                return std::nullopt;
            }
        }
        stats_.missing.clear();
        return state.placed;
    }

private:
    struct PairShape {
        int va = 0, vb = 0;
        double dx = 0.0;
        int dy = 0;
        double w = 0.0, h = 0.0, loss = 0.0;
        int offRowA = 0, offRowB = 0;
        double offXA = 0.0, offXB = 0.0;
        std::vector<double> left;
        std::vector<double> right;
    };

    struct ShapeOption {
        bool isPair = false;
        int varIdx = 0;
        const PairShape* pair = nullptr;
        double w = 0.0, h = 0.0;
        const std::vector<double>* left = nullptr;
        const std::vector<double>* right = nullptr;
    };

    Problem& prob_;
    Stats& stats_;
    const Clock& clock_;
    RNG rng_;
    bool plus_;
    bool fixed_;
    RememberFn rememberCb_;

    bool tilt_ = false;
    int tiltedTrials_ = 0;
    int target_ = 0;
    uint64_t nextUid_ = 0;
    std::vector<bool> major_;
    std::vector<V3State> memory_;
    std::unordered_map<uint64_t, std::vector<PairShape>> pairCache_;

    const std::vector<PairShape>& pairVariants(int typeA, int typeB) {
        uint64_t key = (static_cast<uint64_t>(typeA) << 20) | (static_cast<uint64_t>(typeB) << 1) | (tilt_ ? 1ULL : 0ULL);
        auto it = pairCache_.find(key);
        if (it != pairCache_.end()) return it->second;

        PieceType& a = prob_.types[typeA];
        PieceType& b = prob_.types[typeB];
        std::vector<int> baseA, baseB;
        const std::vector<int>& listA = tilt_ ? a.diagIndices : (baseA.resize(a.baseEnd), std::iota(baseA.begin(), baseA.end(), 0), baseA);
        const std::vector<int>& listB = tilt_ ? b.diagIndices : (baseB.resize(b.baseEnd), std::iota(baseB.begin(), baseB.end(), 0), baseB);

        std::vector<PairShape> candidates;
        for (int vaIdx : listA) {
            for (int vbIdx : listB) {
                if (clock_.expired()) break;
                Variant& va = a.views[vaIdx];
                Variant& vb = b.views[vbIdx];
                if (va.h > prob_.W || vb.h > prob_.W || va.w > prob_.L || vb.w > prob_.L) continue;
                const Slices& A = ensureShape(a, va, stats_);
                const Slices& B = ensureShape(b, vb, stats_);
                bool hasBest = false;
                PairShape best;
                int range = static_cast<int>(std::floor(std::min(va.h, vb.h) / PITCH * 0.65));
                int stride = std::max(1, range / 14);
                for (int dy = -range; dy <= range; dy += stride) {
                    double dx = 0.0;
                    int iStart = std::max(0, dy);
                    int iEnd = std::min(static_cast<int>(A.left.size()), static_cast<int>(B.left.size()) + dy);
                    for (int i = iStart; i < iEnd; ++i) {
                        dx = std::max(dx, A.right[i] + GAP - B.left[i - dy]);
                    }
                    double h = std::max(va.h, vb.h + dy * PITCH) - std::min(0.0, dy * PITCH);
                    double w = std::max(va.w, dx + vb.w);
                    if (h > prob_.W || w > prob_.L) continue;
                    double loss = w * h;
                    if (!hasBest || loss < best.loss) {
                        hasBest = true;
                        best.va = vaIdx;
                        best.vb = vbIdx;
                        best.dx = dx;
                        best.dy = dy;
                        best.w = w;
                        best.h = h;
                        best.loss = loss;
                    }
                }
                if (hasBest) candidates.push_back(std::move(best));
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(), [](const PairShape& x, const PairShape& y) {
            return x.loss < y.loss;
        });
        if (candidates.size() > 6) candidates.resize(6);
        for (auto& p : candidates) {
            p.offXA = 0.0;
            p.offRowA = std::max(0, -p.dy);
            p.offXB = p.dx;
            p.offRowB = std::max(0, p.dy);
            const Slices& sa = ensureShape(a, a.views[p.va], stats_);
            const Slices& sb = ensureShape(b, b.views[p.vb], stats_);
            size_t sz = std::max(p.offRowA + sa.left.size(), p.offRowB + sb.left.size());
            p.left.assign(sz, INF);
            p.right.assign(sz, -INF);
            for (size_t j = 0; j < sa.left.size(); ++j) {
                p.left[p.offRowA + j] = std::min(p.left[p.offRowA + j], p.offXA + sa.left[j]);
                p.right[p.offRowA + j] = std::max(p.right[p.offRowA + j], p.offXA + sa.right[j]);
            }
            for (size_t j = 0; j < sb.left.size(); ++j) {
                p.left[p.offRowB + j] = std::min(p.left[p.offRowB + j], p.offXB + sb.left[j]);
                p.right[p.offRowB + j] = std::max(p.right[p.offRowB + j], p.offXB + sb.right[j]);
            }
        }
        stats_.pairs += static_cast<int>(candidates.size());
        auto [insIt, _] = pairCache_.emplace(key, std::move(candidates));
        return insIt->second;
    }

    struct Move {
        ShapeOption opt;
        double x = 0.0;
        int row = 0;
        double cost = 0.0;
        double rise = 0.0;
    };

    std::vector<Move> options(const std::vector<double>& edge, const ItemRef& item, const ItemRef* mate, int stride, double weight) {
        std::vector<ShapeOption> shapes;
        if (mate) {
            const auto& pv = pairVariants(item.typeIdx, mate->typeIdx);
            shapes.reserve(pv.size());
            for (const auto& p : pv) {
                shapes.push_back({true, 0, &p, p.w, p.h, &p.left, &p.right});
            }
        } else {
            PieceType& t = prob_.types[item.typeIdx];
            for (int vi = 0; vi < t.baseEnd; ++vi) {
                Variant& v = t.views[vi];
                if (v.w <= prob_.L && v.h <= prob_.W) {
                    const Slices& sl = ensureShape(t, v, stats_);
                    shapes.push_back({false, vi, nullptr, v.w, v.h, &sl.left, &sl.right});
                }
            }
        }

        std::vector<Move> result;
        for (const auto& p : shapes) {
            const auto& left = *p.left;
            const auto& right = *p.right;
            int plen = static_cast<int>(left.size());
            struct Cand { double x; int row; double rough; };
            std::vector<Cand> candidates;
            for (int row = 0; row * PITCH + p.h <= prob_.W; row += stride) {
                double x = 0.0, sum = 0.0;
                for (int j = 0; j < plen; ++j) {
                    double e = edge[row + j];
                    x = std::max(x, e + GAP - left[j]);
                    sum += e;
                }
                if (x + p.w > prob_.L) continue;
                double rough = x + p.w + weight * (x - sum / plen);
                if (!candidates.empty() && row - candidates.back().row < std::max(2, plen / 4)) {
                    if (rough < candidates.back().rough) candidates.back() = {x, row, rough};
                } else {
                    candidates.push_back({x, row, rough});
                }
            }
            std::stable_sort(candidates.begin(), candidates.end(), [](const Cand& a, const Cand& b) {
                return a.rough < b.rough;
            });
            size_t lim = std::min<size_t>(3, candidates.size());
            for (size_t ci = 0; ci < lim; ++ci) {
                double x = candidates[ci].x;
                int row = candidates[ci].row;
                double rough = candidates[ci].rough;
                double waste = 0.0, rise = 0.0;
                int contact = 0, fragments = 0;
                bool prev = false;
                for (int j = 0; j < plen; ++j) {
                    double e = edge[row + j], space = x + left[j] - e - GAP;
                    if (space < 3.0) contact++;
                    if (space > 3.0 && !prev) fragments++;
                    prev = space > 3.0;
                    waste += std::max(0.0, space) * (space < 20.0 ? 1.5 : 1.0);
                    rise += x + right[j] - e;
                }
                double bottom = row ? std::abs(x + right[0] - edge[row - 1]) : 0.0;
                double top = (row + plen < rows) ? std::abs(x + right.back() - edge[row + plen]) : 0.0;
                double cost = rough + (waste * 1.2 - contact * 14.0) / plen + 0.07 * (bottom + top) + 4.0 * fragments;
                result.push_back({p, x, row, cost, rise});
            }
        }
        std::stable_sort(result.begin(), result.end(), [](const Move& a, const Move& b) {
            return a.cost < b.cost;
        });
        return result;
    }

    std::optional<V3State> build(int k, int iteration) {
        struct Group {
            ItemRef item;
            std::optional<ItemRef> mate;
            double rank = 0.0;
        };
        std::vector<Group> groups;
        std::vector<ItemRef> small;
        std::vector<int> sorted(prob_.types.size());
        for (size_t i = 0; i < sorted.size(); ++i) sorted[i] = static_cast<int>(i);
        std::stable_sort(sorted.begin(), sorted.end(), [&](int a, int b) {
            return prob_.types[a].area > prob_.types[b].area;
        });

        bool pairRound = tilt_ || (iteration % 3 != 0);
        static const double weights[4] = {0.45, 1.25, 0.75, 2.0};
        double weight = tilt_ ? 2.0 : weights[iteration % 4];
        int stride = tilt_ ? 1 : ((iteration % 2) ? 2 : 1);

        for (int tidx : sorted) {
            const auto& t = prob_.types[tidx];
            double w = t.views[0].w, h = t.views[0].h;
            bool heavy = major_[tidx] && (!tilt_ || std::max(w, h) < 8.0 * std::min(w, h));
            int count = k * t.quantity;
            for (int i = 0; i < count; ++i) {
                ItemRef item{tidx, i, {}};
                if (!heavy) {
                    small.push_back(item);
                    continue;
                }
                std::optional<ItemRef> mate;
                if (pairRound && i + 1 < count && !t.isCircle) {
                    mate = ItemRef{tidx, ++i, {}};
                }
                double rank = t.area * (1.0 + rng_.next() * static_cast<double>(iteration % 4) * 0.18);
                groups.push_back({item, mate, rank});
            }
        }
        std::stable_sort(groups.begin(), groups.end(), [&](const Group& a, const Group& b) {
            if (tilt_) return prob_.types[a.item.typeIdx].area < prob_.types[b.item.typeIdx].area;
            return a.rank > b.rank;
        });

        if (tilt_ && (tiltedTrials_ % 2 == 0)) {
            std::vector<bool> used(groups.size(), false);
            size_t limY = std::min<size_t>(5, sorted.size());
            for (size_t gi = 0; gi < groups.size(); ++gi) {
                auto& a = groups[gi];
                if (!a.mate || used[gi] || clock_.expired()) continue;
                int x = a.item.typeIdx;
                size_t winIdx = groups.size();
                double gain = 0.0;
                for (size_t yi = 0; yi < limY; ++yi) {
                    int y = sorted[yi];
                    if (x == y || clock_.expired()) continue;
                    size_t bi = groups.size();
                    for (size_t k2 = 0; k2 < groups.size(); ++k2) {
                        if (groups[k2].item.typeIdx == y && groups[k2].mate && !used[k2]) {
                            bi = k2;
                            break;
                        }
                    }
                    if (bi == groups.size()) continue;
                    auto boxLoss = [&](int u, int v) -> double {
                        const auto& pv = pairVariants(u, v);
                        return pv.empty() ? INF : pv[0].loss;
                    };
                    double delta = boxLoss(x, x) + boxLoss(y, y) - boxLoss(x, y) - boxLoss(y, x);
                    if (delta > gain) {
                        winIdx = bi;
                        gain = delta;
                    }
                }
                if (winIdx < groups.size()) {
                    std::swap(a.mate, groups[winIdx].mate);
                    used[gi] = true;
                    used[winIdx] = true;
                }
            }
        } else if (!tilt_ && (iteration % 4 == 3)) {
            for (size_t i = 0; i + 1 < groups.size(); i += 2) {
                if (groups[i].mate && groups[i + 1].mate && groups[i].item.typeIdx != groups[i + 1].item.typeIdx) {
                    std::swap(groups[i].mate, groups[i + 1].mate);
                }
            }
        }

        struct BeamNode {
            std::vector<double> edge;
            std::vector<PlacedItem> placed;
            std::vector<ItemRef> missing;
            double loss = 0.0;
            double area = 0.0;
            double end = 0.0;
        };
        std::vector<BeamNode> beam;
        beam.push_back({std::vector<double>(rows, -GAP), {}, {}, 0.0, 0.0, 0.0});

        for (size_t i = 0; i < groups.size(); ++i) {
            if (clock_.expired()) return std::nullopt;
            const auto& grp = groups[i];
            int width = (i < 18 || i % 16 == 0) ? 4 : 1;
            std::vector<BeamNode> next;
            for (const auto& parent : beam) {
                auto moves = options(parent.edge, grp.item, grp.mate ? &(*grp.mate) : nullptr, stride, weight);
                std::set<std::pair<int, int>> signatures;
                for (const auto& mv : moves) {
                    std::pair<int, int> sig{mv.row / 12, static_cast<int>(std::llround(mv.opt.w / 10.0))};
                    if (signatures.count(sig)) continue;
                    signatures.insert(sig);

                    BeamNode node;
                    node.edge = parent.edge;
                    const auto& right = *mv.opt.right;
                    for (size_t j = 0; j < right.size(); ++j) {
                        node.edge[mv.row + j] = mv.x + right[j];
                    }
                    node.placed = parent.placed;
                    node.missing = parent.missing;
                    if (grp.mate) {
                        stats_.pairUses++;
                        const PairShape* ps = mv.opt.pair;
                        PlacedItem p1;
                        p1.uid = allocUid();
                        p1.typeIdx = grp.item.typeIdx;
                        p1.copy = grp.item.copy;
                        p1.varIdx = ps->va;
                        p1.x = mv.x + ps->offXA;
                        p1.row = mv.row + ps->offRowA;
                        p1.y = p1.row * PITCH;
                        p1.hasRow = true;
                        p1.pair = static_cast<int>(i) + 1;
                        node.placed.push_back(std::move(p1));

                        PlacedItem p2;
                        p2.uid = allocUid();
                        p2.typeIdx = grp.mate->typeIdx;
                        p2.copy = grp.mate->copy;
                        p2.varIdx = ps->vb;
                        p2.x = mv.x + ps->offXB;
                        p2.row = mv.row + ps->offRowB;
                        p2.y = p2.row * PITCH;
                        p2.hasRow = true;
                        p2.pair = static_cast<int>(i) + 1;
                        node.placed.push_back(std::move(p2));
                    } else {
                        PlacedItem p1;
                        p1.uid = allocUid();
                        p1.typeIdx = grp.item.typeIdx;
                        p1.copy = grp.item.copy;
                        p1.varIdx = mv.opt.varIdx;
                        p1.x = mv.x;
                        p1.row = mv.row;
                        p1.y = mv.row * PITCH;
                        p1.hasRow = true;
                        node.placed.push_back(std::move(p1));
                    }
                    node.end = std::max(parent.end, mv.x + mv.opt.w);
                    node.area = parent.area + mv.rise * PITCH;
                    node.loss = node.area / prob_.W + node.end * 0.2 + mv.cost * 0.045 +
                                static_cast<double>(parent.missing.size()) * prob_.L;
                    next.push_back(std::move(node));
                    stats_.beam++;
                    if (static_cast<int>(signatures.size()) >= std::min(3, width)) break;
                }
                if (moves.empty()) {
                    BeamNode node = parent;
                    node.missing.push_back(grp.item);
                    if (grp.mate) node.missing.push_back(*grp.mate);
                    node.loss += prob_.L;
                    next.push_back(std::move(node));
                }
            }
            std::stable_sort(next.begin(), next.end(), [](const BeamNode& a, const BeamNode& b) {
                return a.loss < b.loss;
            });
            if (static_cast<int>(next.size()) > width) next.resize(width);
            beam = std::move(next);
        }
        V3State res;
        res.placed = std::move(beam[0].placed);
        res.missing = std::move(beam[0].missing);
        res.missing.insert(res.missing.end(), small.begin(), small.end());
        return res;
    }

    double energy(const V3State& w) const {
        double mArea = 0.0;
        for (const auto& i : w.missing) mArea += prob_.types[i.typeIdx].area;
        return 0.65 * mArea / prob_.setArea + 0.35 * static_cast<double>(w.missing.size()) / prob_.totalQty;
    }

    V3State compact(const V3State& state) {
        std::vector<PlacedItem> placed = state.placed;
        std::vector<uint64_t> tailUids;
        {
            std::vector<const PlacedItem*> sorted;
            sorted.reserve(placed.size());
            for (const auto& a : placed) sorted.push_back(&a);
            std::stable_sort(sorted.begin(), sorted.end(), [&](const PlacedItem* a, const PlacedItem* b) {
                double ar = a->x + prob_.types[a->typeIdx].views[a->varIdx].w;
                double br = b->x + prob_.types[b->typeIdx].views[b->varIdx].w;
                return ar > br;
            });
            for (size_t i = 0; i < sorted.size() && i < 4; ++i) tailUids.push_back(sorted[i]->uid);
        }
        for (uint64_t uid : tailUids) {
            if (clock_.expired()) break;
            auto it = std::find_if(placed.begin(), placed.end(), [&](const PlacedItem& p) { return p.uid == uid; });
            if (it == placed.end()) continue;
            PlacedItem orig = *it;
            std::vector<PlacedItem> rest;
            rest.reserve(placed.size() - 1);
            for (const auto& p : placed) if (p.uid != uid) rest.push_back(p);
            SlabGrid g = buildIndex(rest);
            double cap = orig.x + prob_.types[orig.typeIdx].views[orig.varIdx].w - 0.01;
            auto b = probe(g, ItemRef{orig.typeIdx, orig.copy, {}}, 2, true, cap);
            if (b) {
                placed = std::move(rest);
                placed.push_back(std::move(*b));
                stats_.compacted++;
            }
        }
        return V3State{std::move(placed), state.missing};
    }

    V3State repair(const V3State& state) {
        V3State work = state, champ = state;
        double champE = energy(champ);
        for (int i = 0; i < 12 && !work.missing.empty() && !work.placed.empty() && !clock_.expired(); ++i) {
            int kind = 0;
            if (fixed_) {
                kind = i % 4;
            } else {
                auto ucb = [&](const ArmStat& a) {
                    return a.count > 0
                        ? a.reward / a.count + std::sqrt(2.0 * std::log(static_cast<double>(stats_.rounds + 1)) / a.count)
                        : INF;
                };
                double bestUcb = -1.0;
                for (int k = 0; k < static_cast<int>(stats_.arms.size()); ++k) {
                    double u = ucb(stats_.arms[k]);
                    if (u >= bestUcb) {
                        bestUcb = u;
                        kind = k;
                    }
                }
            }
            const Variant& focus = prob_.types[work.missing[0].typeIdx].views[0];
            const PlacedItem& pivot = work.placed[static_cast<size_t>(std::floor(rng_.next() * work.placed.size()))];
            double tx = std::max(0.0, prob_.L - focus.w - rng_.next() * prob_.L * 0.35);
            double ty = rng_.next() * std::max(0.0, prob_.W - focus.h);

            struct Ranked { size_t idx; double key; };
            std::vector<Ranked> ranked;
            ranked.reserve(work.placed.size());
            for (size_t idx = 0; idx < work.placed.size(); ++idx) {
                const PlacedItem& a = work.placed[idx];
                const PieceType& t = prob_.types[a.typeIdx];
                const Variant& v = t.views[a.varIdx];
                double dx = std::max({0.0, tx - a.x - v.w, a.x - tx - focus.w});
                double dy = std::max({0.0, ty - a.y - v.h, a.y - ty - focus.h});
                double key = 0.0;
                if (kind == 0) key = prob_.L - a.x - v.w + rng_.next() * 120.0;
                else if (kind == 1) key = std::hypot(a.x - pivot.x, a.y - pivot.y);
                else if (kind == 2) key = t.area * (0.1 + rng_.next());
                else key = std::hypot(dx, dy) + rng_.next();
                ranked.push_back({idx, key});
            }
            std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
                return a.key < b.key;
            });
            int remN = (i < 6) ? (3 + static_cast<int>(std::floor(5.0 * rng_.next())))
                               : (8 + static_cast<int>(std::floor(8.0 * rng_.next())));
            remN = std::min<int>(remN, static_cast<int>(ranked.size()));
            std::vector<bool> rem(work.placed.size(), false);
            for (int r = 0; r < remN; ++r) rem[ranked[r].idx] = true;

            V3State nextInput;
            nextInput.missing = work.missing;
            for (size_t idx = 0; idx < work.placed.size(); ++idx) {
                if (rem[idx]) nextInput.missing.push_back({work.placed[idx].typeIdx, work.placed[idx].copy, {}});
                else nextInput.placed.push_back(work.placed[idx]);
            }
            auto trialOpt = fill(nextInput, (i % 2) ? 2 : 1, true);
            if (!trialOpt || clock_.expired()) break;
            double oldE = energy(work), nextE = energy(*trialOpt);
            double temp = 0.15 * std::pow(0.02, static_cast<double>(i) / 11.0);
            stats_.arms[kind].count++;
            stats_.rounds++;
            stats_.arms[kind].reward += std::max(0.0, 1.0 - nextE / oldE);
            if (nextE <= oldE || rng_.next() < std::exp((oldE - nextE) / temp)) {
                if (nextE > oldE) stats_.uphill++;
                stats_.accepted++;
                work = std::move(*trialOpt);
                if (nextE < champE) {
                    champE = nextE;
                    champ = work;
                }
            }
        }
        return champ;
    }

    void updateMissingStats(const V3State& st) {
        stats_.missing.clear();
        std::vector<int> cnt(prob_.types.size(), 0);
        for (const auto& m : st.missing) cnt[m.typeIdx]++;
        for (size_t i = 0; i < prob_.types.size(); ++i) {
            if (cnt[i] > 0) stats_.missing.emplace_back(prob_.types[i].id, cnt[i]);
        }
    }
};

} // namespace flab
