#pragma once

#include "v4.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <unordered_set>

namespace flab {

struct PlusResult {
    int n = 0;
    std::vector<PlacedItem> placed;
};

class PlusSolver {
public:
    PlusSolver(Problem& prob, V3Solver& v3, V4Solver& v4, Stats& stats, const Clock& clock)
        : prob_(prob), v3_(v3), v4_(v4), stats_(stats), clock_(clock) {
        stats_.plus = PlusStats{};
        stats_.plus.enabled = true;
    }

    struct LiveState {
        std::vector<PlacedItem> placed;
        SlabGrid grid;
        std::vector<int> counts;

        void remove(Problem& prob, V3Solver& v3, Stats& stats, const std::vector<size_t>& itemIndices) {
            if (itemIndices.empty()) return;
            std::unordered_set<uint64_t> gone;
            std::set<int> touch;
            std::unordered_set<int> groups;
            for (size_t idx : itemIndices) {
                const PlacedItem& a = placed[idx];
                if (!gone.insert(a.uid).second) continue;
                if (a.pair) groups.insert(a.pair);
                counts[a.typeIdx]--;
                int h = static_cast<int>(v3.shape(a.typeIdx, a.varIdx).bands.size());
                for (int r = a.row; r < a.row + h; ++r) {
                    if (r >= 0 && r < grid.rows) touch.insert(r);
                }
            }
            grid.starts.clear();
            for (int r : touch) {
                auto& line = grid.grid[r];
                double end = -GAP, free = 0.0;
                size_t k = 0;
                for (const auto& sp : line) {
                    if (!gone.count(sp.itemUid)) {
                        line[k++] = sp;
                        free = std::max(free, sp.lo - end - 2.0 * GAP);
                        end = std::max(end, sp.hi);
                    }
                }
                line.resize(k);
                grid.widths[r] = std::max(free, static_cast<double>(prob.L) - end - GAP);
            }
            size_t k = 0;
            for (auto& p : placed) {
                if (!gone.count(p.uid)) {
                    if (groups.count(p.pair)) p.pair = 0;
                    if (&placed[k] != &p) placed[k] = std::move(p);
                    ++k;
                }
            }
            placed.resize(k);
            stats.plus.split += static_cast<int>(groups.size());
            stats.plus.removed += static_cast<int>(gone.size());
        }

        void put(Problem& prob, Stats& stats, PlacedItem p) {
            grid.add(prob, stats, p);
            counts[p.typeIdx]++;
            placed.push_back(std::move(p));
        }
    };

    LiveState makeLive(std::vector<PlacedItem> placed) {
        for (auto& p : placed) if (p.uid == 0) p.uid = v3_.allocUid();
        LiveState s;
        s.grid = v3_.buildIndex(placed);
        s.counts.assign(prob_.types.size(), 0);
        for (const auto& p : placed) s.counts[p.typeIdx]++;
        s.placed = std::move(placed);
        return s;
    }

    struct MemEntry {
        int k = 0;
        double energy = 0.0;
        std::vector<PlacedItem> placed;
    };

    const std::vector<MemEntry>& nearMemory() const { return memory_; }

    void remember(int k, const V3State& state) {
        if (state.missing.empty() || static_cast<int>(state.missing.size()) > prob_.totalQty * 2 || state.placed.empty()) return;
        double mArea = 0.0;
        for (const auto& a : state.missing) mArea += prob_.types[a.typeIdx].area;
        double e = 0.65 * mArea / prob_.setArea + 0.35 * static_cast<double>(state.missing.size()) / prob_.totalQty;
        for (const auto& m : memory_) {
            if (m.k == k && m.energy == e && m.placed.size() == state.placed.size()) return;
        }
        memory_.push_back({k, e, state.placed});
        std::stable_sort(memory_.begin(), memory_.end(), [](const MemEntry& a, const MemEntry& b) {
            return a.energy < b.energy;
        });
        if (memory_.size() > 3) memory_.resize(3);
        stats_.plus.remembered++;
    }

    std::optional<PlusResult> build(int n, int limit, int iteration) {
        int target = std::min(limit, std::max(n + 1, static_cast<int>(std::floor(limit * 0.84))));
        int rank = (iteration == 0) ? 0 : (1 + (iteration - 1) % 3);
        auto fr = v4_.frame(target, iteration, rank);
        if (!fr) return std::nullopt;
        stats_.plus.frames++;
        auto res = balance(*fr, target, std::max(n + 1, static_cast<int>(std::floor(0.72 * limit))), clock_.budgetMs);
        if (res && res->n < target) stats_.plus.rollbackWins++;
        if (res) stats_.v4.completed++;
        return res;
    }

