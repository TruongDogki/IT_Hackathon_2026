#pragma once

#include "search.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace flab {

struct MotifPart {
    int typeIdx = 0;
    int varIdx = 0;
    double x = 0.0;
    int row = 0;
};

struct Motif {
    uint64_t uid = 0;
    double w = 0.0;
    double h = 0.0;
    double area = 0.0;
    double step = 0.0;
    double cost = 0.0;
    std::vector<double> left;
    std::vector<double> right;
    std::vector<MotifPart> parts;
    std::vector<std::pair<int, int>> need; // (typeIdx, count)
    Slices slices;
};

class V4Solver {
public:
    bool adaptiveNesting = false;
    V4Solver(Problem& prob, V3Solver& v3, Stats& stats, const Clock& clock)
        : prob_(prob), v3_(v3), stats_(stats), clock_(clock) {
        stats_.v4 = V4Stats{};
        stats_.v4.enabled = true;

        ordered_.resize(prob_.types.size());
        for (size_t i = 0; i < ordered_.size(); ++i) ordered_[i] = static_cast<int>(i);
        std::stable_sort(ordered_.begin(), ordered_.end(), [&](int a, int b) {
            return prob_.types[a].area > prob_.types[b].area;
        });
        typeRank_.assign(prob_.types.size(), 0);
        for (size_t i = 0; i < ordered_.size(); ++i) typeRank_[ordered_[i]] = static_cast<int>(i);
    }

    static long long jsRound(double x) {
        return static_cast<long long>(std::floor(x + 0.5));
    }

    const std::vector<Motif>& unit(int typeIdx) {
        auto it = singles_.find(typeIdx);
        if (it != singles_.end()) return it->second;

        const PieceType& t = prob_.types[typeIdx];
        std::unordered_set<long long> seen;
        std::vector<Motif> list;

        auto tryView = [&](int vi) {
            const Variant& v = t.views[vi];
            long long key = jsRound(v.angle * 1e6);
            if (seen.count(key) || v.h > prob_.W || v.w > prob_.L) return;
            seen.insert(key);
            const Slices& sl = v3_.shape(typeIdx, vi);
            Motif m;
            m.uid = ++nextMotifUid_;
            m.w = v.w;
            m.h = v.h;
            m.left = sl.left;
            m.right = sl.right;
            m.parts = {{typeIdx, vi, 0.0, 0}};
            m.area = t.area;
            m.need = {{typeIdx, 1}};
            rate(m);
            list.push_back(std::move(m));
        };

        for (int vi = 0; vi < t.extEnd; ++vi) tryView(vi);
        for (int vi : t.diagIndices) tryView(vi);

        auto [insIt, _] = singles_.emplace(typeIdx, std::move(list));
        return insIt->second;
    }

    const std::vector<Motif>& patterns(int a, int b, int c = -1) {
        uint64_t key = (static_cast<uint64_t>(typeRank_[a]) << 24) |
                       (static_cast<uint64_t>(typeRank_[b]) << 12) |
                       static_cast<uint64_t>(c >= 0 ? typeRank_[c] + 1 : 0);
        auto it = library_.find(key);
        if (it != library_.end()) return it->second;

        // Materialize bases & additions before inserting into library_
        std::vector<Motif> bases = (c >= 0) ? patterns(a, b) : unit(a);
        std::vector<Motif> additions = unit(c >= 0 ? c : b);

        std::map<long long, Motif> best;
        for (const auto& u : bases) {
            if (clock_.expired()) {
                static const std::vector<Motif> empty;
                return empty;
            }
            for (const auto& v : additions) {
                if (std::min(u.h, v.h) < 0.56 * std::max(u.h, v.h)) continue;
                long long delta = jsRound((u.h - v.h) / PITCH);
                long long shift = std::max(1LL, jsRound(std::min(u.h, v.h) * 0.08 / PITCH));
                long long dys[5] = {0, delta, jsRound(static_cast<double>(delta) / 2.0), shift, -shift};
                std::set<long long> uniqDy(dys, dys + 5);
                for (long long dyL : uniqDy) {
                    int dy = static_cast<int>(dyL);
                    auto m = join(u, v, dy, 2.1, best);
                    if (!m) continue;
                    long long bin = jsRound(m->h / 10.0);
                    auto bit = best.find(bin);
                    if (bit == best.end() || bit->second.cost > m->cost) {
                        best[bin] = std::move(*m);
                    }
                }
            }
        }

        std::vector<Motif> list;
        list.reserve(best.size());
        for (auto& kv : best) list.push_back(std::move(kv.second));
        std::stable_sort(list.begin(), list.end(), [](const Motif& x, const Motif& y) {
            return x.cost < y.cost;
        });
        if (list.size() > 8) list.resize(8);
        stats_.v4.motifs += static_cast<int>(list.size());
        auto [insIt, _] = library_.emplace(key, std::move(list));
        return insIt->second;
    }

