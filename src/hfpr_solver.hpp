#pragma once

#include "geometry.hpp"
#include "slab_index.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <vector>

namespace hfpr {

struct PairVariant {
    int typeA = 0, typeB = 0;
    int varA = 0, varB = 0;
    double offXA = 0.0, offXB = 0.0;
    int offRowA = 0, offRowB = 0;
    SlabVariant combined;
    double gainRatio = 1.0;
};

struct LiveItem {
    int uid = 0;
    int typeIdx = 0;
    int varIdx = 0;
    double x = 0.0;
    int row = 0;
    double regret = 0.0;
};

struct HFPRStats {
    int phase1SeededN = 0;
    int evictions = 0;
    int rearrangePasses = 0;
    int compactionMoves = 0;
    int upwardProbes = 0;
    int upwardGains = 0;
    int pairPlacements = 0;
    int globalRestarts = 0;
    int alnsRounds = 0;
    int alnsAccepted = 0;
};

struct HFPRState {
    DynamicSlabGrid grid;
    std::vector<LiveItem> items;
    std::vector<int> typeCounts;
    int nextUid = 1;

    HFPRState() = default;
    HFPRState(int L, int W, int numTypes) : grid(L, W), typeCounts(numTypes, 0) {}
};

class HFPRSolver {
public:
    const Problem& prob;
    // Compact, tiered orientation sets (keeps search blazingly fast!)
    std::vector<std::vector<SlabVariant>> allVars;  // [typeIdx][varIdx]
    std::vector<std::vector<int>> baseVarIdx;       // 4 cardinals (1 for circle)
    std::vector<std::vector<int>> extVarIdx;        // cardinals + longest-edge + min-bbox (<= 10)
    std::vector<std::vector<int>> diagVarIdx;       // cardinals + diagonal tilts ±3, ±6, ±9 (<= 16)
    std::vector<std::vector<int>> fineVarIdx;       // ext + ±2 deg micro-tilts (<= 16)

    std::vector<bool> isMajorType;
    std::vector<std::vector<PairVariant>> basePairs; // Fast pairs built from baseVarIdx
    std::vector<std::vector<PairVariant>> diagPairs; // Tilted pairs built lazily on first diag pass
    bool diagPairsBuilt = false;

    HFPRStats stats;
    bool verboseTrace = false;

    explicit HFPRSolver(const Problem& p, bool trace = false)
        : prob(p), verboseTrace(trace) {
        identifyMajorTypes();
        preprocessOrientations();
        buildSamePairs(false);
    }

    std::vector<PlacementOut> solve(double timeBudgetSec, int& outBestN, uint32_t seed = 42) {
        using Clock = std::chrono::steady_clock;
        auto startTime = Clock::now();
        double safeBudget = std::max(0.1, std::min(112.0, timeBudgetSec));
        Clock::time_point deadline = startTime + std::chrono::milliseconds((long long)(safeBudget * 1000.0));

        auto expired = [&]() { return Clock::now() >= deadline; };
        auto elapsedSec = [&]() {
            return std::chrono::duration<double>(Clock::now() - startTime).count();
        };

        outBestN = 0;
        std::vector<PlacementOut> bestPlacements;
        HFPRState bestLiveState(prob.L, prob.W, (int)prob.pieces.size());
        bool hasBestState = false;

        if (prob.upperBound <= 0) return bestPlacements;

        std::mt19937 rng(seed);

        auto tryCommit = [&](const HFPRState& st, int n, const char* tag) -> bool {
            if (n <= outBestN) return false;
            auto cand = exportPlacements(st, n);
            if (!verifySolution(prob, cand, n)) {
                if (verboseTrace) {
                    std::cerr << "[HFPR WARN] verifySolution failed for n=" << n << " via " << tag << "\n";
                }
                return false;
            }
            outBestN = n;
            bestPlacements = std::move(cand);
            bestLiveState = st;
            hasBestState = true;
            if (verboseTrace) {
                double wa = (double)prob.L * prob.W - n * prob.setArea;
                double util = (n * prob.setArea) / ((double)prob.L * prob.W) * 100.0;
                std::cerr << "[HFPR t=" << std::fixed << std::setprecision(3) << elapsedSec()
                          << "s] NEW BEST n=" << n << "/" << prob.upperBound
                          << " util=" << std::setprecision(2) << util << "% WA=" << std::setprecision(1) << wa
                          << " via " << tag << "\n";
            }
            return true;
        };

        // Diverse HFPR configurations:
        // rankMode: 0=weighted(q*A), 1=unit(A), 2=hybrid(q*A + maxDim), 3=jittered
        // costMode: 0=min(x+w), 1=min(x)
        // seedMode: 0=skyline+pair, 1=slab+pair, 2=skyline-single
        struct Config {
            int rankMode;
            int costMode;
            int seedMode;
            bool usePairs;
            bool useDiag;
            int stride;
            double skyBias;
            const char* name;
        };
        const std::vector<Config> configs = {
            {0, 0, 0, true,  false, 2, 0.55, "HFPR-sky-pair-weighted"},
            {1, 0, 0, true,  false, 2, 0.35, "HFPR-sky-pair-unit"},
            {0, 0, 1, false, false, 2, 0.80, "HFPR-slab-weighted-maxX"},
            {0, 1, 1, false, false, 2, 0.50, "HFPR-slab-weighted-minX"},
            {0, 0, 0, true,  true,  2, 1.20, "HFPR-sky-diag-pair"},
            {2, 0, 0, true,  false, 1, 0.75, "HFPR-sky-hybrid-fine"},
            {1, 1, 0, true,  true,  2, 0.45, "HFPR-sky-unit-diag"},
            {3, 0, 0, true,  false, 2, 0.90, "HFPR-jitter-pair"},
            {3, 0, 1, false, false, 1, 0.60, "HFPR-jitter-slab-fine"},
            {3, 1, 0, true,  true,  2, 1.50, "HFPR-jitter-diag"},
        };

        // Keep top-3 near-feasible (n_best + 1) states for Phase 4 ALNS-Rearrange memory!
        struct PartialMem {
            HFPRState st;
            std::vector<int> missing;
            double energy = 1e18;
        };
        std::vector<PartialMem> nearMemory;
        int nearMemTargetN = 0;

        int passIdx = 0;
        while (!expired() && outBestN < prob.upperBound) {
            const Config& cfg = configs[passIdx % configs.size()];
            bool isJitter = (passIdx >= (int)configs.size()) || (cfg.rankMode == 3);
            if (cfg.useDiag && !diagPairsBuilt && !expired()) {
                buildSamePairs(true);
                diagPairsBuilt = true;
            }
            stats.globalRestarts++;

            // Phase 0: Hierarchy P_1 .. P_K
            std::vector<int> hierarchy = buildHierarchy(cfg.rankMode, isJitter, rng);
            int initN = (passIdx == 0 || outBestN < (int)(0.65 * prob.effUpperBound))
                ? std::min(prob.effUpperBound, prob.upperBound)
                : std::min(prob.upperBound, outBestN + 3);
            initN = std::max(initN, outBestN + 1);
            if (initN > prob.upperBound) initN = prob.upperBound;

            HFPRState state(prob.L, prob.W, (int)prob.pieces.size());
            int curN = runFourPhaseHFPR(state, hierarchy, initN, cfg.costMode, cfg.seedMode,
                                        cfg.usePairs, cfg.useDiag, cfg.stride, cfg.skyBias,
                                        deadline, rng, outBestN, tryCommit);

            if (curN > outBestN) {
                tryCommit(state, curN, cfg.name);
            }

            // Phase 4: Global Rearrange + Upward Expansion (n_best -> n_best + 1)
            if (hasBestState && !expired() && outBestN < prob.upperBound) {
                int targetN = outBestN + 1;
                if (nearMemTargetN != targetN) {
                    nearMemory.clear();
                    nearMemTargetN = targetN;
                }

                // Allocate a short, focused ALNS burst (~200-350ms) to try squeezing +1 set into live state
                auto burstMs = (passIdx < 3) ? 220 : 350;
                auto burstDeadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(burstMs));

                // Alternate starting from bestLiveState (+1 missing set) OR resuming best near-feasible partial state
                HFPRState workState;
                std::vector<int> workMiss;
                if (!nearMemory.empty() && (passIdx % 2 == 1)) {
                    int pick = (int)(rng() % nearMemory.size());
                    workState = nearMemory[pick].st;
                    workMiss = nearMemory[pick].missing;
                } else {
                    workState = bestLiveState;
                    for (int ti : hierarchy) {
                        for (int c = 0; c < prob.pieces[ti].quantity; ++c) workMiss.push_back(ti);
                    }
                }

                double outEnergy = 1e18;
                bool expanded = tryGlobalUpwardExpand(workState, workMiss, hierarchy, burstDeadline, rng, outEnergy);
                if (expanded) {
                    if (tryCommit(workState, targetN, "HFPR-Phase4-Expand")) {
                        nearMemory.clear();
                        nearMemTargetN = outBestN + 1;
                    }
                } else if (!workMiss.empty() && outEnergy < 0.85) {
                    nearMemory.push_back({std::move(workState), std::move(workMiss), outEnergy});
                    std::sort(nearMemory.begin(), nearMemory.end(), [](const PartialMem& a, const PartialMem& b) {
                        return a.energy < b.energy;
                    });
                    if (nearMemory.size() > 3) nearMemory.resize(3);
                }
            }
            passIdx++;
        }