    std::optional<PlusResult> buildFromFrame(const V3State& fr, int target, int minTarget) {
        stats_.plus.frames++;
        auto res = balance(fr, target, minTarget, clock_.budgetMs);
        if (res && res->n < target) stats_.plus.rollbackWins++;
        if (res) stats_.v4.completed++;
        return res;
    }

    std::optional<PlusResult> expand(int n, const std::vector<PlacedItem>* incumbent) {
        memory_.erase(std::remove_if(memory_.begin(), memory_.end(), [&](const MemEntry& m) { return m.k <= n; }), memory_.end());
        std::vector<const MemEntry*> near;
        for (const auto& m : memory_) if (m.k == n + 1) near.push_back(&m);
        const MemEntry* saved = (!near.empty() && (turn_ % 3 != 1)) ? near[turn_ % near.size()] : nullptr;
        const std::vector<PlacedItem>* source = saved ? &saved->placed : incumbent;
        if (!source || source->empty()) return std::nullopt;
        for (const auto& p : *source) {
            if (!p.hasRow || std::abs(p.row * 2.0 - p.y) > 1e-12) return std::nullopt;
        }
        if (saved) stats_.plus.resumes++;
        stats_.plus.probes++;
        double untilMs = std::min(clock_.budgetMs, clock_.nowMs() + 240.0);
        LiveState s = makeLive(*source);
        int pass = turn_++;
        if ((pass % 4 != 0) || saved) {
            double frac = std::fmod(pass * 0.61803398875, 1.0);
            double y = prob_.W * frac;
            std::vector<size_t> ranked(s.placed.size());
            for (size_t i = 0; i < ranked.size(); ++i) ranked[i] = i;
            auto score = [&](const PlacedItem& p) {
                const Variant& v = prob_.types[p.typeIdx].views[p.varIdx];
                return p.x + v.w - 0.45 * std::abs(y - p.y - v.h * 0.5);
            };
            std::stable_sort(ranked.begin(), ranked.end(), [&](size_t a, size_t b) {
                return score(s.placed[a]) > score(s.placed[b]);
            });
            size_t tailCount = std::min<size_t>(ranked.size(), static_cast<size_t>(2 + (pass % 6)));
            std::unordered_set<uint64_t> tailUids;
            std::unordered_set<int> groups;
            for (size_t i = 0; i < tailCount; ++i) {
                const PlacedItem& p = s.placed[ranked[i]];
                tailUids.insert(p.uid);
                if (p.pair) groups.insert(p.pair);
            }
            std::vector<size_t> toRemove;
            for (size_t i = 0; i < s.placed.size(); ++i) {
                const PlacedItem& p = s.placed[i];
                if (tailUids.count(p.uid) || (p.pair && groups.count(p.pair))) toRemove.push_back(i);
            }
            s.remove(prob_, v3_, stats_, toRemove);
        }

        auto missing = deficits(s, n + 1);
        std::stable_sort(missing.begin(), missing.end(), [&](const ItemRef& a, const ItemRef& b) {
            return prob_.types[a.typeIdx].area > prob_.types[b.typeIdx].area;
        });

        if ((pass % 2) && missing.size() >= 2) {
            int aType = missing[0].typeIdx;
            size_t j = 1;
            while (j < missing.size() && missing[j].typeIdx == aType) ++j;
            if (j < missing.size()) {
                int bType = missing[j].typeIdx;
                auto match = v4_.repairPair(aType, bType, s.grid, untilMs);
                if (match) {
                    int pairId = 100000 + (++serial_);
                    for (auto& p : *match) {
                        p.pair = pairId;
                        p.choices.clear();
                        s.put(prob_, stats_, std::move(p));
                    }
                    missing.erase(missing.begin() + static_cast<std::ptrdiff_t>(j));
                    missing.erase(missing.begin());
                    stats_.plus.repacked++;
                }
            }
        }
        if (pass % 3 == 2) {
            std::stable_sort(missing.begin(), missing.end(), [&](const ItemRef& a, const ItemRef& b) {
                return prob_.types[a.typeIdx].quantity * prob_.types[a.typeIdx].area >
                       prob_.types[b.typeIdx].quantity * prob_.types[b.typeIdx].area;
            });
        }
        std::vector<bool> blocked(prob_.types.size(), false);
        for (const auto& item : missing) {
            if (clock_.expiredAt(untilMs)) break;
            if (!blocked[item.typeIdx] && !insert(s, item.typeIdx, untilMs, true)) {
                blocked[item.typeIdx] = true;
            }
        }
        auto rest = deficits(s, n + 1);
        if (!rest.empty()) {
            remember(n + 1, V3State{std::move(s.placed), std::move(rest)});
            return std::nullopt;
        }
        return complete(s, n + 1);
    }

private:
    Problem& prob_;
    V3Solver& v3_;
    V4Solver& v4_;
    Stats& stats_;
    const Clock& clock_;
    std::vector<MemEntry> memory_;
    int turn_ = 0;
    int serial_ = 0;