    void compact(std::vector<PlacedItem>& placed) {
        struct Entry { size_t i; double l; double r; };
        std::vector<std::vector<Entry>> grid(v3_.rows);
        std::vector<std::unordered_map<size_t, double>> constraints(placed.size());

        for (size_t i = 0; i < placed.size(); ++i) {
            const PlacedItem& a = placed[i];
            const auto& bands = v3_.shape(a.typeIdx, a.varIdx).bands;
            for (size_t j = 0; j < bands.size(); ++j) {
                int r = a.row + static_cast<int>(j);
                if (r < 0 || r >= v3_.rows) continue;
                for (size_t z = 0; z + 1 < bands[j].size(); z += 2) {
                    grid[r].push_back({i, bands[j][z], bands[j][z + 1]});
                }
            }
        }
        for (auto& line : grid) {
            std::stable_sort(line.begin(), line.end(), [&](const Entry& a, const Entry& b) {
                return (placed[a.i].x + a.l) < (placed[b.i].x + b.l);
            });
            for (size_t j = 1; j < line.size(); ++j) {
                const Entry& a = line[j - 1];
                const Entry& b = line[j];
                if (a.i == b.i) continue;
                auto& deps = constraints[b.i];
                double val = a.r + GAP - b.l;
                auto dit = deps.find(a.i);
                if (dit == deps.end()) deps.emplace(a.i, val);
                else dit->second = std::max(dit->second, val);
            }
        }
        std::vector<size_t> order(placed.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return placed[a].x < placed[b].x;
        });
        std::vector<double> old(placed.size());
        for (size_t i = 0; i < placed.size(); ++i) old[i] = placed[i].x;

