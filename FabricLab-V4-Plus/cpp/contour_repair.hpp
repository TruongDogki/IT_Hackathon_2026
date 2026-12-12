#pragma once

#include "geometry.hpp"
#include <algorithm>
#include <cmath>
#include <deque>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace flab {

struct ContourResult {
    std::vector<PlacedItem> placed;
    std::vector<ItemRef> missing;
};

inline std::optional<std::vector<PlacedItem>> packShelves(const Problem& prob, int k, uint32_t seed) {
    struct PackItem {
        int typeIdx;
        int copy;
        double priority;
    };
    std::vector<PackItem> items;
    items.reserve(static_cast<size_t>(k) * prob.totalQty);
    RNG rng(seed);
    for (const auto& t : prob.types) {
        double maxW = 0.0;
        for (int vi = 0; vi < t.baseEnd; ++vi) maxW = std::max(maxW, t.views[vi].w);
        for (int i = 0; i < k * t.quantity; ++i) {
            items.push_back({t.typeIdx, i, maxW * (0.75 + rng.next() * 0.5)});
        }
    }
    std::stable_sort(items.begin(), items.end(), [](const PackItem& a, const PackItem& b) {
        return a.priority > b.priority;
    });

    struct Shelf {
        double y;
        double h;
        double x;
    };
    std::vector<Shelf> shelves;
    std::vector<PlacedItem> placed;
    placed.reserve(items.size());
    double used = 0.0;

    for (const auto& item : items) {
        const PieceType& t = prob.types[item.typeIdx];
        int bestJ = -1;
        int bestVar = -1;
        double bestScore = INF;
        int limVar = std::min(2, t.baseEnd);
        for (int vi = 0; vi < limVar; ++vi) {
            const Variant& v = t.views[vi];
            if (v.h > prob.W || v.w > prob.L) continue;
            for (int j = 0; j < static_cast<int>(shelves.size()); ++j) {
                const Shelf& sh = shelves[j];
                if (v.h <= sh.h && sh.x + v.w <= prob.L) {
                    double score = (sh.h - v.h) * prob.L + (prob.L - sh.x - v.w);
                    if (bestJ < 0 || score < bestScore) {
                        bestJ = j;
                        bestVar = vi;
                        bestScore = score;
                    }
                }
            }
            double nextY = used + (shelves.empty() ? 0.0 : GAP);
            if (nextY + v.h <= prob.W) {
                double score = static_cast<double>(prob.L) * prob.W + v.h * prob.L;
                if (bestJ < 0 || score < bestScore) {
                    bestJ = static_cast<int>(shelves.size());
                    bestVar = vi;
                    bestScore = score;
                }
            }
        }
        if (bestJ < 0) return std::nullopt;
        const Variant& bv = t.views[bestVar];
        if (bestJ == static_cast<int>(shelves.size())) {
            double y = used + (shelves.empty() ? 0.0 : GAP);
            shelves.push_back({y, bv.h, 0.0});
            used = y + bv.h;
        }
        Shelf& sh = shelves[bestJ];
        PlacedItem pi;
        pi.typeIdx = item.typeIdx;
        pi.copy = item.copy;
        pi.varIdx = bestVar;
        pi.x = sh.x;
        pi.y = sh.y;
        pi.row = 0;
        pi.hasRow = false;
        placed.push_back(std::move(pi));
        sh.x += bv.w + GAP;
    }
    return placed;
}