    std::vector<ItemRef> deficits(const LiveState& state, int k) const {
        std::vector<ItemRef> need;
        for (const auto& t : prob_.types) {
            for (int i = state.counts[t.typeIdx]; i < k * t.quantity; ++i) {
                need.push_back({t.typeIdx, i, {}});
            }
        }
        return need;
    }

    std::optional<PlusResult> complete(LiveState& s, int k) {
        std::vector<int> counts(prob_.types.size(), 0);
        for (auto& p : s.placed) {
            p.copy = counts[p.typeIdx]++;
        }
        for (const auto& t : prob_.types) {
            if (counts[t.typeIdx] != k * t.quantity) return std::nullopt;
        }
        return PlusResult{k, std::move(s.placed)};
    }

    void rollback(LiveState& s, int k) {
        std::vector<size_t> removeIdx;
        for (const auto& t : prob_.types) {
            int surplus = s.counts[t.typeIdx] - k * t.quantity;
            if (surplus > 0) {
                std::vector<size_t> matching;
                for (size_t i = 0; i < s.placed.size(); ++i) {
                    if (s.placed[i].typeIdx == t.typeIdx) matching.push_back(i);
                }
                std::stable_sort(matching.begin(), matching.end(), [&](size_t a, size_t b) {
                    const PlacedItem& pa = s.placed[a];
                    const PlacedItem& pb = s.placed[b];
                    double ra = pa.x + prob_.types[pa.typeIdx].views[pa.varIdx].w;
                    double rb = pb.x + prob_.types[pb.typeIdx].views[pb.varIdx].w;
                    return rb < ra; // descending
                });
                size_t take = std::min<size_t>(matching.size(), static_cast<size_t>(surplus));
                removeIdx.insert(removeIdx.end(), matching.begin(), matching.begin() + static_cast<std::ptrdiff_t>(take));
            }
        }
        s.remove(prob_, v3_, stats_, removeIdx);
        stats_.plus.rollbacks++;
    }

    bool insert(LiveState& s, int typeIdx, double untilMs, bool extra = false) {
        if (clock_.expiredAt(untilMs)) return false;
        ItemRef item{typeIdx, s.counts[typeIdx], {}};
        auto p = v3_.probe(s.grid, item, 1, false, static_cast<double>(prob_.L), untilMs);
        if (!p && extra && !clock_.expiredAt(untilMs)) {
            const PieceType& t = prob_.types[typeIdx];
            std::vector<int> extraViews;
            for (int vi = 0; vi < t.extEnd; ++vi) extraViews.push_back(vi);
            for (size_t di = 4; di < t.diagIndices.size(); ++di) extraViews.push_back(t.diagIndices[di]);
            p = v3_.probe(s.grid, item, 1, false, static_cast<double>(prob_.L), untilMs, &extraViews);
        }
        if (!p) return false;
        p->choices.clear();
        s.put(prob_, stats_, std::move(*p));
        stats_.insertions++;
        return true;
    }

    std::optional<PlusResult> balance(const V3State& frame, int k, int minTarget, double untilMs) {
        LiveState s = makeLive(frame.placed);
        std::vector<int> order(prob_.types.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return prob_.types[a].area * prob_.types[a].quantity > prob_.types[b].area * prob_.types[b].quantity;
        });

        for (int tidx : order) {
            const PieceType& t = prob_.types[tidx];
            while (s.counts[tidx] < k * t.quantity) {
                if (insert(s, tidx, untilMs)) continue;
                if (clock_.expiredAt(untilMs)) return std::nullopt;
                remember(k, V3State{s.placed, deficits(s, k)});
                if (k <= minTarget) return std::nullopt;
                int shortfall = k - (s.counts[tidx] / t.quantity);
                k = std::max(minTarget, k - std::max(1, shortfall / 3));
                rollback(s, k);
            }
        }
        return complete(s, k);
    }
};

} // namespace flab