        for (int pass = 0; pass < 6 && !clock_.expired(); ++pass) {
            bool moved = false;
            for (size_t i : order) {
                double x = 0.0;
                for (const auto& kv : constraints[i]) {
                    x = std::max(x, placed[kv.first].x + kv.second);
                }
                if (x < placed[i].x - 1e-7) {
                    placed[i].x = x;
                    moved = true;
                }
            }
            if (!moved) break;
        }
        for (size_t i = 0; i < placed.size(); ++i) {
            if (old[i] - placed[i].x > 0.001) stats_.v4.shifted++;
        }
    }

    std::optional<V3State> frame(int k, int iteration, int rank = 0) {
        uint64_t sig = (static_cast<uint64_t>(k) << 16) |
                       (static_cast<uint64_t>(adaptiveNesting && iteration > 0) << 63) |
                       (static_cast<uint64_t>(iteration % 12) << 4) |
                       static_cast<uint64_t>(rank);
        if (tried_.count(sig)) return std::nullopt;
        tried_.insert(sig);
        stats_.v4.trials++;

        std::vector<PlacedItem> placed;
        std::vector<ItemRef> missing;
        std::vector<double> edge(v3_.rows, -GAP);
        std::vector<int> count(prob_.types.size(), 0);
        for (const auto& t : prob_.types) count[t.typeIdx] = k * t.quantity;

        std::vector<int> heavy;
        double topArea = prob_.types[ordered_[0]].area;
        for (int tidx : ordered_) {
            if (v3_.isMajor(tidx) && prob_.types[tidx].area >= topArea * 0.12) {
                heavy.push_back(tidx);
            }
        }
        if (adaptiveNesting && iteration > 0) {
            for (int ti : ordered_) {
                const auto& t = prob_.types[ti];
                if (t.isCircle || t.area * t.quantity < 0.02 * prob_.setArea ||
                    std::find(heavy.begin(), heavy.end(), ti) != heavy.end()) continue;
                for (const auto& m : unit(ti)) {
                    if (m.step < 0.65 * m.w) { heavy.push_back(ti); break; }
                }
            }
        }
        if (rank == 1) {
            std::stable_sort(heavy.begin(), heavy.end(), [&](int a, int b) {
                return prob_.types[a].area * prob_.types[a].quantity > prob_.types[b].area * prob_.types[b].quantity;
            });
        } else if (rank == 2) {
            std::stable_sort(heavy.begin(), heavy.end(), [&](int a, int b) {
                double ma = std::max(prob_.types[a].views[0].h, prob_.types[a].views[0].w);
                double mb = std::max(prob_.types[b].views[0].h, prob_.types[b].views[0].w);
                return mb < ma;
            });
        } else if (rank == 3 && heavy.size() > 1) {
            std::rotate(heavy.begin(), heavy.begin() + 1, heavy.end());
        }
        if (rank == 0 && (iteration % 3 == 2)) {
            std::reverse(heavy.begin(), heavy.end());
        }

        static const int caps[4] = {5, 3, 8, 2};
        static const double endWeights[4] = {0.24, 0.48, 0.12, 0.35};
        int cap = caps[iteration % 4];
        double endWeight = endWeights[iteration % 4];
        int serial = 0;

        for (int a : heavy) {
            std::vector<int> partners;
            for (int b : heavy) {
                if (b != a && count[b] > 0) {
                    partners.push_back(b);
                    if (partners.size() >= 3) break;
                }
            }
            std::vector<const Motif*> pool;
            auto appendPool = [&](const std::vector<Motif>& ms) {
                for (const auto& m : ms) pool.push_back(&m);
            };
            appendPool(unit(a));
            appendPool(patterns(a, a));
            for (int b : partners) {
                appendPool(patterns(a, b));
                appendPool(patterns(b, a));
                if (iteration % 3 != 2) {
                    appendPool(patterns(a, b, a));
                    appendPool(patterns(b, a, b));
                }
            }

            while (count[a] > 0 && !clock_.expired()) {
                struct Win {
                    const Motif* m = nullptr;
                    double x = 0.0;
                    int row = 0;
                    int repeats = 0;
                    double cost = INF;
                };
                bool hasWin = false;
                Win win;
                std::vector<int> breaks;
                for (int r = 1; r < v3_.rows; ++r) {
                    if (std::abs(edge[r] - edge[r - 1]) > 10.0) breaks.push_back(r);
                }

                for (const Motif* m : pool) {
                    if (clock_.expired()) return std::nullopt;
                    int maxRep = cap;
                    if (adaptiveNesting && iteration > 0 && m->step < 0.65 * m->w)
                        maxRep = std::max(cap, int(400.0 / std::max(1.0, m->step)));
                    for (const auto& nv : m->need) {
                        maxRep = std::min(maxRep, count[nv.first] / nv.second);
                    }
                    if (maxRep <= 0) continue;

                    int last = static_cast<int>(std::floor((prob_.W - m->h) / PITCH));
                    std::set<int> starts;
                    starts.insert(0);
                    starts.insert(last);
                    int mLen = static_cast<int>(m->left.size());
                    for (int r : breaks) {
                        if (r <= last) starts.insert(r);
                        int below = r - mLen;
                        if (below >= 0 && below <= last) starts.insert(below);
                    }
                    for (int row : starts) {
                        if (row < 0 || row > last) continue;
                        double x = 0.0, previous = 0.0;
                        for (int j = 0; j < mLen; ++j) {
                            double e = edge[row + j];
                            x = std::max(x, e + GAP - m->left[j]);
                            previous += e;
                        }
                        int repeats = std::min(maxRep, 1 + static_cast<int>(std::floor((prob_.L - x - m->w) / m->step)));
                        if (repeats < 1) continue;
                        double dx = x + (repeats - 1) * m->step;
                        double rise = 0.0;
                        for (double rv : m->right) rise += dx + rv;
                        double cost = (rise - previous) * PITCH / (m->area * repeats) +
                                      endWeight * (dx + m->w) / prob_.L +
                                      0.035 / (static_cast<double>(m->parts.size()) * repeats);
                        if (!hasWin || cost < win.cost) {
                            hasWin = true;
                            win = {m, x, row, repeats, cost};
                        }
                    }
                }
                if (!hasWin) break;

                const Motif* m = win.m;
                for (int r = 0; r < win.repeats; ++r) {
                    int pair = (m->parts.size() > 1) ? ++serial : 0;
                    if (m->need.size() > 1) stats_.v4.mixed++;
                    if (m->parts.size() == 3) stats_.v4.triples++;
                    if (r > 0) stats_.v4.repeats++;
                    for (const auto& p : m->parts) {
                        int copy = k * prob_.types[p.typeIdx].quantity - count[p.typeIdx];
                        count[p.typeIdx]--;
                        PlacedItem pi;
                        pi.uid = v3_.allocUid();
                        pi.typeIdx = p.typeIdx;
                        pi.copy = copy;
                        pi.varIdx = p.varIdx;
                        pi.x = win.x + r * m->step + p.x;
                        pi.row = win.row + p.row;
                        pi.y = pi.row * PITCH;
                        pi.hasRow = true;
                        pi.pair = pair;
                        placed.push_back(std::move(pi));
                    }
                }
                for (size_t j = 0; j < m->right.size(); ++j) {
                    edge[win.row + j] = win.x + (win.repeats - 1) * m->step + m->right[j];
                }
            }
        }
        if (clock_.expired()) return std::nullopt;
        for (int tidx : ordered_) {
            const auto& t = prob_.types[tidx];
            for (int i = count[tidx]; i > 0; --i) {
                missing.push_back({tidx, k * t.quantity - i, {}});
            }
        }
        compact(placed);
        return V3State{std::move(placed), std::move(missing)};
    }

    std::optional<std::vector<PlacedItem>> search(int k, int iteration) {
        auto state = frame(k, iteration);
        if (!state) return std::nullopt;
        auto res = v3_.fill(*state, 1, false);
        if (!res) return std::nullopt;
        stats_.v4.completed++;
        if (!res->missing.empty()) return std::nullopt;
        return res->placed;
    }

    std::optional<std::vector<PlacedItem>> repairPair(int a, int b, SlabGrid& grid, double untilMs) {
        std::vector<Motif*> options;
        std::vector<ProbeShape> shapes;
        int pairs[2][2] = {{a, b}, {b, a}};
        for (int p = 0; p < 2; ++p) {
            int u = pairs[p][0], v = pairs[p][1];
            uint64_t key = (static_cast<uint64_t>(typeRank_[u]) << 24) |
                           (static_cast<uint64_t>(typeRank_[v]) << 12);
            auto it = library_.find(key);
            if (it == library_.end()) continue;
            size_t lim = std::min<size_t>(3, it->second.size());
            for (size_t i = 0; i < lim; ++i) {
                Motif& m = it->second[i];
                if (!m.slices.built) {
                    m.slices.bands.resize(m.left.size());
                    m.slices.left = m.left;
                    m.slices.right = m.right;
                    m.slices.order.resize(m.left.size());
                    for (size_t j = 0; j < m.left.size(); ++j) {
                        m.slices.bands[j] = {m.left[j], m.right[j]};
                        m.slices.order[j] = static_cast<int>(j);
                    }
                    std::stable_sort(m.slices.order.begin(), m.slices.order.end(), [&](int i1, int i2) {
                        return (m.right[i2] - m.left[i2]) < (m.right[i1] - m.left[i1]);
                    });
                    m.slices.built = true;
                }
                options.push_back(&m);
                uint64_t cacheKey = (1ULL << 62) | m.uid;
                shapes.push_back({cacheKey, m.w, m.h, static_cast<int>(options.size() - 1), &m.slices});
            }
        }
        if (options.empty()) return std::nullopt;
        auto hit = v3_.probeShapes(grid, shapes, 2, static_cast<double>(prob_.L), untilMs, a);
        if (!hit) return std::nullopt;

        const Motif* chosen = options[hit->shapeIdx];
        std::vector<PlacedItem> res;
        res.reserve(chosen->parts.size());
        for (const auto& pt : chosen->parts) {
            PlacedItem pi;
            pi.uid = v3_.allocUid();
            pi.typeIdx = pt.typeIdx;
            pi.copy = 0;
            pi.varIdx = pt.varIdx;
            pi.x = hit->x + pt.x;
            pi.row = hit->row + pt.row;
            pi.y = pi.row * PITCH;
            pi.hasRow = true;
            res.push_back(std::move(pi));
        }
        return res;
    }