inline std::optional<ContourResult> runContour(Problem& prob, int k, uint32_t seed, const Clock& clock, bool hybrid) {
    struct CItem {
        int typeIdx;
        int copy;
        double key;
    };
    RNG rng(seed);
    std::vector<CItem> items;
    items.reserve(static_cast<size_t>(k) * prob.totalQty);
    for (const auto& t : prob.types) {
        double baseVal = (seed % 3 != 0) ? t.area : std::max(t.views[0].w, t.views[0].h);
        for (int copy = 0; copy < k * t.quantity; ++copy) {
            double key = baseVal * (1.0 + rng.next() * static_cast<double>(seed % 5) * 0.18);
            items.push_back({t.typeIdx, copy, key});
        }
    }
    std::stable_sort(items.begin(), items.end(), [](const CItem& a, const CItem& b) {
        return a.key > b.key;
    });

    int edgeRows = static_cast<int>(std::ceil(prob.W / STEP)) + 3;
    std::vector<double> edge(edgeRows, -GAP);
    std::vector<PlacedItem> placed;
    std::vector<ItemRef> missing;
    double bias = (seed % 2 != 0) ? 0.35 : 0.8;
    int stride = (seed % 3 == 0) ? 2 : 1;

    for (size_t idx = 0; idx < items.size(); ++idx) {
        if (clock.expired()) return std::nullopt;
        const auto& item = items[idx];
        PieceType& t = prob.types[item.typeIdx];

        bool hasBest = false;
        double bestScore = INF;
        PlacedItem best;
        std::vector<Choice> choices(t.baseEnd);

        for (int vi = 0; vi < t.baseEnd; ++vi) {
            Variant& v = t.views[vi];
            if (v.h > prob.W || v.w > prob.L) continue;
            const Profile& prof = ensureProfile(t, v);
            Choice local;
            int last = static_cast<int>(std::floor((prob.W - v.h) / STEP));
            int profLen = static_cast<int>(prof.left.size());
            for (int row = 0; row <= last; row += stride) {
                double x = 0.0, sum = 0.0;
                for (int j = 0; j < profLen; ++j) {
                    double e = edge[row + j];
                    x = std::max(x, e + GAP - prof.left[j]);
                    sum += e;
                }
                double cost = x + v.w + bias * (x - sum / profLen);
                if (x + v.w <= prob.L && (!local.valid || cost < local.cost)) {
                    local = {true, cost, x, row * STEP};
                }
                if (x + v.w <= prob.L && cost < bestScore) {
                    bestScore = cost;
                    hasBest = true;
                    best.typeIdx = item.typeIdx;
                    best.copy = item.copy;
                    best.varIdx = vi;
                    best.x = x;
                    best.y = row * STEP;
                    best.row = row;
                    best.hasRow = true;
                }
            }
            int slotIdx = static_cast<int>(std::llround(v.angle * 2.0 / PI));
            if (slotIdx >= 0 && slotIdx < static_cast<int>(choices.size())) {
                choices[slotIdx] = local;
            }
        }

        if (!hasBest) {
            if (!hybrid) {
                for (size_t m = placed.size(); m < items.size(); ++m) {
                    missing.push_back({items[m].typeIdx, items[m].copy, {}});
                }
                return ContourResult{std::move(placed), std::move(missing)};
            }
            missing.push_back({item.typeIdx, item.copy, {}});
            continue;
        }
        best.choices = std::move(choices);
        const Profile& bprof = ensureProfile(t, t.views[best.varIdx]);
        for (size_t j = 0; j < bprof.right.size(); ++j) {
            edge[best.row + j] = std::max(edge[best.row + j], best.x + bprof.right[j]);
        }
        placed.push_back(std::move(best));
    }
    return ContourResult{std::move(placed), std::move(missing)};
}

class RepairContext {
public:
    RepairContext(Problem& prob, Stats& stats, const Clock& clock, bool fixed)
        : prob_(prob), stats_(stats), clock_(clock), fixed_(fixed) {
        stats_.arms = {
            {"Mép phải", 0, 0.0},
            {"Cụm gần nhau", 0, 0.0},
            {"Mảnh nhỏ", 0, 0.0}
        };
    }

    std::optional<std::vector<PlacedItem>> improve(const ContourResult& state, uint32_t seed, int limit) {
        std::vector<bool> noRemove(state.placed.size(), false);
        auto workOpt = rebuild(state, noRemove, 4, false);
        if (!workOpt) return std::nullopt;
        ContourResult work = std::move(*workOpt);
        RNG rng(seed);

        for (int i = 0; i < limit && !work.missing.empty() && !clock_.expired(); ++i) {
            int opIdx = 0;
            if (fixed_) {
                opIdx = stats_.rounds % static_cast<int>(stats_.arms.size());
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
                        opIdx = k;
                    }
                }
            }