        return bestPlacements;
    }

private:
    void identifyMajorTypes() {
        size_t K = prob.pieces.size();
        isMajorType.assign(K, false);
        std::vector<int> order(K);
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return prob.pieces[a].area * prob.pieces[a].quantity > prob.pieces[b].area * prob.pieces[b].quantity;
        });
        double covered = 0.0;
        for (int ti : order) {
            if (covered < 0.90 * prob.setArea || prob.pieces[ti].maxDim > 0.55 * prob.W) {
                isMajorType[ti] = true;
            }
            covered += prob.pieces[ti].area * prob.pieces[ti].quantity;
        }
        if (!order.empty()) isMajorType[order[0]] = true;
    }

    // ======================== Phase 0: Compact Tiered Orientation Library ========================

    void preprocessOrientations() {
        size_t K = prob.pieces.size();
        allVars.resize(K);
        baseVarIdx.resize(K);
        extVarIdx.resize(K);
        diagVarIdx.resize(K);
        fineVarIdx.resize(K);

        auto normRad = [](double r) {
            r = std::fmod(r, 2.0 * PI);
            if (r < 0.0) r += 2.0 * PI;
            return r;
        };
        const double minSep = 0.5 * PI / 180.0;

        for (size_t ti = 0; ti < K; ++ti) {
            const auto& pt = prob.pieces[ti];
            if (pt.isCircle) {
                allVars[ti].push_back(buildSlabVariant(pt, 0.0, 0));
                baseVarIdx[ti] = {0};
                extVarIdx[ti] = {0};
                diagVarIdx[ti] = {0};
                fineVarIdx[ti] = {0};
                continue;
            }

            std::vector<double> keptAngles;
            auto getOrAdd = [&](double rad) -> int {
                double r = normRad(rad);
                for (size_t j = 0; j < keptAngles.size(); ++j) {
                    double diff = std::fabs(keptAngles[j] - r);
                    diff = std::min(diff, 2.0 * PI - diff);
                    if (diff < minSep) return (int)j;
                }
                int vid = (int)allVars[ti].size();
                keptAngles.push_back(r);
                allVars[ti].push_back(buildSlabVariant(pt, r, vid));
                return vid;
            };
            auto addUnique = [](std::vector<int>& vec, int vid) {
                if (std::find(vec.begin(), vec.end(), vid) == vec.end()) vec.push_back(vid);
            };

            // 1. Base: 4 cardinals (0, 90, 180, 270)
            for (int k = 0; k < 4; ++k) {
                int vid = getOrAdd(k * PI * 0.5);
                addUnique(baseVarIdx[ti], vid);
                addUnique(extVarIdx[ti], vid);
                addUnique(diagVarIdx[ti], vid);
                addUnique(fineVarIdx[ti], vid);
            }

            // 2. Longest-edge alignment -> add to ext & fine
            double maxEdge2 = -1.0, edgeTheta = 0.0;
            const auto& ov = pt.origVerts;
            for (size_t i = 0; i < ov.size(); ++i) {
                const auto& a = ov[i];
                const auto& b = ov[(i + 1) % ov.size()];
                double d2 = (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y);
                if (d2 > maxEdge2) {
                    maxEdge2 = d2;
                    edgeTheta = std::atan2(a.y - b.y, b.x - a.x);
                }
            }
            for (int k = 0; k < 4; ++k) {
                int vid = getOrAdd(edgeTheta + k * PI * 0.5);
                addUnique(extVarIdx[ti], vid);
                addUnique(fineVarIdx[ti], vid);
            }

            // 3. Min-bbox angle (coarse 5-deg scan) -> add to ext & fine (2 opposite orientations)
            double bestBboxArea = 1e18, bestBboxRad = 0.0;
            for (int deg = 0; deg < 90; deg += 5) {
                double rad = deg * PI / 180.0;
                double c = std::cos(rad), s = std::sin(rad);
                double mnX = 1e18, mxX = -1e18, mnY = 1e18, mxY = -1e18;
                for (const auto& q : ov) {
                    double rx = q.x * c - q.y * s;
                    double ry = q.x * s + q.y * c;
                    mnX = std::min(mnX, rx); mxX = std::max(mxX, rx);
                    mnY = std::min(mnY, ry); mxY = std::max(mxY, ry);
                }
                double ba = (mxX - mnX) * (mxY - mnY);
                if (ba < bestBboxArea) { bestBboxArea = ba; bestBboxRad = rad; }
            }
            for (int k = 0; k < 2; ++k) {
                int vid = getOrAdd(bestBboxRad + k * PI);
                addUnique(extVarIdx[ti], vid);
                addUnique(fineVarIdx[ti], vid);
            }

            // 4. Diagonal tilts (±3, ±6, ±9 around 0 and 180, plus ±6 around 90 and 270 -> compact <= 16 angles)
            const double diagMain[] = {-9.0, -6.0, -3.0, 3.0, 6.0, 9.0};
            for (double dd : diagMain) {
                addUnique(diagVarIdx[ti], getOrAdd(dd * PI / 180.0));
                addUnique(diagVarIdx[ti], getOrAdd((180.0 + dd) * PI / 180.0));
            }
            // Add 45/135/225/315 for concave interlocking pieces if fill < 75%
            double origFill = pt.area / std::max(1.0, pt.origW * pt.origH);
            if (origFill < 0.78) {
                for (int k = 0; k < 4; ++k) {
                    int vid = getOrAdd((45.0 + 90.0 * k) * PI / 180.0);
                    addUnique(extVarIdx[ti], vid);
                    addUnique(diagVarIdx[ti], vid);
                    addUnique(fineVarIdx[ti], vid);
                }
            }

            // 5. Fine micro-tilts (±2 deg around 0, 90, 180, 270) -> fineVarIdx only
            for (double fd : {-2.0, 2.0}) {
                for (int k = 0; k < 4; ++k) {
                    addUnique(fineVarIdx[ti], getOrAdd((fd + 90.0 * k) * PI / 180.0));
                }
            }
        }
    }

    void buildSamePairs(bool diagonalMode) {
        auto& targetVec = diagonalMode ? diagPairs : basePairs;
        targetVec.assign(prob.pieces.size(), {});

        for (size_t ti = 0; ti < prob.pieces.size(); ++ti) {
            const auto& pt = prob.pieces[ti];
            if (pt.isCircle || !isMajorType[ti]) continue;

            const auto& candVars = diagonalMode ? diagVarIdx[ti] : baseVarIdx[ti];
            std::vector<PairVariant> bestCands;

            for (int va : candVars) {
                const auto& A = allVars[ti][va];
                if (A.w > prob.L - 2 * EDGE_PAD || A.h > prob.W - 2 * EDGE_PAD) continue;
                for (int vb : candVars) {
                    const auto& B = allVars[ti][vb];
                    if (B.w > prob.L - 2 * EDGE_PAD || B.h > prob.W - 2 * EDGE_PAD) continue;
                    if (diagonalMode) {
                        // In diagonal mode, pair matching or opposite-tilted angles (within 3 deg of 0 or 180 diff)
                        double adiff = std::fmod(std::fabs(A.angle - B.angle), PI);
                        if (adiff > 3.5 * PI / 180.0 && (PI - adiff) > 3.5 * PI / 180.0) continue;
                    }

                    int maxShift = (int)std::floor(std::min(A.h, B.h) / SLAB_PITCH * 0.65);
                    int step = std::max(1, maxShift / 10);
                    double bestLoss = 1e18;
                    PairVariant bestPV;
                    bool found = false;

                    for (int dy = -maxShift; dy <= maxShift; dy += step) {
                        double dx = 0.0;
                        int aSlabs = (int)A.bands.size();
                        int bSlabs = (int)B.bands.size();
                        int sStart = std::max(0, dy);
                        int sEnd = std::min(aSlabs, bSlabs + dy);
                        for (int sA = sStart; sA < sEnd; ++sA) {
                            int sB = sA - dy;
                            if (A.bands[sA].empty() || B.bands[sB].empty()) continue;
                            dx = std::max(dx, A.right[sA] + SLAB_GAP - B.left[sB]);
                        }
                        int offRowA = std::max(0, -dy);
                        int offRowB = std::max(0, dy);
                        double combW = std::max(A.w, dx + B.w);
                        double combH = std::max(offRowA * SLAB_PITCH + A.h, offRowB * SLAB_PITCH + B.h);
                        if (combW > prob.L - 2 * EDGE_PAD || combH > prob.W - 2 * EDGE_PAD) continue;

                        double loss = combW * combH;
                        if (loss < bestLoss) {
                            bestLoss = loss;
                            found = true;
                            bestPV.typeA = bestPV.typeB = (int)ti;
                            bestPV.varA = va;
                            bestPV.varB = vb;
                            bestPV.offXA = 0.0;
                            bestPV.offXB = dx;
                            bestPV.offRowA = offRowA;
                            bestPV.offRowB = offRowB;
                            bestPV.gainRatio = loss / std::max(1.0, A.w * A.h + B.w * B.h);
                        }
                    }
                    if (found && bestPV.gainRatio < 0.99) {
                        bestCands.push_back(bestPV);
                    }
                }
            }

            std::sort(bestCands.begin(), bestCands.end(), [](const PairVariant& a, const PairVariant& b) {
                return a.gainRatio < b.gainRatio;
            });

            for (auto& pv : bestCands) {
                if (targetVec[ti].size() >= 4) break;
                const auto& A = allVars[ti][pv.varA];
                const auto& B = allVars[ti][pv.varB];
                double combW = std::max(pv.offXA + A.w, pv.offXB + B.w);
                double combH = std::max(pv.offRowA * SLAB_PITCH + A.h, pv.offRowB * SLAB_PITCH + B.h);

                bool dup = false;
                for (const auto& ex : targetVec[ti]) {
                    if (std::fabs(ex.combined.w - combW) < 6.0 && std::fabs(ex.combined.h - combH) < 6.0) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;

                SlabVariant comb;
                comb.w = combW;
                comb.h = combH;
                int numSlabs = std::max(pv.offRowA + (int)A.bands.size(), pv.offRowB + (int)B.bands.size());
                comb.bands.resize(numSlabs);
                comb.left.assign(numSlabs, 1e18);
                comb.right.assign(numSlabs, -1e18);
                for (int s = 0; s < numSlabs; ++s) {
                    std::vector<Span> sp;
                    int sA = s - pv.offRowA;
                    if (sA >= 0 && sA < (int)A.bands.size()) {
                        for (const auto& b : A.bands[sA]) sp.push_back({b.lo + pv.offXA, b.hi + pv.offXA});
                    }
                    int sB = s - pv.offRowB;
                    if (sB >= 0 && sB < (int)B.bands.size()) {
                        for (const auto& b : B.bands[sB]) sp.push_back({b.lo + pv.offXB, b.hi + pv.offXB});
                    }
                    if (sp.empty()) continue;
                    std::sort(sp.begin(), sp.end(), [](const Span& u, const Span& v) { return u.lo < v.lo; });
                    auto& merged = comb.bands[s];
                    merged.push_back(sp[0]);
                    for (size_t k = 1; k < sp.size(); ++k) {
                        if (sp[k].lo <= merged.back().hi + 1e-8) merged.back().hi = std::max(merged.back().hi, sp[k].hi);
                        else merged.push_back(sp[k]);
                    }
                    comb.left[s] = merged.front().lo;
                    comb.right[s] = merged.back().hi;
                }
                for (int s = 0; s < numSlabs; ++s) {
                    if (!comb.bands[s].empty()) comb.probeOrder.push_back(s);
                }
                std::sort(comb.probeOrder.begin(), comb.probeOrder.end(), [&](int a, int b) {
                    return (comb.right[a] - comb.left[a]) > (comb.right[b] - comb.left[b]);
                });
                if (!comb.probeOrder.empty()) {
                    comb.widestSlab = comb.probeOrder[0];
                    comb.maxBandWidth = 0.0;
                    for (const auto& sp : comb.bands[comb.widestSlab]) {
                        comb.maxBandWidth = std::max(comb.maxBandWidth, sp.hi - sp.lo);
                    }
                }
                pv.combined = std::move(comb);
                targetVec[ti].push_back(std::move(pv));
            }
        }
    }

    std::vector<int> buildHierarchy(int rankMode, bool jitter, std::mt19937& rng) const {
        std::vector<int> order(prob.pieces.size());
        std::iota(order.begin(), order.end(), 0);
        std::uniform_real_distribution<double> udist(0.82, 1.18);
        std::vector<double> key(prob.pieces.size());
        for (size_t i = 0; i < prob.pieces.size(); ++i) {
            const auto& pt = prob.pieces[i];
            double base = 0.0;
            if (rankMode == 0 || rankMode == 3) base = pt.area * pt.quantity;
            else if (rankMode == 1) base = pt.area;
            else base = pt.area * pt.quantity * (1.0 + 0.35 * pt.maxDim / std::max(1.0, (double)prob.W));
            key[i] = jitter ? (base * udist(rng)) : base;
        }
        std::sort(order.begin(), order.end(), [&](int a, int b) { return key[a] > key[b]; });
        return order;
    }

    // ======================== Live State Primitives ========================

    void addLiveItem(HFPRState& st, int typeIdx, int varIdx, double x, int row, double regret = 0.0) {
        LiveItem item;
        item.uid = st.nextUid++;
        item.typeIdx = typeIdx;
        item.varIdx = varIdx;
        item.x = x;
        item.row = row;
        item.regret = regret;
        st.grid.addItem(item.uid, allVars[typeIdx][varIdx], x, row);
        st.items.push_back(item);
        st.typeCounts[typeIdx]++;
    }

    void removeLiveItemByIndex(HFPRState& st, size_t idx) {
        const LiveItem& it = st.items[idx];
        int numSlabs = (int)allVars[it.typeIdx][it.varIdx].bands.size();
        st.grid.removeItem(it.uid, it.row, numSlabs);
        st.typeCounts[it.typeIdx]--;
        st.items[idx] = st.items.back();
        st.items.pop_back();
    }

    bool placeSingle(HFPRState& st, int typeIdx, const std::vector<int>& varList,
                     int stride, double capX, int costMode,
                     std::vector<std::vector<double>>* hints = nullptr) {
        auto res = st.grid.probeVariants(allVars[typeIdx], varList, stride, capX, costMode, 1e-4, hints);
        if (!res.found) return false;
        addLiveItem(st, typeIdx, res.varIdx, res.x, res.row, res.regret);
        return true;
    }

    // Ultra-fast Skyline placement for Phase 1 Seeding (maintains smooth flat right frontier + rewards contact!)
    bool placeOnSkyline(HFPRState& st, std::vector<double>& edge, int typeIdx, int remainingCopies,
                        const std::vector<int>& varList, bool usePairs, bool useDiag,
                        int stride, double skyBias) {
        const auto& pairList = useDiag ? diagPairs[typeIdx] : basePairs[typeIdx];
        int numRows = (int)edge.size();

        auto evalSkyline = [&](const SlabVariant& sv, double& outX, int& outRow, double& outCost) -> bool {
            if (sv.w > prob.L - 2.0 * EDGE_PAD || sv.h > prob.W - 2.0 * EDGE_PAD) return false;
            int maxRow = (int)std::floor(((double)prob.W - 2.0 * EDGE_PAD - sv.h) / SLAB_PITCH);
            int ns = (int)sv.left.size();
            bool found = false;
            double bestCost = 1e18;
            double bestX = 0.0;
            int bestRow = 0;

            for (int row = 0; row <= maxRow; row += stride) {
                if (row + ns > numRows) break;
                double x = EDGE_PAD;
                double sumEdge = 0.0;
                int activeCnt = 0;
                for (int s = 0; s < ns; ++s) {
                    if (sv.bands[s].empty()) continue;
                    double e = edge[row + s];
                    x = std::max(x, e + SLAB_GAP - sv.left[s]);
                    sumEdge += std::max(0.0, e);
                    activeCnt++;
                }
                if (x + sv.w > prob.L - EDGE_PAD) continue;
                double avgEdge = activeCnt > 0 ? (sumEdge / activeCnt) : 0.0;
                // Roughness + waste + contact reward (prevents jagged stairways!)
                double rough = x + sv.w + skyBias * (x - avgEdge);
                double waste = 0.0;
                int contact = 0;
                for (int s = 0; s < ns; ++s) {
                    if (sv.bands[s].empty()) continue;
                    double sp = (x + sv.left[s]) - (edge[row + s] + SLAB_GAP);
                    if (sp < 3.0) contact++;
                    if (sp > 0.0) waste += sp * (sp < 20.0 ? 1.4 : 1.0);
                }
                double cost = rough + (activeCnt > 0 ? (1.1 * waste - 12.0 * contact) / activeCnt : 0.0) + 1e-4 * row;
                if (cost < bestCost) {
                    bestCost = cost;
                    bestX = x;
                    bestRow = row;
                    found = true;
                }
            }
            if (!found) return false;
            outX = bestX;
            outRow = bestRow;
            outCost = bestCost;
            return true;
        };

        // Try interlocked pairs first if enabled & >= 2 copies left
        if (usePairs && remainingCopies >= 2 && !pairList.empty()) {
            int bestPi = -1;
            double bestX = 0.0, bestCost = 1e18;
            int bestRow = 0;
            for (size_t pi = 0; pi < pairList.size(); ++pi) {
                double px, pcost;
                int prow;
                if (evalSkyline(pairList[pi].combined, px, prow, pcost)) {
                    if (pcost < bestCost) {
                        bestCost = pcost;
                        bestX = px;
                        bestRow = prow;
                        bestPi = (int)pi;
                    }
                }
            }
            if (bestPi >= 0) {
                const auto& pv = pairList[bestPi];
                const auto& comb = pv.combined;
                for (size_t s = 0; s < comb.right.size(); ++s) {
                    if (!comb.bands[s].empty()) {
                        edge[bestRow + s] = std::max(edge[bestRow + s], bestX + comb.right[s]);
                    }
                }
                addLiveItem(st, typeIdx, pv.varA, bestX + pv.offXA, bestRow + pv.offRowA);
                addLiveItem(st, typeIdx, pv.varB, bestX + pv.offXB, bestRow + pv.offRowB);
                stats.pairPlacements++;
                return true;
            }
        }

        // Fallback to best single orientation on skyline
        int bestVi = -1;
        double bestX = 0.0, bestCost = 1e18;
        int bestRow = 0;
        for (int vi : varList) {
            double sx, scost;
            int srow;
            if (evalSkyline(allVars[typeIdx][vi], sx, srow, scost)) {
                if (scost < bestCost) {
                    bestCost = scost;
                    bestX = sx;
                    bestRow = srow;
                    bestVi = vi;
                }
            }
        }
        if (bestVi < 0) return false;
        const auto& sv = allVars[typeIdx][bestVi];
        for (size_t s = 0; s < sv.right.size(); ++s) {
            if (!sv.bands[s].empty()) {
                edge[bestRow + s] = std::max(edge[bestRow + s], bestX + sv.right[s]);
            }
        }
        addLiveItem(st, typeIdx, bestVi, bestX, bestRow);
        return true;
    }

    // Synchronized Frontier Eviction across hierarchy[0 .. stageIdx] down to newTargetN sets.
    // Returns minimum x among evicted items so monotonic row hints can be clamped safely instead of zeroed!
    double evictOneFrontierSlice(HFPRState& st, const std::vector<int>& hierarchy, int stageIdx, int newTargetN) {
        stats.evictions++;
        double minEvictedX = (double)prob.L;
        for (int h = 0; h <= stageIdx; ++h) {
            int ti = hierarchy[h];
            int targetCount = newTargetN * prob.pieces[ti].quantity;
            int needRemove = st.typeCounts[ti] - targetCount;
            if (needRemove <= 0) continue;

            std::vector<std::pair<double, int>> cands;
            for (const auto& it : st.items) {
                if (it.typeIdx == ti) {
                    double rightEdge = it.x + allVars[ti][it.varIdx].w;
                    cands.push_back({rightEdge, it.uid});
                }
            }
            std::sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) {
                return a.first > b.first;
            });

            int removed = 0;
            for (const auto& c : cands) {
                if (removed >= needRemove) break;
                for (size_t i = 0; i < st.items.size(); ++i) {
                    if (st.items[i].uid == c.second) {
                        minEvictedX = std::min(minEvictedX, st.items[i].x);
                        removeLiveItemByIndex(st, i);
                        removed++;
                        break;
                    }
                }
            }
        }
        st.grid.recomputeActiveMaxX();
        return minEvictedX;
    }

    // Phase 3 Rearrange: Fast Rightmost Frontier Compaction (using compact extVarIdx/fineVarIdx!)
    void rearrangeState(HFPRState& st, int maxPieces, int ruinPasses,
                        const std::chrono::steady_clock::time_point& deadline, std::mt19937& rng) {
        stats.rearrangePasses++;
        if (st.items.empty()) return;

        // A. Pull rightmost frontier pieces leftward using extVarIdx (fast <= 10 orientations!)
        std::vector<int> uids;
        {
            std::vector<std::pair<double, int>> ranked;
            ranked.reserve(st.items.size());
            for (const auto& it : st.items) {
                ranked.push_back({it.x + allVars[it.typeIdx][it.varIdx].w, it.uid});
            }
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            int take = std::min((int)ranked.size(), maxPieces);
            for (int i = 0; i < take; ++i) uids.push_back(ranked[i].second);
        }

        for (int uid : uids) {
            if (std::chrono::steady_clock::now() >= deadline) break;
            size_t pos = st.items.size();
            for (size_t i = 0; i < st.items.size(); ++i) {
                if (st.items[i].uid == uid) { pos = i; break; }
            }
            if (pos == st.items.size()) continue;
            LiveItem orig = st.items[pos];
            double origRight = orig.x + allVars[orig.typeIdx][orig.varIdx].w;
            removeLiveItemByIndex(st, pos);

            auto res = st.grid.probeVariants(allVars[orig.typeIdx], extVarIdx[orig.typeIdx], 2,
                                             origRight - 0.05, 0, 1e-4, nullptr);
            if (res.found && res.x + allVars[orig.typeIdx][res.varIdx].w < origRight - 0.05) {
                addLiveItem(st, orig.typeIdx, res.varIdx, res.x, res.row, res.regret);
                stats.compactionMoves++;
            } else {
                addLiveItem(st, orig.typeIdx, orig.varIdx, orig.x, orig.row, orig.regret);
            }
        }
        st.grid.recomputeActiveMaxX();

        // B. Zero-Copy Frontier Ruin-and-Recreate (repack rightmost batch together without cloning grid!)
        for (int pass = 0; pass < ruinPasses; ++pass) {
            if (std::chrono::steady_clock::now() >= deadline) break;
            double beforeMaxX = st.grid.activeMaxX;
            int ruinSize = std::min((int)st.items.size(), 4 + (int)(rng() % 5));
            std::vector<std::pair<double, int>> ranked;
            ranked.reserve(st.items.size());
            for (const auto& it : st.items) {
                double rx = it.x + allVars[it.typeIdx][it.varIdx].w + (double)(rng() % 140);
                ranked.push_back({rx, it.uid});
            }
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

            std::vector<LiveItem> savedOrig;
            savedOrig.reserve(ruinSize);
            std::vector<int> removedTypes;
            removedTypes.reserve(ruinSize);
            for (int i = 0; i < ruinSize; ++i) {
                int uid = ranked[i].second;
                for (size_t k = 0; k < st.items.size(); ++k) {
                    if (st.items[k].uid == uid) {
                        savedOrig.push_back(st.items[k]);
                        removedTypes.push_back(st.items[k].typeIdx);
                        removeLiveItemByIndex(st, k);
                        break;
                    }
                }
            }
            std::sort(removedTypes.begin(), removedTypes.end(), [&](int a, int b) {
                return prob.pieces[a].area > prob.pieces[b].area;
            });

            std::vector<int> addedUids;
            addedUids.reserve(ruinSize);
            bool allBack = true;
            for (int ti : removedTypes) {
                if (std::chrono::steady_clock::now() >= deadline) { allBack = false; break; }
                auto res = st.grid.probeVariants(allVars[ti], extVarIdx[ti], 2, beforeMaxX, 0, 1e-4, nullptr);
                if (!res.found) { allBack = false; break; }
                int newUid = st.nextUid;
                addLiveItem(st, ti, res.varIdx, res.x, res.row, res.regret);
                addedUids.push_back(newUid);
            }
            bool improved = false;
            if (allBack) {
                st.grid.recomputeActiveMaxX();
                if (st.grid.activeMaxX < beforeMaxX - 0.5) {
                    improved = true;
                    stats.compactionMoves += ruinSize;
                }
            }
            if (!improved) {
                // Undo in-place: remove addedUids and restore savedOrig
                for (int uid : addedUids) {
                    for (size_t k = 0; k < st.items.size(); ++k) {
                        if (st.items[k].uid == uid) {
                            removeLiveItemByIndex(st, k);
                            break;
                        }
                    }
                }
                for (const auto& orig : savedOrig) {
                    addLiveItem(st, orig.typeIdx, orig.varIdx, orig.x, orig.row, orig.regret);
                }
                st.grid.activeMaxX = beforeMaxX;
            }
        }
    }

    // Phase 3 Upward Re-Insertion Probe: try inserting 1 full slice across hierarchy[0 .. stageIdx]
    bool tryUpwardReinsert(HFPRState& st, const std::vector<int>& hierarchy, int stageIdx,
                           int costMode, const std::chrono::steady_clock::time_point& deadline) {
        stats.upwardProbes++;
        double sliceEffArea = 0.0, placedArea = 0.0;
        for (int h = 0; h <= stageIdx; ++h) {
            int ti = hierarchy[h];
            sliceEffArea += prob.pieces[ti].effArea * prob.pieces[ti].quantity;
            placedArea += prob.pieces[ti].area * st.typeCounts[ti];
        }
        if (placedArea + sliceEffArea > (double)prob.L * prob.W * 1.01) return false;

        HFPRState trial = st;
        for (int h = 0; h <= stageIdx; ++h) {
            int ti = hierarchy[h];
            int q = prob.pieces[ti].quantity;
            for (int c = 0; c < q; ++c) {
                if (std::chrono::steady_clock::now() >= deadline) return false;
                if (!placeSingle(trial, ti, extVarIdx[ti], 2, (double)prob.L, costMode, nullptr)) {
                    if (!placeSingle(trial, ti, fineVarIdx[ti], 1, (double)prob.L, costMode, nullptr)) {
                        return false;
                    }
                }
            }
        }
        trial.grid.recomputeActiveMaxX();
        st = std::move(trial);
        stats.upwardGains++;
        return true;
    }

    // ======================== Core 4-Phase HFPR Algorithm ========================

    template <typename CommitFn>
    int runFourPhaseHFPR(HFPRState& st,
                         const std::vector<int>& hierarchy,
                         int initN,
                         int costMode,
                         int seedMode,
                         bool usePairs,
                         bool useDiag,
                         int baseStride,
                         double skyBias,
                         const std::chrono::steady_clock::time_point& deadline,
                         std::mt19937& rng,
                         int currentBestN,
                         CommitFn&& tryCommit) {
        int K = (int)hierarchy.size();
        if (K == 0 || initN <= 0) return 0;

        auto expired = [&]() { return std::chrono::steady_clock::now() >= deadline; };
        auto getFastVars = [&](int ti) -> const std::vector<int>& {
            return useDiag ? diagVarIdx[ti] : baseVarIdx[ti];
        };

        // ---------- PHASE 1: Seed N_init set-slices of largest piece type P_1 ----------
        int t0 = hierarchy[0];
        int q0 = prob.pieces[t0].quantity;
        int targetCopies0 = initN * q0;

        // Track skyline edge if seedMode != 1 (also reusable for major layers!)
        std::vector<double> skyEdge(st.grid.numRows, -SLAB_GAP);

        if (seedMode == 0 || seedMode == 2) {
            while (st.typeCounts[t0] < targetCopies0 && !expired()) {
                int rem = targetCopies0 - st.typeCounts[t0];
                bool ok = placeOnSkyline(st, skyEdge, t0, rem, getFastVars(t0),
                                         usePairs && (seedMode == 0), useDiag, baseStride, skyBias);
                if (!ok) {
                    // Try hole-filling into DynamicSlabGrid before stopping Phase 1
                    ok = placeSingle(st, t0, extVarIdx[t0], 2, (double)prob.L, costMode, nullptr);
                    if (!ok) break;
                }
            }
        } else {
            std::vector<std::vector<double>> hints0(allVars[t0].size(), std::vector<double>(st.grid.numRows, EDGE_PAD));
            while (st.typeCounts[t0] < targetCopies0 && !expired()) {
                if (!placeSingle(st, t0, getFastVars(t0), baseStride, (double)prob.L, costMode, &hints0)) {
                    if (!placeSingle(st, t0, extVarIdx[t0], 2, (double)prob.L, costMode, nullptr)) break;
                }
            }
        }

        int curN = st.typeCounts[t0] / q0;
        if (st.typeCounts[t0] > curN * q0) {
            evictOneFrontierSlice(st, hierarchy, 0, curN);
        }
        stats.phase1SeededN = curN;
        if (curN <= 0) return 0;

        // ---------- PHASE 1B: First-Set Anchor (Anytime validity: guarantee >= 1 complete set early!) ----------
        if (currentBestN == 0 && K > 1) {
            while (curN >= 1 && !expired()) {
                HFPRState anchorTrial = st;
                bool anchored = true;
                for (int h = 1; h < K; ++h) {
                    int ti = hierarchy[h];
                    for (int c = 0; c < prob.pieces[ti].quantity; ++c) {
                        if (!placeSingle(anchorTrial, ti, baseVarIdx[ti], 2, (double)prob.L, 0, nullptr)) {
                            if (!placeSingle(anchorTrial, ti, extVarIdx[ti], 2, (double)prob.L, 0, nullptr)) {
                                anchored = false;
                                break;
                            }
                        }
                    }
                    if (!anchored) break;
                }
                if (anchored) {
                    HFPRState oneSet = anchorTrial;
                    evictOneFrontierSlice(oneSet, hierarchy, 0, 1);
                    tryCommit(oneSet, 1, "HFPR-Phase1-FirstSetAnchor");
                    break;
                } else {
                    curN--;
                    if (curN <= 0) return 0;
                    evictOneFrontierSlice(st, hierarchy, 0, curN);
                }
            }
        }

        // ---------- PHASE 2 & 3: Stage-by-Stage Balancing (k = 2 .. K), Fast Frontier Eviction, Rearrange & Upward Probe ----------
        auto syncSkylineFromGrid = [&]() {
            for (int r = 0; r < st.grid.numRows; ++r) {
                const auto& line = st.grid.grid[r];
                skyEdge[r] = line.empty() ? -SLAB_GAP : line.back().hi;
            }
        };

        for (int h = 1; h < K; ++h) {
            if (expired() || curN <= 0) return 0;
            int tk = hierarchy[h];
            int qk = prob.pieces[tk].quantity;
            const auto& vlist = getFastVars(tk);

            // Always rebuild skyEdge directly from live DynamicSlabGrid so skyline is NEVER stale!
            bool trySkyline = (seedMode == 0) && isMajorType[tk] && usePairs && !(useDiag ? diagPairs[tk] : basePairs[tk]).empty();
            if (trySkyline) syncSkylineFromGrid();

            std::vector<std::vector<double>> hintsK(allVars[tk].size(), std::vector<double>(st.grid.numRows, EDGE_PAD));
            int evictionsAtStage = 0;

            while (st.typeCounts[tk] < curN * qk && !expired()) {
                int rem = curN * qk - st.typeCounts[tk];
                bool ok = false;

                if (trySkyline && rem >= 2 && evictionsAtStage == 0) {
                    ok = placeOnSkyline(st, skyEdge, tk, rem, vlist, true, useDiag, baseStride, skyBias);
                    if (!ok) trySkyline = false;
                }
                if (!ok) {
                    trySkyline = false; // Once hole-filling starts, do not use skyline until resynced!
                    ok = placeSingle(st, tk, vlist, baseStride, (double)prob.L, costMode, &hintsK);
                }
                if (!ok) {
                    // Quick extended orientation check (<= 10 angles, stride 2) before evicting
                    ok = placeSingle(st, tk, extVarIdx[tk], 2, (double)prob.L, costMode, nullptr);
                }
                if (ok) continue;

                // Space ran out -> FAST Synchronized Frontier Eviction across P_1 .. P_{k-1}
                // Adaptive step if far from balanced (e.g. gap >= 4 sets), strictly 1-by-1 near boundary
                int placedSetsK = st.typeCounts[tk] / qk;
                int gapSets = curN - placedSetsK;
                int dropStep = (gapSets >= 6) ? std::max(1, gapSets / 3) : 1;
                curN -= dropStep;
                if (curN <= 0) return 0;
                double minEvictX = evictOneFrontierSlice(st, hierarchy, h, curN);
                evictionsAtStage += dropStep;
                trySkyline = false;

                // Clamp row hints back only to affected frontier region!
                for (size_t vi = 0; vi < hintsK.size(); ++vi) {
                    double clampX = std::max(EDGE_PAD, minEvictX - allVars[tk][vi].w - SLAB_GAP - 2.0);
                    for (double& hx : hintsK[vi]) hx = std::min(hx, clampX);
                }

                // Early abort in restart passes if curN already dropped below currentBestN
                if (currentBestN > 0 && curN < currentBestN) {
                    return 0;
                }
            }

            if (curN <= 0) return 0;
            if (st.typeCounts[tk] < curN * qk) return 0; // Timeout mid-stage -> incomplete

            // ---------- PHASE 3: Post-Stage Rearrange & Bounded Upward Re-Insertion Probe (n -> n + 1) ----------
            // Trigger AFTER stage k balances at curN (exact Proposal flow!)
            if (isMajorType[tk] || h == K - 1) {
                double beforeX = st.grid.activeMaxX;
                rearrangeState(st, (h == K - 1) ? 10 : 6, (h == K - 1) ? 2 : 1, deadline, rng);

                int maxProbes = (h == K - 1) ? 2 : 1;
                for (int pr = 0; pr < maxProbes && curN < prob.upperBound && !expired(); ++pr) {
                    if (pr > 0 && st.grid.activeMaxX >= beforeX - 0.5) break;
                    if (tryUpwardReinsert(st, hierarchy, h, costMode, deadline)) {
                        curN++;
                        beforeX = st.grid.activeMaxX;
                    } else {
                        break;
                    }
                }
            }
        }

        // Ensure all piece types have >= curN * quantity before returning
        for (int h = 0; h < K; ++h) {
            int ti = hierarchy[h];
            if (st.typeCounts[ti] < curN * prob.pieces[ti].quantity) return 0;
        }
        return curN;
    }

    // ======================== Phase 4: Global ALNS Rearrange + Regret-Ordered Fill (n -> n + 1) ========================

    bool tryGlobalUpwardExpand(HFPRState& st,
                               std::vector<int>& missing,
                               const std::vector<int>& hierarchy,
                               const std::chrono::steady_clock::time_point& deadline,
                               std::mt19937& rng,
                               double& outBestEnergy) {
        (void)hierarchy;
        auto expired = [&]() { return std::chrono::steady_clock::now() >= deadline; };

        auto energy = [&](const std::vector<int>& miss) {
            double missArea = 0.0;
            for (int ti : miss) missArea += prob.pieces[ti].area;
            return 0.65 * (missArea / std::max(1.0, prob.setArea)) +
                   0.35 * ((double)miss.size() / std::max(1, prob.totalQty));
        };

        // Regret-ordered hole-filling with per-call monotonic row hints (massive speedup for ALNS!)
        auto fillMissing = [&](HFPRState& work, std::vector<int>& todo, int stride, bool useFine) -> bool {
            std::sort(todo.begin(), todo.end(), [&](int a, int b) {
                return prob.pieces[a].area > prob.pieces[b].area;
            });
            std::vector<int> stillMissing;
            std::vector<bool> typeFailed(prob.pieces.size(), false);
            // Lazy per-type monotonic row hints (valid throughout fillMissing because we only ADD items!)
            std::vector<std::vector<std::vector<double>>> fillHints(prob.pieces.size());

            while (!todo.empty()) {
                if (expired()) return false;
                int evalCap = (todo.size() <= 6) ? 3 : 1;
                int winPos = -1;
                ProbeResult winRes;
                double bestRegret = -1.0;

                std::vector<bool> triedType(prob.pieces.size(), false);
                int triedCnt = 0;
                for (size_t j = 0; j < todo.size() && triedCnt < evalCap; ++j) {
                    int ti = todo[j];
                    if (typeFailed[ti] || triedType[ti]) continue;
                    triedType[ti] = true;
                    triedCnt++;
                    if (fillHints[ti].empty()) {
                        fillHints[ti].assign(allVars[ti].size(), std::vector<double>(work.grid.numRows, EDGE_PAD));
                    }
                    const auto& vlist = useFine ? fineVarIdx[ti] : extVarIdx[ti];
                    auto res = work.grid.probeVariants(allVars[ti], vlist, stride, (double)prob.L, 0, 1e-4, &fillHints[ti]);
                    if (!res.found) {
                        typeFailed[ti] = true;
                    } else if (winPos < 0 || res.regret > bestRegret) {
                        winPos = (int)j;
                        winRes = res;
                        bestRegret = res.regret;
                    }
                }
                if (winPos < 0) {
                    if (triedCnt == 0) {
                        stillMissing.insert(stillMissing.end(), todo.begin(), todo.end());
                        break;
                    }
                    continue;
                }
                int ti = todo[winPos];
                todo.erase(todo.begin() + winPos);
                addLiveItem(work, ti, winRes.varIdx, winRes.x, winRes.row, winRes.regret);
            }
            todo = std::move(stillMissing);
            return true;
        };

        if (!fillMissing(st, missing, 2, false)) {
            outBestEnergy = energy(missing);
            return false;
        }
        if (missing.empty()) {
            outBestEnergy = 0.0;
            return true;
        }

        double armCount[4] = {0, 0, 0, 0};
        double armReward[4] = {0, 0, 0, 0};
        HFPRState work = st, champ = st;
        std::vector<int> workMiss = missing, champMiss = missing;
        double workE = energy(workMiss), champE = workE;
        std::uniform_real_distribution<double> u01(0.0, 1.0);

        for (int iter = 0; iter < 14 && !workMiss.empty() && !expired(); ++iter) {
            int op = 0;
            double bestUcb = -1.0;
            for (int a = 0; a < 4; ++a) {
                double u = (armCount[a] < 1.0)
                    ? 1e9
                    : (armReward[a] / armCount[a] + std::sqrt(2.0 * std::log(iter + 2.0) / armCount[a]));
                if (u > bestUcb) { bestUcb = u; op = a; }
            }

            HFPRState trial = work;
            std::vector<int> trialMiss = workMiss;
            if (trial.items.empty()) break;

            int pivotIdx = (int)(rng() % trial.items.size());
            double pivX = trial.items[pivotIdx].x;
            double pivY = trial.items[pivotIdx].row * SLAB_PITCH;

            int focusTi = trialMiss[0];
            double fw = allVars[focusTi][0].w, fh = allVars[focusTi][0].h;
            double tx = std::max(0.0, (double)prob.L - fw - u01(rng) * prob.L * 0.35);
            double ty = u01(rng) * std::max(0.0, (double)prob.W - fh);

            std::vector<std::pair<double, int>> ranked;
            ranked.reserve(trial.items.size());
            for (const auto& it : trial.items) {
                const auto& sv = allVars[it.typeIdx][it.varIdx];
                double iy = it.row * SLAB_PITCH;
                double k = 0.0;
                if (op == 0) k = (double)prob.L - (it.x + sv.w) + u01(rng) * 120.0;
                else if (op == 1) k = std::hypot(it.x - pivX, iy - pivY);
                else if (op == 2) k = prob.pieces[it.typeIdx].area * (0.1 + u01(rng));
                else {
                    double dx = std::max({0.0, tx - (it.x + sv.w), it.x - (tx + fw)});
                    double dy = std::max({0.0, ty - (iy + sv.h), iy - (ty + fh)});
                    k = std::hypot(dx, dy) + u01(rng) * 15.0;
                }
                ranked.push_back({k, it.uid});
            }
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

            int removeN = std::min((int)trial.items.size(),
                (iter < 6) ? (3 + (int)(rng() % 5)) : (7 + (int)(rng() % 8)));
            for (int r = 0; r < removeN; ++r) {
                int uid = ranked[r].second;
                for (size_t i = 0; i < trial.items.size(); ++i) {
                    if (trial.items[i].uid == uid) {
                        trialMiss.push_back(trial.items[i].typeIdx);
                        removeLiveItemByIndex(trial, i);
                        break;
                    }
                }
            }

            if (!fillMissing(trial, trialMiss, (iter % 2 == 0) ? 2 : 1, iter >= 6)) break;

            double nextE = energy(trialMiss);
            double temp = 0.15 * std::pow(0.02, (double)iter / 13.0);
            stats.alnsRounds++;
            armCount[op] += 1.0;
            if (workE > 1e-9) armReward[op] += std::max(0.0, 1.0 - nextE / workE);

            if (trialMiss.empty()) {
                stats.alnsAccepted++;
                trial.grid.recomputeActiveMaxX();
                st = std::move(trial);
                missing.clear();
                outBestEnergy = 0.0;
                return true;
            }
            if (nextE <= workE || u01(rng) < std::exp((workE - nextE) / temp)) {
                stats.alnsAccepted++;
                work = std::move(trial);
                workMiss = std::move(trialMiss);
                workE = nextE;
                if (workE < champE) {
                    champ = work;
                    champMiss = workMiss;
                    champE = workE;
                }
            }
        }
        st = std::move(champ);
        missing = std::move(champMiss);
        outBestEnergy = champE;
        return false;
    }

    std::vector<PlacementOut> exportPlacements(const HFPRState& st, int n) const {
        std::vector<PlacementOut> out;
        if (n <= 0) return out;
        out.reserve((size_t)n * prob.totalQty);

        std::vector<std::vector<const LiveItem*>> byType(prob.pieces.size());
        for (const auto& it : st.items) byType[it.typeIdx].push_back(&it);

        for (size_t ti = 0; ti < prob.pieces.size(); ++ti) {
            int q = prob.pieces[ti].quantity;
            int need = n * q;
            if ((int)byType[ti].size() < need) return {};
            std::sort(byType[ti].begin(), byType[ti].end(), [](const LiveItem* a, const LiveItem* b) {
                return a->x < b->x;
            });
            for (int i = 0; i < need; ++i) {
                const LiveItem* it = byType[ti][i];
                const auto& sv = allVars[ti][it->varIdx];
                PlacementOut po;
                po.setId = (i / q) + 1;
                po.typeIdx = (int)ti;
                po.angle = sv.angle;
                po.tx = it->x - sv.minX;
                po.ty = (it->row * SLAB_PITCH + EDGE_PAD) - sv.minY;
                out.push_back(po);
            }
        }
        return out;
    }
};

} // namespace hfpr