private:
    Problem& prob_;
    V3Solver& v3_;
    Stats& stats_;
    const Clock& clock_;

    uint64_t nextMotifUid_ = 0;
    std::vector<int> ordered_;
    std::vector<int> typeRank_;
    std::unordered_set<uint64_t> tried_;
    std::unordered_map<int, std::vector<Motif>> singles_;
    std::unordered_map<uint64_t, std::vector<Motif>> library_;

    static void rate(Motif& m) {
        double step = 0.0;
        for (size_t j = 0; j < m.left.size(); ++j) {
            step = std::max(step, m.right[j] - m.left[j] + GAP);
        }
        m.step = step;
        m.cost = (step * 0.8 + m.w * 0.2) * (m.h + PITCH) / m.area;
    }

    std::optional<Motif> join(const Motif& a, const Motif& b, int dy, double limit, const std::map<long long, Motif>& best) {
        int ar = std::max(0, -dy), br = std::max(0, dy);
        double h = std::max(ar * PITCH + a.h, br * PITCH + b.h);
        if (h > prob_.W) return std::nullopt;
        int end = std::min(static_cast<int>(a.left.size()) + ar, static_cast<int>(b.left.size()) + br);
        double x = 0.0, cross = -INF;
        for (int j = std::max(ar, br); j < end; ++j) {
            x = std::max(x, a.right[j - ar] + GAP - b.left[j - br]);
            if (stats_.plus.enabled) {
                cross = std::max(cross, b.right[j - br] - a.left[j - ar]);
            }
        }
        double w = std::max(a.w, b.w + x), area = a.area + b.area;
        if (w > prob_.L || w * h > limit * area) return std::nullopt;

        if (stats_.plus.enabled) {
            double score = (std::max({a.step, b.step, cross + x + GAP}) * 0.8 + w * 0.2) * (h + PITCH) / area;
            long long bin = jsRound(h / 10.0);
            auto it = best.find(bin);
            if (it != best.end() && score > it->second.cost + 1e-10) return std::nullopt;
        }

        size_t len = std::max(a.left.size() + ar, b.left.size() + br);
        Motif m;
        m.uid = ++nextMotifUid_;
        m.left.resize(len);
        m.right.resize(len);
        for (size_t j = 0; j < len; ++j) {
            double al = (static_cast<int>(j) >= ar && j - ar < a.left.size()) ? a.left[j - ar] : INF;
            double bl = (static_cast<int>(j) >= br && j - br < b.left.size()) ? (b.left[j - br] + x) : INF;
            double arVal = (static_cast<int>(j) >= ar && j - ar < a.right.size()) ? a.right[j - ar] : -INF;
            double brVal = (static_cast<int>(j) >= br && j - br < b.right.size()) ? (b.right[j - br] + x) : -INF;
            m.left[j] = std::min(al, bl);
            m.right[j] = std::max(arVal, brVal);
        }
        m.parts.reserve(a.parts.size() + 1);
        for (const auto& p : a.parts) {
            m.parts.push_back({p.typeIdx, p.varIdx, p.x, p.row + ar});
        }
        const auto& bp = b.parts[0];
        m.parts.push_back({bp.typeIdx, bp.varIdx, x, br});

        std::map<int, int> needMap;
        for (const auto& p : m.parts) needMap[p.typeIdx]++;
        m.need.assign(needMap.begin(), needMap.end());
        m.h = h;
        m.w = w;
        m.area = area;
        rate(m);
        return m;
    }
};

} // namespace flab