            if (work.placed.empty()) break;
            const PlacedItem& pivot = work.placed[static_cast<size_t>(std::floor(rng.next() * work.placed.size()))];
            struct Ranked {
                size_t idx;
                double key;
            };
            std::vector<Ranked> ranked;
            ranked.reserve(work.placed.size());
            for (size_t idx = 0; idx < work.placed.size(); ++idx) {
                const PlacedItem& a = work.placed[idx];
                const PieceType& t = prob_.types[a.typeIdx];
                const Variant& v = t.views[a.varIdx];
                double key = 0.0;
                if (opIdx == 0) {
                    key = prob_.L - a.x - v.w + rng.next() * 160.0;
                } else if (opIdx == 1) {
                    key = std::hypot(a.x - pivot.x, a.y - pivot.y);
                } else {
                    key = t.area * (0.2 + rng.next());
                }
                ranked.push_back({idx, key});
            }
            std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
                return a.key < b.key;
            });
            int remCount = std::min<int>(static_cast<int>(ranked.size()), 3 + static_cast<int>(std::floor(rng.next() * 5.0)));
            std::vector<bool> removed(work.placed.size(), false);
            for (int r = 0; r < remCount; ++r) removed[ranked[r].idx] = true;

            auto trialOpt = rebuild(work, removed, 4, true);
            if (!trialOpt) return std::nullopt;

            auto calcLoss = [&](const ContourResult& w) {
                double s = 0.0;
                for (const auto& m : w.missing) s += prob_.types[m.typeIdx].area;
                return s;
            };
            double oldLoss = calcLoss(work);
            double newLoss = calcLoss(*trialOpt);
            double progress = (oldLoss > 0.0) ? (oldLoss - newLoss) / oldLoss : 0.0;

            stats_.rounds++;
            stats_.arms[opIdx].count++;
            stats_.arms[opIdx].reward += std::max(0.0, progress);
            if (progress >= 0.0) {
                stats_.accepted++;
                work = std::move(*trialOpt);
            }
        }
        if (!work.missing.empty()) return std::nullopt;
        return work.placed;
    }

private:
    Problem& prob_;
    Stats& stats_;
    const Clock& clock_;
    bool fixed_;

    struct Interval {
        double lo, hi;
    };
    std::unordered_map<int, std::unordered_map<int, Interval>> cache_;
    std::deque<int> cacheOrder_;

    Interval forbiddenTyped(const PlacedItem& a, PieceType& t, Variant& v, int dy) {
        const Variant& av = prob_.types[a.typeIdx].views[a.varIdx];
        int key = av.uid * 1000 + v.uid;
        auto it = cache_.find(key);
        if (it == cache_.end()) {
            if (cache_.size() >= 512 && !cacheOrder_.empty()) {
                cache_.erase(cacheOrder_.front());
                cacheOrder_.pop_front();
            }
            auto [insIt, _] = cache_.emplace(key, std::unordered_map<int, Interval>{});
            cacheOrder_.push_back(key);
            it = insIt;
        }
        auto& rows = it->second;
        auto rit = rows.find(dy);
        if (rit != rows.end()) {
            stats_.hits++;
            return rit->second;
        }
        stats_.misses++;
        const Profile& A = ensureProfile(prob_.types[a.typeIdx], prob_.types[a.typeIdx].views[a.varIdx]);
        const Profile& B = ensureProfile(t, v);
        double left = INF, right = -INF;
        int end = std::min(static_cast<int>(A.left.size()), static_cast<int>(B.left.size()) + dy);
        for (int i = std::max(0, dy); i < end; ++i) {
            left = std::min(left, A.left[i] - B.right[i - dy]);
            right = std::max(right, A.right[i] - B.left[i - dy]);
        }
        Interval res{left - GAP, right + GAP};
        if (rows.size() >= 512) rows.clear();
        rows.emplace(dy, res);
        return res;
    }

    std::optional<PlacedItem> insert(std::vector<PlacedItem>& sorted, const ItemRef& item, int stride, bool extra) {
        PieceType& t = prob_.types[item.typeIdx];
        int varCount = extra ? t.extEnd : t.baseEnd;
        std::vector<Choice> choices(t.extEnd);
        bool hasBest = false;
        double score = INF;
        PlacedItem best;

        for (int vi = 0; vi < varCount; ++vi) {
            Variant& v = t.views[vi];
            if (v.w > prob_.L || v.h > prob_.W) continue;
            const Profile& prof = ensureProfile(t, v);
            int profLen = static_cast<int>(prof.right.size());
            int last = static_cast<int>(std::floor((prob_.W - v.h) / STEP));
            Choice local;

            for (int row = 0; row <= last; row += stride) {
                if ((row % 32) == 0 && clock_.expired()) return std::nullopt;
                double x = 0.0;
                bool changed = true;
                while (changed && x + v.w <= prob_.L && (!local.valid || x < local.x)) {
                    changed = false;
                    for (const auto& a : sorted) {
                        if (a.x > x + v.w + GAP) break;
                        const Variant& av = prob_.types[a.typeIdx].views[a.varIdx];
                        int aProfLen = static_cast<int>(av.profile.right.size());
                        if (a.x + av.w + GAP <= x || a.row + aProfLen <= row || row + profLen <= a.row) continue;
                        Interval iv = forbiddenTyped(a, t, v, row - a.row);
                        if (x > a.x + iv.lo && x < a.x + iv.hi) {
                            x = a.x + iv.hi;
                            changed = true;
                        }
                    }
                }
                if (x + v.w <= prob_.L && (!local.valid || x < local.x)) {
                    local = {true, x + v.w, x, row * STEP};
                    if (local.cost < score) {
                        score = local.cost;
                        hasBest = true;
                        best.typeIdx = item.typeIdx;
                        best.copy = item.copy;
                        best.varIdx = vi;
                        best.row = row;
                        best.x = x;
                        best.y = local.y;
                        best.hole = true;
                        best.hasRow = true;
                    }
                    if (x == 0.0) break;
                }
            }
            choices[vi] = local;
        }
        if (!hasBest) return std::nullopt;
        best.choices = std::move(choices);
        stats_.insertions++;
        auto pos = std::find_if(sorted.begin(), sorted.end(), [&](const PlacedItem& a) { return a.x > best.x; });
        sorted.insert(pos, best);
        return best;
    }

    std::optional<ContourResult> rebuild(const ContourResult& state, const std::vector<bool>& removed, int stride, bool extra) {
        std::vector<PlacedItem> placed;
        std::vector<ItemRef> pending = state.missing;
        for (size_t i = 0; i < state.placed.size(); ++i) {
            if (removed[i]) {
                pending.push_back({state.placed[i].typeIdx, state.placed[i].copy, state.placed[i].choices});
            } else {
                placed.push_back(state.placed[i]);
            }
        }
        std::vector<PlacedItem> sorted = placed;
        std::stable_sort(sorted.begin(), sorted.end(), [](const PlacedItem& a, const PlacedItem& b) {
            return a.x < b.x;
        });

        auto priority = [](const ItemRef& a) -> double {
            if (a.choices.empty()) return INF;
            std::vector<double> costs;
            for (const auto& c : a.choices) {
                if (c.valid) costs.push_back(c.cost);
            }
            if (costs.size() < 2) return INF;
            std::sort(costs.begin(), costs.end());
            return costs[1] - costs[0];
        };
        std::stable_sort(pending.begin(), pending.end(), [&](const ItemRef& a, const ItemRef& b) {
            double pa = priority(a), pb = priority(b);
            if (pb != pa) return pb < pa; // descending
            return prob_.types[a.typeIdx].area > prob_.types[b.typeIdx].area;
        });

        std::vector<ItemRef> missing;
        std::vector<bool> failed(prob_.types.size(), false);
        for (const auto& item : pending) {
            if (clock_.expired()) return std::nullopt;
            std::optional<PlacedItem> ins;
            if (!failed[item.typeIdx]) {
                ins = insert(sorted, item, stride, extra);
            }
            if (ins) {
                placed.push_back(std::move(*ins));
            } else {
                if (clock_.expired()) return std::nullopt;
                missing.push_back(item);
                failed[item.typeIdx] = true;
            }
        }
        return ContourResult{std::move(placed), std::move(missing)};
    }
};

} // namespace flab
