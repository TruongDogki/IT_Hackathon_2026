#pragma once

#include "geometry.hpp"
#include "slab_index.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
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
    double bboxLoss = 1e18;
};

struct LiveItem {
    int uid = 0;
    int typeIdx = 0;
    int varIdx = 0;
    double x = 0.0;
    double y = 0.0;       // Exact continuous minY on fabric (for discrete items: row * SLAB_PITCH + EDGE_PAD)
    int row = 0;
    int rMin = 0, rMax = 0;
    double regret = 0.0;
};

struct HFPRStats {
    int phase1SeededN = 0;
    int blockStrategyN = 0;
    int importedN = 0;
    int evictions = 0;
    int rearrangePasses = 0;
    int compactionMoves = 0;
    int continuousShifts = 0;
    double continuousGainMm = 0.0;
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

struct WarmNear {
    int targetN = 0;
    std::vector<PlacementOut> placed;
    std::vector<int> missing;
};

class HFPRSolver {
public:
    const Problem& prob;
    std::vector<std::vector<SlabVariant>> allVars;
    std::vector<std::vector<int>> baseVarIdx;       // 4 cardinals (1 for circle)
    std::vector<std::vector<int>> extVarIdx;        // cardinals + longest-edge + min-bbox (<= 12)
    std::vector<std::vector<int>> diagVarIdx;       // ALL 4 cardinals ±3, ±6, ±9 (28 angles!)
    std::vector<std::vector<int>> fineVarIdx;       // ext + ±2 deg micro-tilts
    std::vector<int> baseVarCount;                  // baseline allVars count before extra Calipers angles
    std::vector<std::vector<int>> calMotifVarIdx;   // focused Calipers motif orientations (cardinals + longest-edge + calAngles[0..2] x4)

    struct MotifPart {
        int ti = 0;
        int vi = 0;
        double x = 0.0;
        int row = 0;
    };
    struct Motif {
        std::vector<MotifPart> parts;
        std::vector<double> left;
        std::vector<double> right;
        std::vector<uint8_t> nonEmpty;
        double w = 0.0, h = 0.0, area = 0.0, step = 1.0, cost = 1e18;
        std::vector<std::pair<int, int>> need;
    };

    std::vector<bool> isMajorType;
    std::vector<bool> isLongStrip;                  // aspect ratio >= 7:1 (deferred to edge/gap fill!)
    std::vector<std::vector<PairVariant>> basePairs;
    std::vector<std::vector<PairVariant>> diagPairs;
    bool diagPairsBuilt = false;

    std::vector<std::vector<Motif>> unitMotifCache;
    std::vector<std::vector<Motif>> unitMotifCacheCal;
    std::unordered_map<uint64_t, std::vector<Motif>> motifLibCache;
    std::unordered_map<uint64_t, bool> periodicTried;

    HFPRStats stats;
    bool verboseTrace = false;

    explicit HFPRSolver(const Problem& p, bool trace = false)
        : prob(p), verboseTrace(trace) {
        identifyPieceRoles();
        preprocessOrientations();
        buildSamePairs(false);
    }

    using GainCallback = std::function<void(int, const std::string&, const std::vector<PlacementOut>&, const HFPRStats&, double)>;
    using ProgressCallback = std::function<void(int, const HFPRStats&, double)>;

    std::vector<PlacementOut> solve(double timeBudgetSec, int& outBestN, uint32_t seed = 42,
                                    const GainCallback& onGain = nullptr,
                                    const ProgressCallback& onProgress = nullptr,
                                    std::atomic<bool>* cancelFlag = nullptr,
                                    const std::vector<PlacementOut>* warm = nullptr, int warmN = 0,
                                    const WarmNear* warmNear = nullptr,
                                    bool polishOnly = false,
                                    const std::vector<PlacementOut>* warmAlt = nullptr) {
        using Clock = std::chrono::steady_clock;
        auto startTime = Clock::now();
        double safeBudget = std::max(0.1, std::min(3600.0, timeBudgetSec));
        Clock::time_point deadline = startTime + std::chrono::milliseconds((long long)(safeBudget * 1000.0));

        auto expired = [&]() {
            if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) return true;
            return Clock::now() >= deadline;
        };
        auto elapsedSec = [&]() {
            return std::chrono::duration<double>(Clock::now() - startTime).count();
        };
        double lastProgressSec = 0.0;
        auto maybeProgress = [&](int attempt) {
            if (!onProgress) return;
            double now = elapsedSec();
            if (now - lastProgressSec >= 0.25) {
                lastProgressSec = now;
                onProgress(attempt, stats, now);
            }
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
            if (onGain) {
                onGain(n, std::string(tag), bestPlacements, stats, elapsedSec());
            }
            return true;
        };

        // Helper to import world placements into an HFPRState
        auto importWorldLayout = [&](const std::vector<PlacementOut>& src, HFPRState& dst,
                                     const Clock::time_point& lim) -> bool {
            dst = HFPRState(prob.L, prob.W, (int)prob.pieces.size());
            for (const auto& p : src) {
                if (Clock::now() >= lim || expired()) return false;
                auto& views = allVars.at(p.typeIdx);
                int vi = 0;
                while (vi < (int)views.size() &&
                       std::abs(std::remainder(views[vi].angle - p.angle, 2 * PI)) > 1e-10) ++vi;
                if (vi == (int)views.size())
                    views.push_back(buildSlabVariant(prob.pieces[p.typeIdx], p.angle, vi));
                addContinuousItem(dst, p.typeIdx, vi, p.tx + views[vi].minX, p.ty + views[vi].minY);
            }
            return dst.items.size() == src.size();
        };

        // Rebuild the spatial index from world coordinates, never from V4 row indices.
        if (warm && warmN > 0 && warm->size() == size_t(warmN * prob.totalQty)) {
            HFPRState imported;
            if (importWorldLayout(*warm, imported, deadline) && tryCommit(imported, warmN, "V5-Import")) {
                stats.importedN = warmN;
                bool hasCirc = false;
                for (const auto& pt : prob.pieces) if (pt.isCircle) hasCirc = true;

                // Step 1: Fast GLS rescue on V4+'s best n+1 near-miss
                if (warmNear && warmNear->targetN == outBestN + 1 &&
                    !warmNear->missing.empty() && warmNear->missing.size() <= 5 && !expired()) {
                    auto nearDl = std::min(deadline, Clock::now() + std::chrono::milliseconds(polishOnly ? 120 : 90));
                    HFPRState nst;
                    if (importWorldLayout(warmNear->placed, nst, nearDl) && Clock::now() < nearDl && !expired()) {
                        auto nCompDl = std::min(nearDl, Clock::now() + std::chrono::milliseconds(35));
                        exactContinuousCompact(nst, nCompDl, true);
                        std::vector<int> remMiss;
                        for (int ti : warmNear->missing) {
                            if (Clock::now() >= nearDl || expired() ||
                                !placeSingle(nst, ti, extVarIdx[ti], 1, (double)prob.L, isLongStrip[ti] ? 1 : 0, nullptr)) {
                                remMiss.push_back(ti);
                            }
                        }
                        bool solved = remMiss.empty();
                        if (!solved && remMiss.size() <= 5 && Clock::now() < nearDl && !expired()) {
                            solved = glsSeparationExpand(nst, remMiss, false, nearDl, rng);
                        }
                        if (solved) tryCommit(nst, warmNear->targetN, "V5-Expand");
                    }
                }

                // Step 2: Polish/Expand the imported layout (in polishOnly mode, spend FULL remaining budget
                // polishing BOTH the global champion AND tied runner-up layout with multi-round Compaction+ALNS+GLS+Tail!)
                auto polishOneLayout = [&](HFPRState baseSt, int curN, const Clock::time_point& pLim, int roundIdx) -> bool {
                    auto compDl = std::min(pLim, Clock::now() + std::chrono::milliseconds(polishOnly ? 110 : 85));
                    auto gain = exactContinuousCompact(baseSt, compDl, true);
                    if (verifySolution(prob, exportPlacements(baseSt, curN), curN)) {
                        stats.continuousGainMm += std::max(0.0, gain);
                        if (curN == outBestN) bestLiveState = baseSt;
                    }
                    HFPRState work = baseSt;
                    auto order = buildHierarchy(roundIdx % 3, true, roundIdx > 0, rng);
                    std::vector<int> missing;
                    for (int t : order) missing.insert(missing.end(), prob.pieces[t].quantity, t);
                    double energy = 1e18;
                    auto expDl = std::min(pLim, Clock::now() + std::chrono::milliseconds(polishOnly ? 440 : 340));
                    if (Clock::now() < expDl && !expired() &&
                        tryGlobalUpwardExpand(work, missing, order, expDl, rng, energy)) {
                        if (tryCommit(work, curN + 1, "V5-Expand")) return true;
                    }
                    if (!missing.empty() && missing.size() <= 6 && Clock::now() < pLim && !expired()) {
                        auto glsDl = std::min(pLim, Clock::now() + std::chrono::milliseconds(polishOnly ? 170 : 130));
                        HFPRState gw = work;
                        if (glsSeparationExpand(gw, missing, false, glsDl, rng)) {
                            if (tryCommit(gw, curN + 1, "V5-Expand")) return true;
                        }
                    }
                    if (!hasCirc && Clock::now() < pLim && !expired()) {
                        double sw = (roundIdx % 2 == 0) ? 1050.0 : 1450.0;
                        auto twDl = std::min(pLim, Clock::now() + std::chrono::milliseconds(polishOnly ? 180 : 140));
                        HFPRState tw = baseSt;
                        if (tailRebuildExpand(tw, order, sw, twDl, rng)) {
                            if (tryCommit(tw, curN + 1, "V5-Expand")) return true;
                        }
                    }
                    if (!hasCirc && prob.totalQty <= 8 && baseSt.items.size() <= 450 &&
                        Clock::now() < pLim && !expired()) {
                        auto shDl = std::min(pLim, Clock::now() + std::chrono::milliseconds(polishOnly ? 170 : 140));
                        HFPRState sw = baseSt;
                        std::vector<int> fullSet;
                        for (int t : order) fullSet.insert(fullSet.end(), prob.pieces[t].quantity, t);
                        if (glsSeparationExpand(sw, fullSet, true, shDl, rng)) {
                            if (tryCommit(sw, curN + 1, "V5-Expand")) return true;
                        }
                    }
                    return false;
                };

                auto until = polishOnly
                    ? deadline
                    : std::min(deadline, Clock::now() + std::chrono::milliseconds(
                          std::min(780, std::max(240, int(safeBudget * 195)))));
                int roundIdx = 0;
                bool triedAlt = false;
                while (!expired() && Clock::now() < until && outBestN < prob.upperBound) {
                    int curN = outBestN;
                    auto sliceLim = (polishOnly && warmAlt && !triedAlt && warmAlt->size() == size_t(curN * prob.totalQty))
                        ? std::min(until, Clock::now() + std::chrono::milliseconds(
                              std::max<long long>(350, std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count() * 58 / 100)))
                        : until;
                    bool gained = polishOneLayout(bestLiveState, curN, sliceLim, roundIdx++);
                    if (!gained && polishOnly && warmAlt && !triedAlt &&
                        warmAlt->size() == size_t(curN * prob.totalQty) && !expired() && Clock::now() < until) {
                        triedAlt = true;
                        HFPRState altSt;
                        if (importWorldLayout(*warmAlt, altSt, until)) {
                            gained = polishOneLayout(altSt, curN, until, roundIdx++);
                        }
                    }
                    if (!gained && !polishOnly) break;
                    if (!gained && polishOnly && roundIdx >= 6) break;
                }
                if (polishOnly) return bestPlacements;
            }
        }

        // ---- STRATEGY 0: Block Strategy ----
        // Sub-mode A: Interlocking 1/2-set Macro-Tile Tiling + Border Fill
        // Sub-mode B: Hexagonal Honeycomb Circle Lattice + Homogeneous Polygon Zones (when circles present)
        if (!expired()) {
            HFPRState blockSt(prob.L, prob.W, (int)prob.pieces.size());
            auto blockDeadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(250));
            int blockN = runBlockStrategy(blockSt, blockDeadline, rng);
            stats.blockStrategyN = blockN;
            if (blockN > outBestN) {
                tryCommit(blockSt, blockN, "HFPR-BlockStrategy");
            }
        }

        // Sub-mode C: Block Strategy — Periodic Lane Motif Tiling (AA/AB/BA/ABA/BAB + Concave Spoon-Nesting!)
        // + Leftward Difference-Constraint Compaction!
        bool hasAnyCircles = false;
        for (const auto& pt : prob.pieces) if (pt.isCircle) hasAnyCircles = true;
        static const int periodicCfgOrder[12] = {0, 1, 6, 2, 7, 3, 8, 4, 9, 5, 10, 11};
        int periodicTrial = 0;
        if (!hasAnyCircles && prob.upperBound <= 120 && !expired() && outBestN < prob.upperBound) {
            long long pBudgetMs = std::min<long long>(6500, (long long)(safeBudget * 400.0));
            auto pDeadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(pBudgetMs));
            int jumpTarget = std::max(outBestN + 1, std::min(prob.upperBound, (int)std::floor(0.77 * prob.upperBound)));
            int failsAtTarget = 0;
            bool jumped = false;
            while (failsAtTarget < 12 && !expired() && Clock::now() < pDeadline && outBestN < prob.upperBound) {
                int targetN = (!jumped) ? jumpTarget : (outBestN + 1);
                jumped = true;
                if (targetN > prob.upperBound) break;
                int cfgId = periodicCfgOrder[periodicTrial % 12];
                periodicTrial++;
                HFPRState pSt(prob.L, prob.W, (int)prob.pieces.size());
                if (runPeriodicMotifTrial(targetN, cfgId, pSt, pDeadline, rng)) {
                    if (tryCommit(pSt, targetN, "HFPR-BlockStrategy-PeriodicMotif")) {
                        stats.blockStrategyN = std::max(stats.blockStrategyN, targetN);
                        failsAtTarget = 0;
                        // Immediately climb +1 using the same winning config first!
                        while (outBestN < prob.upperBound && !expired() && Clock::now() < pDeadline) {
                            HFPRState climbSt(prob.L, prob.W, (int)prob.pieces.size());
                            if (runPeriodicMotifTrial(outBestN + 1, cfgId, climbSt, pDeadline, rng)) {
                                if (tryCommit(climbSt, outBestN + 1, "HFPR-BlockStrategy-PeriodicMotif")) {
                                    stats.blockStrategyN = std::max(stats.blockStrategyN, outBestN);
                                    continue;
                                }
                            }
                            break;
                        }
                        continue;
                    }
                }
                failsAtTarget++;
                maybeProgress(periodicTrial);
            }
        }

        // Diverse HFPR configurations:
        // rankMode: 0=weighted(q*A), 1=unit(A), 2=hybrid, 3=jittered, 4=ascending-major (V3+ diagonal winner!)
        // seedMode: 0=skyline-pair, 1=slab, 2=beam-skyline-pair (width-4 beam!)
        struct Config {
            int rankMode;
            int costMode;
            int seedMode;
            bool usePairs;
            bool useDiag;
            bool deferStrips;
            int stride;
            double skyBias;
            const char* name;
        };
        const std::vector<Config> configs = {
            {0, 0, 0, true,  false, false, 2, 0.55, "HFPR-SkyPair-Weighted"},
            {4, 0, 2, true,  true,  true,  1, 2.00, "HFPR-BeamDiag-AscMajor-DeferStrip"},
            {1, 0, 0, true,  false, false, 2, 0.35, "HFPR-SkyPair-Unit"},
            {0, 0, 1, false, false, false, 2, 0.80, "HFPR-Slab-Right"},
            {0, 0, 2, true,  true,  true,  2, 1.25, "HFPR-BeamDiag-Weighted-DeferStrip"},
            {0, 0, 0, true,  false, true,  2, 0.50, "HFPR-SkyPair-Weighted-DeferStrip"},
            {1, 0, 2, true,  false, true,  2, 0.75, "HFPR-BeamPair-Unit"},
            {0, 1, 1, false, false, false, 2, 0.50, "HFPR-Slab-MinX"},
            {2, 0, 0, true,  false, false, 1, 0.75, "HFPR-Hybrid-Fine"},
            {3, 0, 2, true,  true,  true,  2, 1.50, "HFPR-BeamDiag-Jitter"},
            {3, 0, 0, true,  false, false, 2, 0.65, "HFPR-Jitter-Pair"},
        };

        struct PartialMem {
            HFPRState st;
            std::vector<int> missing;
            double energy = 1e18;
        };
        std::vector<PartialMem> nearMemory;
        int nearMemTargetN = 0;
        int lastCompactedN = -1;

        int passIdx = 0;
        while (!expired() && outBestN < prob.upperBound) {
            const Config& cfg = configs[passIdx % configs.size()];
            bool isJitter = (passIdx >= (int)configs.size()) || (cfg.rankMode == 3);
            if (cfg.useDiag && !diagPairsBuilt && !expired()) {
                buildSamePairs(true);
                diagPairsBuilt = true;
            }
            stats.globalRestarts++;

            std::vector<int> hierarchy = buildHierarchy(cfg.rankMode, cfg.deferStrips, isJitter, rng);
            int initN = (cfg.seedMode == 2 && outBestN > 0)
                ? std::min(prob.upperBound, outBestN + 1)
                : ((passIdx == 0 || outBestN < (int)(0.65 * prob.effUpperBound))
                    ? std::min(prob.effUpperBound, prob.upperBound)
                    : std::min(prob.upperBound, outBestN + 3));
            initN = std::max(initN, outBestN + 1);
            if (initN > prob.upperBound) initN = prob.upperBound;

            HFPRState state(prob.L, prob.W, (int)prob.pieces.size());
            int curN = 0;
            if (cfg.seedMode == 2) {
                HFPRState nearSt;
                std::vector<int> nearMiss;
                double nearE = 1e18;
                curN = runBeamHFPR(state, hierarchy, initN, cfg.useDiag, cfg.deferStrips,
                                   cfg.stride, cfg.skyBias, deadline, rng, outBestN, tryCommit,
                                   &nearSt, &nearMiss, &nearE);
                if (curN == 0 && !nearMiss.empty() && nearE < 0.85 && initN == outBestN + 1) {
                    if (nearMemTargetN != initN) {
                        nearMemory.clear();
                        nearMemTargetN = initN;
                    }
                    nearMemory.push_back({std::move(nearSt), std::move(nearMiss), nearE});
                    std::sort(nearMemory.begin(), nearMemory.end(), [](const PartialMem& a, const PartialMem& b) {
                        return a.energy < b.energy;
                    });
                    if (nearMemory.size() > 3) nearMemory.resize(3);
                }
            } else {
                curN = runFourPhaseHFPR(state, hierarchy, initN, cfg.costMode, cfg.seedMode,
                                        cfg.usePairs, cfg.useDiag, cfg.deferStrips, cfg.stride, cfg.skyBias,
                                        deadline, rng, outBestN, tryCommit);
            }

            if (curN > outBestN) {
                if (tryCommit(state, curN, cfg.name) && cfg.seedMode == 2) {
                    // Immediately climb +1 with the winning Beam configuration!
                    while (outBestN < prob.upperBound && !expired()) {
                        HFPRState climbSt(prob.L, prob.W, (int)prob.pieces.size());
                        HFPRState nearSt;
                        std::vector<int> nearMiss;
                        double nearE = 1e18;
                        int nextN = runBeamHFPR(climbSt, hierarchy, outBestN + 1, cfg.useDiag, cfg.deferStrips,
                                                cfg.stride, cfg.skyBias, deadline, rng, outBestN, tryCommit,
                                                &nearSt, &nearMiss, &nearE);
                        if (nextN > outBestN && tryCommit(climbSt, nextN, cfg.name)) continue;
                        if (nextN == 0 && !nearMiss.empty() && nearE < 0.85) {
                            if (nearMemTargetN != outBestN + 1) {
                                nearMemory.clear();
                                nearMemTargetN = outBestN + 1;
                            }
                            nearMemory.push_back({std::move(nearSt), std::move(nearMiss), nearE});
                            std::sort(nearMemory.begin(), nearMemory.end(), [](const PartialMem& a, const PartialMem& b) {
                                return a.energy < b.energy;
                            });
                            if (nearMemory.size() > 3) nearMemory.resize(3);
                        }
                        break;
                    }
                }
            }

            // Also try remaining Periodic Lane Motif configs periodically (iter 6..11) on outBestN + 1!
            if (!hasAnyCircles && prob.upperBound <= 120 && passIdx >= 2 && (passIdx % 2 == 0)
                && periodicTrial < 12 && outBestN < prob.upperBound && !expired()) {
                auto pBurst = std::min(deadline, Clock::now() + std::chrono::milliseconds(450));
                HFPRState pSt(prob.L, prob.W, (int)prob.pieces.size());
                int tN = outBestN + 1;
                if (runPeriodicMotifTrial(tN, periodicCfgOrder[(periodicTrial++) % 12], pSt, pBurst, rng)) {
                    if (tryCommit(pSt, tN, "HFPR-BlockStrategy-PeriodicMotif")) {
                        nearMemory.clear();
                        nearMemTargetN = outBestN + 1;
                    }
                }
            }

            // ---- UPGRADE #2 + #4: Exact Continuous Vector Compaction + Multi-Direction Shake! ----
            // Runs once per newly reached bestN to remove 2mm slab slack and reclaim 50..250mm on right frontier!
            if (hasBestState && outBestN != lastCompactedN && outBestN < prob.upperBound && !expired()) {
                lastCompactedN = outBestN;
                auto compDeadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(300));
                HFPRState compacted = bestLiveState;
                double savedMm = exactContinuousCompact(compacted, compDeadline);
                if (savedMm > 1.0 && !expired()) {
                    // Verify compacted state is 100% valid, then immediately probe +1 complete set!
                    auto checkC = exportPlacements(compacted, outBestN);
                    if (verifySolution(prob, checkC, outBestN)) {
                        bestLiveState = compacted;
                        bestPlacements = std::move(checkC);
                        stats.continuousGainMm += savedMm;
                        if (verboseTrace) {
                            std::cerr << "[HFPR t=" << std::fixed << std::setprecision(3) << elapsedSec()
                                      << "s] Continuous Vector Compaction reclaimed " << std::setprecision(1)
                                      << savedMm << " mm (new maxX=" << compacted.grid.activeMaxX << ")\n";
                        }
                        // Try squeezing +1 set right after continuous compaction!
                        auto expDeadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(350));
                        HFPRState expSt = bestLiveState;
                        std::vector<int> expMiss;
                        for (int ti : hierarchy) {
                            for (int c = 0; c < prob.pieces[ti].quantity; ++c) expMiss.push_back(ti);
                        }
                        double outE = 1e18;
                        if (tryGlobalUpwardExpand(expSt, expMiss, hierarchy, expDeadline, rng, outE)) {
                            if (tryCommit(expSt, outBestN + 1, "HFPR-ContinuousCompact+Expand")) {
                                nearMemory.clear();
                                nearMemTargetN = outBestN + 1;
                            }
                        }
                    }
                }
            }

            // ---- PHASE 4: Global ALNS Rearrange + Upward Expansion (n_best -> n_best + 1) ----
            if (hasBestState && !expired() && outBestN < prob.upperBound) {
                int targetN = outBestN + 1;
                if (nearMemTargetN != targetN) {
                    nearMemory.clear();
                    nearMemTargetN = targetN;
                }

                auto burstMs = (passIdx < 3) ? 220 : 320;
                auto burstDeadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(burstMs));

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
                bool expanded = false;
                if (passIdx % 3 == 2 && !hasAnyCircles) {
                    HFPRState tw = bestLiveState;
                    double stripW = (passIdx % 6 == 2) ? 950.0 : 1350.0;
                    if (tailRebuildExpand(tw, hierarchy, stripW, burstDeadline, rng)) {
                        workState = std::move(tw);
                        expanded = true;
                    }
                }
                if (!expanded && !expired()) {
                    expanded = tryGlobalUpwardExpand(workState, workMiss, hierarchy, burstDeadline, rng, outEnergy);
                }
                if (!expanded && !workMiss.empty() && workMiss.size() <= 5 && !expired()) {
                    auto glsDl = std::min(deadline, Clock::now() + std::chrono::milliseconds(130));
                    HFPRState gw = workState;
                    if (glsSeparationExpand(gw, workMiss, false, glsDl, rng)) {
                        workState = std::move(gw);
                        workMiss.clear();
                        expanded = true;
                    }
                }
                if (!expanded && (passIdx % 4 == 3) && !hasAnyCircles &&
                    prob.totalQty <= 8 && bestLiveState.items.size() <= 450 && !expired()) {
                    auto shDl = std::min(deadline, Clock::now() + std::chrono::milliseconds(150));
                    HFPRState sw = bestLiveState;
                    std::vector<int> fullSet;
                    for (int ti : hierarchy) fullSet.insert(fullSet.end(), prob.pieces[ti].quantity, ti);
                    if (glsSeparationExpand(sw, fullSet, true, shDl, rng)) {
                        workState = std::move(sw);
                        workMiss.clear();
                        expanded = true;
                    }
                }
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
            maybeProgress(periodicTrial + passIdx);
        }

        return bestPlacements;
    }

private:
    void identifyPieceRoles() {
        size_t K = prob.pieces.size();
        isMajorType.assign(K, false);
        isLongStrip.assign(K, false);

        for (size_t ti = 0; ti < K; ++ti) {
            const auto& pt = prob.pieces[ti];
            if (!pt.isCircle) {
                double mn = std::min(pt.origW, pt.origH);
                double mx = std::max(pt.origW, pt.origH);
                if (mn > 0.1 && (mx / mn) >= 7.0) {
                    isLongStrip[ti] = true;
                }
            }
        }

        std::vector<int> order(K);
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return prob.pieces[a].area * prob.pieces[a].quantity > prob.pieces[b].area * prob.pieces[b].quantity;
        });
        double covered = 0.0;
        for (int ti : order) {
            if (covered < 0.92 * prob.setArea || prob.pieces[ti].maxDim > 0.55 * prob.W) {
                isMajorType[ti] = true;
            }
            covered += prob.pieces[ti].area * prob.pieces[ti].quantity;
        }
        if (!order.empty()) isMajorType[order[0]] = true;
    }

    // ======================== Phase 0: Full 4-Quadrant Tiered Orientations ========================

    void preprocessOrientations() {
        size_t K = prob.pieces.size();
        allVars.resize(K);
        baseVarIdx.resize(K);
        extVarIdx.resize(K);
        diagVarIdx.resize(K);
        fineVarIdx.resize(K);
        baseVarCount.assign(K, 0);
        calMotifVarIdx.resize(K);

        auto normRad = [](double r) {
            r = std::fmod(r, 2.0 * PI);
            if (r < 0.0) r += 2.0 * PI;
            return r;
        };
        const double minSep = 0.15 * PI / 180.0;

        for (size_t ti = 0; ti < K; ++ti) {
            const auto& pt = prob.pieces[ti];
            if (pt.isCircle) {
                allVars[ti].push_back(buildSlabVariant(pt, 0.0, 0));
                baseVarIdx[ti] = extVarIdx[ti] = diagVarIdx[ti] = fineVarIdx[ti] = calMotifVarIdx[ti] = {0};
                baseVarCount[ti] = 1;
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
                addUnique(calMotifVarIdx[ti], vid);
            }

            // 2. Longest-edge alignment -> ext, fine & calMotif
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
                addUnique(calMotifVarIdx[ti], vid);
            }

            // 3. Baseline 5-deg Min-bbox angle -> ext & fine (preserved 100% for baseline motif family!)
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

            // 4. FULL 4-QUADRANT Diagonal tilts (±3, ±6, ±9 around ALL 0, 90, 180, 270!)
            for (double dd : {-9.0, -6.0, -3.0, 3.0, 6.0, 9.0}) {
                for (int k = 0; k < 4; ++k) {
                    addUnique(diagVarIdx[ti], getOrAdd((dd + 90.0 * k) * PI / 180.0));
                }
            }

            // 5. Fine micro-tilts (±2 deg & ±6 deg around cardinals) -> fineVarIdx
            for (double fd : {-2.0, 2.0, -6.0, 6.0}) {
                for (int k = 0; k < 4; ++k) {
                    addUnique(fineVarIdx[ti], getOrAdd((fd + 90.0 * k) * PI / 180.0));
                }
            }
            baseVarCount[ti] = (int)allVars[ti].size();

            // 6. Exact Rotating Calipers (min-area, min-width, longest-hull-edge x 4 quadrants)
            // Kept separate from baseline unit motifs so baseline motifs have ZERO regression!
            auto calAngles = computeRotatingCalipersAngles(ov);
            for (size_t ci = 0; ci < calAngles.size(); ++ci) {
                for (int k = 0; k < 4; ++k) {
                    int vid = getOrAdd(calAngles[ci] + k * PI * 0.5);
                    addUnique(calMotifVarIdx[ti], vid);
                    if (ci == 0) addUnique(fineVarIdx[ti], vid);
                }
            }
        }
    }

    PairVariant makeCombinedPair(int typeA, int varA, int typeB, int varB,
                                 double dx, int dy, double loss, double gainRatio) const {
        const auto& A = allVars[typeA][varA];
        const auto& B = allVars[typeB][varB];
        PairVariant pv;
        pv.typeA = typeA; pv.typeB = typeB;
        pv.varA = varA; pv.varB = varB;
        pv.offXA = 0.0; pv.offXB = dx;
        pv.offRowA = std::max(0, -dy);
        pv.offRowB = std::max(0, dy);
        pv.gainRatio = gainRatio;
        pv.bboxLoss = loss;

        double combW = std::max(pv.offXA + A.w, pv.offXB + B.w);
        double combH = std::max(pv.offRowA * SLAB_PITCH + A.h, pv.offRowB * SLAB_PITCH + B.h);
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
        return pv;
    }

    void buildSamePairs(bool diagonalMode) {
        auto& targetVec = diagonalMode ? diagPairs : basePairs;
        targetVec.assign(prob.pieces.size(), {});

        for (size_t ti = 0; ti < prob.pieces.size(); ++ti) {
            const auto& pt = prob.pieces[ti];
            if (pt.isCircle || !isMajorType[ti]) continue;

            const auto& candVars = diagonalMode ? diagVarIdx[ti] : baseVarIdx[ti];
            struct RawPair { int va, vb; double dx; int dy; double loss, gainRatio, w, h; };
            std::vector<RawPair> bestCands;

            for (int va : candVars) {
                const auto& A = allVars[ti][va];
                if (A.w > prob.L - 2 * EDGE_PAD || A.h > prob.W - 2 * EDGE_PAD) continue;
                for (int vb : candVars) {
                    const auto& B = allVars[ti][vb];
                    if (B.w > prob.L - 2 * EDGE_PAD || B.h > prob.W - 2 * EDGE_PAD) continue;
                    if (diagonalMode) {
                        // Opposite (180 deg) or identical (0 deg) tilt within ±4° -> catches (87,264), (90,267) & keeps top-6 tight!
                        double adiff = std::fmod(std::fabs(A.angle - B.angle), PI);
                        if (adiff > 4.0 * PI / 180.0 && (PI - adiff) > 4.0 * PI / 180.0) continue;
                    }

                    int maxShift = (int)std::floor(std::min(A.h, B.h) / SLAB_PITCH * 0.65);
                    int step = std::max(1, maxShift / 14);
                    double bestLoss = 1e18;
                    RawPair bestRP{};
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
                            bestRP = {va, vb, dx, dy, loss, loss / std::max(1.0, A.w * A.h + B.w * B.h), combW, combH};
                        }
                    }
                    if (found) bestCands.push_back(bestRP);
                }
            }

            std::sort(bestCands.begin(), bestCands.end(), [](const RawPair& a, const RawPair& b) {
                return a.loss < b.loss;
            });

            // Keep the top 6 tightest pairs strictly by bounding-box area (loss = w * h),
            // never injecting loose high-waste pairs via artificial H/V quotas!
            int maxKeep = diagonalMode ? 6 : 5;
            for (const auto& rp : bestCands) {
                if ((int)targetVec[ti].size() >= maxKeep) break;
                bool dup = false;
                for (const auto& ex : targetVec[ti]) {
                    if (ex.varA == rp.va && ex.varB == rp.vb) { dup = true; break; }
                    if (!diagonalMode && std::fabs(ex.combined.w - rp.w) < 4.0 && std::fabs(ex.combined.h - rp.h) < 4.0) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                targetVec[ti].push_back(makeCombinedPair((int)ti, rp.va, (int)ti, rp.vb, rp.dx, rp.dy, rp.loss, rp.gainRatio));
            }
        }
    }

    std::vector<int> buildHierarchy(int rankMode, bool deferStrips, bool jitter, std::mt19937& rng) const {
        std::vector<int> order(prob.pieces.size());
        std::iota(order.begin(), order.end(), 0);
        std::uniform_real_distribution<double> udist(0.84, 1.16);

        if (rankMode == 4) {
            // Ascending-Major order: non-strip major pieces sorted ASCENDING by unit area,
            // then deferred long strips & small pieces descending by area!
            std::vector<int> majors, rest;
            for (int ti : order) {
                if (isMajorType[ti] && !(deferStrips && isLongStrip[ti])) majors.push_back(ti);
                else rest.push_back(ti);
            }
            std::sort(majors.begin(), majors.end(), [&](int a, int b) {
                return prob.pieces[a].area < prob.pieces[b].area;
            });
            std::sort(rest.begin(), rest.end(), [&](int a, int b) {
                return prob.pieces[a].area > prob.pieces[b].area;
            });
            majors.insert(majors.end(), rest.begin(), rest.end());
            return majors;
        }

        std::vector<double> key(prob.pieces.size());
        double minMajorKey = 1e18;
        for (size_t i = 0; i < prob.pieces.size(); ++i) {
            const auto& pt = prob.pieces[i];
            double base = 0.0;
            if (rankMode == 0 || rankMode == 3) base = pt.area * pt.quantity;
            else if (rankMode == 1) base = pt.area;
            else base = pt.area * pt.quantity * (1.0 + 0.35 * pt.maxDim / std::max(1.0, (double)prob.W));
            key[i] = jitter ? (base * udist(rng)) : base;
            if (isMajorType[i] && !isLongStrip[i]) minMajorKey = std::min(minMajorKey, key[i]);
        }
        if (deferStrips && minMajorKey < 1e17) {
            // Place deferred long strips right AFTER major non-strip panels, BEFORE smaller fillers!
            for (size_t i = 0; i < prob.pieces.size(); ++i) {
                if (isLongStrip[i] && key[i] >= minMajorKey) {
                    key[i] = minMajorKey * 0.99 - 1e-3 * (double)i;
                }
            }
        }
        std::sort(order.begin(), order.end(), [&](int a, int b) { return key[a] > key[b]; });
        return order;
    }

    // ======================== Live State Primitives ========================

    void addLiveItem(HFPRState& st, int typeIdx, int varIdx, double x, int row, double regret = 0.0) {
        const auto& sv = allVars[typeIdx][varIdx];
        LiveItem item;
        item.uid = st.nextUid++;
        item.typeIdx = typeIdx;
        item.varIdx = varIdx;
        item.x = x;
        item.y = row * SLAB_PITCH + EDGE_PAD;
        item.row = row;
        item.rMin = row;
        item.rMax = row + (int)sv.bands.size() - 1;
        item.regret = regret;
        st.grid.addItem(item.uid, sv, x, row);
        st.items.push_back(item);
        st.typeCounts[typeIdx]++;
    }

    void addContinuousItem(HFPRState& st, int typeIdx, int varIdx, double x, double y, double regret = 0.0) {
        const auto& sv = allVars[typeIdx][varIdx];
        double tx = x - sv.minX, ty = y - sv.minY;
        ExactShape es = ExactShape::fromPlacement(prob.pieces[typeIdx], sv.angle, tx, ty);
        LiveItem item;
        item.uid = st.nextUid++;
        item.typeIdx = typeIdx;
        item.varIdx = varIdx;
        item.x = x;
        item.y = y;
        item.row = std::max(0, (int)std::lround((y - EDGE_PAD) / SLAB_PITCH));
        item.rMin = std::max(0, (int)std::floor((es.minY - EDGE_PAD - SLAB_PAD) / SLAB_PITCH));
        item.rMax = std::min(st.grid.numRows - 1, (int)std::ceil((es.maxY - EDGE_PAD + SLAB_PAD) / SLAB_PITCH) + 1);
        item.regret = regret;
        st.grid.addWorldShape(item.uid, es);
        st.items.push_back(item);
        st.typeCounts[typeIdx]++;
    }

    void removeLiveItemByIndex(HFPRState& st, size_t idx) {
        const LiveItem& it = st.items[idx];
        st.grid.removeItemRange(it.uid, it.rMin, it.rMax);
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

    // ======================== STRATEGY 0: BLOCK STRATEGY ========================
    // Builds tight interlocking 1-set & 2-set macro-blocks across multiple target heights,
    // computes exact interlocking horizontal/vertical repeat pitches (dx_rep, dy_rep),
    // tiles the entire fabric in ~1ms, then runs HFPR hole-fill on remaining margins!
    int runBlockStrategy(HFPRState& outState,
                         const std::chrono::steady_clock::time_point& deadline,
                         std::mt19937& rng) {
        auto expired = [&]() { return std::chrono::steady_clock::now() >= deadline; };
        // Compute minimum single-piece bounding height so we know valid tile heights
        double minPieceDim = 1e18, maxPieceMinDim = 0.0;
        for (size_t ti = 0; ti < prob.pieces.size(); ++ti) {
            double bestH = 1e18;
            for (int vi : baseVarIdx[ti]) bestH = std::min(bestH, allVars[ti][vi].h);
            minPieceDim = std::min(minPieceDim, bestH);
            maxPieceMinDim = std::max(maxPieceMinDim, bestH);
        }

        // Candidate block heights (dividing fabric W evenly + compact ratios)
        std::vector<int> candHeights;
        for (int div : {1, 2, 3, 4, 5, 6, 8, 10, 12, 16, 20}) {
            int h = (int)std::floor(((double)prob.W - (div - 1) * SLAB_GAP) / div);
            if (h >= (int)std::ceil(maxPieceMinDim + 2.0) && h <= prob.W) {
                if (candHeights.empty() || std::abs(candHeights.back() - h) >= 8) {
                    candHeights.push_back(h);
                }
            }
        }
        if (candHeights.empty()) candHeights.push_back(prob.W);

        // Sort pieces largest unit-area first for tight block packing
        std::vector<int> blockOrder(prob.pieces.size());
        std::iota(blockOrder.begin(), blockOrder.end(), 0);
        std::sort(blockOrder.begin(), blockOrder.end(), [&](int a, int b) {
            return prob.pieces[a].area > prob.pieces[b].area;
        });

        int bestBlockN = 0;
        struct BestTile {
            int kBlock = 1;
            int cols = 0, rowsCnt = 0;
            double dxRep = 0.0;
            int dyRowRep = 0;
            std::vector<LiveItem> tileItems;
        } bestTile;

        for (int kBlock : {1, 2}) {
            if (kBlock > prob.upperBound) continue;
            // Avoid wasting time on 2-set blocks when 1 set is already huge (upper < 8)
            if (kBlock == 2 && prob.upperBound < 8) continue;

            for (int hTry : candHeights) {
                if (expired()) break;
                // Skip heights that are way too small to even hold kBlock sets inside L
                if ((double)hTry * prob.L < kBlock * prob.setEffArea * 0.98) continue;

                // Pack kBlock sets tightly into mini-fabric (L x hTry)
                DynamicSlabGrid mini(prob.L, hTry);
                std::vector<LiveItem> tileItems;
                bool ok = true;
                int uid = 1;
                for (int ti : blockOrder) {
                    int copies = kBlock * prob.pieces[ti].quantity;
                    for (int c = 0; c < copies; ++c) {
                        if (expired()) { ok = false; break; }
                        int stride = (hTry <= 350) ? 1 : 2;
                        auto res = mini.probeVariants(allVars[ti], baseVarIdx[ti], stride, (double)prob.L, 0, 1e-4, nullptr);
                        if (!res.found) {
                            res = mini.probeVariants(allVars[ti], extVarIdx[ti], 1, (double)prob.L, 0, 1e-4, nullptr);
                        }
                        if (!res.found) { ok = false; break; }
                        LiveItem it;
                        it.uid = uid++;
                        it.typeIdx = ti;
                        it.varIdx = res.varIdx;
                        it.x = res.x;
                        it.row = res.row;
                        it.y = res.row * SLAB_PITCH + EDGE_PAD;
                        mini.addItem(it.uid, allVars[ti][res.varIdx], res.x, res.row);
                        tileItems.push_back(it);
                    }
                    if (!ok) break;
                }
                if (!ok || tileItems.empty()) continue;

                // Compute exact bounding box & interlocking horizontal repeat pitch dxRep!
                double minX = 1e18, maxX = -1e18, maxY = -1e18;
                for (const auto& it : tileItems) {
                    const auto& sv = allVars[it.typeIdx][it.varIdx];
                    minX = std::min(minX, it.x);
                    maxX = std::max(maxX, it.x + sv.w);
                    maxY = std::max(maxY, it.row * SLAB_PITCH + sv.h);
                }
                double blockW = maxX - minX;
                double blockH = maxY;
                if (blockW + 2 * EDGE_PAD > prob.L || blockH + 2 * EDGE_PAD > prob.W) continue;

                // Exact interlocking horizontal repeat pitch using mini.merged[r]:
                // Two identical copies of this block placed at x=0 and x=dxRep don't overlap iff
                // for every row r where block has slabs: right(r) + SLAB_GAP <= dxRep + left(r)
                double dxRep = 0.0;
                for (int r = 0; r < mini.numRows; ++r) {
                    if (mini.merged[r].empty()) continue;
                    double rowL = mini.merged[r].front().lo;
                    double rowR = mini.merged[r].back().hi;
                    dxRep = std::max(dxRep, rowR + SLAB_GAP - rowL);
                }
                dxRep = std::max(dxRep, 1.0);

                // Vertical repeat pitch in discrete slab rows (conservative: blockH + SLAB_GAP)
                int dyRowRep = std::max(1, (int)std::ceil((blockH + SLAB_GAP + 0.05) / SLAB_PITCH));
                double dyMm = dyRowRep * SLAB_PITCH;

                int cols = 1 + (int)std::floor(((double)prob.L - 2.0 * EDGE_PAD - blockW) / dxRep);
                int rowsCnt = 1 + (int)std::floor(((double)prob.W - 2.0 * EDGE_PAD - blockH) / dyMm);
                int nSets = cols * rowsCnt * kBlock;
                if (nSets > prob.upperBound) {
                    // Cap cols/rows if somehow numerical slack exceeded upperBound
                    nSets = std::min(nSets, prob.upperBound);
                }

                if (nSets > bestBlockN) {
                    bestBlockN = nSets;
                    bestTile = {kBlock, cols, rowsCnt, dxRep, dyRowRep, std::move(tileItems)};
                }
            }
        }

        if (bestBlockN > 0) {
            // Stamp tiled interlocking blocks onto outState
            outState = HFPRState(prob.L, prob.W, (int)prob.pieces.size());
            int placedSets = 0;
            for (int rc = 0; rc < bestTile.rowsCnt && placedSets + bestTile.kBlock <= prob.upperBound; ++rc) {
                int rowOff = rc * bestTile.dyRowRep;
                for (int cc = 0; cc < bestTile.cols && placedSets + bestTile.kBlock <= prob.upperBound; ++cc) {
                    double xOff = cc * bestTile.dxRep;
                    for (const auto& it : bestTile.tileItems) {
                        addLiveItem(outState, it.typeIdx, it.varIdx, it.x + xOff, it.row + rowOff);
                    }
                    placedSets += bestTile.kBlock;
                }
            }
            outState.grid.recomputeActiveMaxX();

            // Greedily pack extra complete sets into remaining right & top margins
            while (placedSets < prob.upperBound && !expired()) {
                HFPRState trial = outState;
                bool fit = true;
                for (int ti : blockOrder) {
                    for (int c = 0; c < prob.pieces[ti].quantity; ++c) {
                        if (expired()) { fit = false; break; }
                        if (!placeSingle(trial, ti, baseVarIdx[ti], 2, (double)prob.L, 0, nullptr)) {
                            if (!placeSingle(trial, ti, extVarIdx[ti], 1, (double)prob.L, 0, nullptr)) {
                                fit = false;
                                break;
                            }
                        }
                    }
                    if (!fit) break;
                }
                if (!fit) break;
                outState = std::move(trial);
                placedSets++;
            }
            bestBlockN = placedSets;
        }

        // ---- Block Strategy Sub-mode B: Optimal Honeycomb Circle Lattice + Mixed-Band Polygon Zones ----
        // Optimal 2D packing (Thue's theorem ~90.69% density + mixed-orientation horizontal bands!)
        bool hasCircles = false;
        for (const auto& pt : prob.pieces) if (pt.isCircle) hasCircles = true;
        if (hasCircles && !expired()) {
            auto tryHexZoneN = [&](int N, HFPRState& zSt) -> bool {
                zSt = HFPRState(prob.L, prob.W, (int)prob.pieces.size());
                double curLeftX = EDGE_PAD;
                struct PlacedBox { double xMin, xMax, yMin, yMax; };
                std::vector<PlacedBox> placedBoxes;

                // 1. Pack each circle type in the tighter of Horizontal vs Vertical Hexagonal Honeycomb
                for (size_t ti = 0; ti < prob.pieces.size(); ++ti) {
                    const auto& pt = prob.pieces[ti];
                    if (!pt.isCircle) continue;
                    int need = N * pt.quantity;
                    double r = pt.radius;
                    double sp = 2.0 * r + EXACT_GAP;
                    double sq3 = sp * 0.8660254037844386;

                    std::vector<std::pair<double, double>> bestPos;
                    double bestMaxR = 1e18;

                    // Option A: Horizontal honeycomb (rows spaced by sqrt(3)/2*sp, cols spaced by sp)
                    {
                        int hexRows = (2.0 * r + 2.0 * EDGE_PAD <= prob.W)
                            ? (1 + (int)std::floor(((double)prob.W - 2.0 * EDGE_PAD - 2.0 * r) / sq3)) : 0;
                        if (hexRows > 0) {
                            std::vector<std::pair<double, double>> pos;
                            pos.reserve(need);
                            double maxR = curLeftX;
                            bool ok = true;
                            for (int col = 0; (int)pos.size() < need; ++col) {
                                for (int hr = 0; hr < hexRows && (int)pos.size() < need; ++hr) {
                                    double xMin = curLeftX + col * sp + ((hr & 1) ? 0.5 * sp : 0.0);
                                    double yMin = EDGE_PAD + hr * sq3;
                                    if (xMin + 2.0 * r > prob.L - EDGE_PAD) { ok = false; break; }
                                    if (yMin + 2.0 * r > prob.W - EDGE_PAD) continue;
                                    pos.push_back({xMin, yMin});
                                    maxR = std::max(maxR, xMin + 2.0 * r);
                                }
                                if (!ok) break;
                            }
                            if (ok && (int)pos.size() == need && maxR < bestMaxR) {
                                bestMaxR = maxR;
                                bestPos = std::move(pos);
                            }
                        }
                    }
                    // Option B: Vertical honeycomb (cols spaced by sqrt(3)/2*sp, rows spaced by sp)
                    {
                        int rowsEven = (2.0 * r + 2.0 * EDGE_PAD <= prob.W)
                            ? (1 + (int)std::floor(((double)prob.W - 2.0 * EDGE_PAD - 2.0 * r) / sp)) : 0;
                        int rowsOdd = (2.0 * r + 0.5 * sp + 2.0 * EDGE_PAD <= prob.W)
                            ? (1 + (int)std::floor(((double)prob.W - 2.0 * EDGE_PAD - 0.5 * sp - 2.0 * r) / sp)) : 0;
                        if (rowsEven > 0) {
                            std::vector<std::pair<double, double>> pos;
                            pos.reserve(need);
                            double maxR = curLeftX;
                            bool ok = true;
                            for (int col = 0; (int)pos.size() < need; ++col) {
                                int cnt = (col & 1) ? rowsOdd : rowsEven;
                                double yOff = (col & 1) ? 0.5 * sp : 0.0;
                                double xMin = curLeftX + col * sq3;
                                if (xMin + 2.0 * r > prob.L - EDGE_PAD) { ok = false; break; }
                                for (int hr = 0; hr < cnt && (int)pos.size() < need; ++hr) {
                                    double yMin = EDGE_PAD + yOff + hr * sp;
                                    if (yMin + 2.0 * r > prob.W - EDGE_PAD) continue;
                                    pos.push_back({xMin, yMin});
                                    maxR = std::max(maxR, xMin + 2.0 * r);
                                }
                            }
                            if (ok && (int)pos.size() == need && maxR < bestMaxR) {
                                bestMaxR = maxR;
                                bestPos = std::move(pos);
                            }
                        }
                    }

                    if ((int)bestPos.size() < need) return false;
                    for (const auto& xy : bestPos) {
                        addContinuousItem(zSt, (int)ti, 0, xy.first, xy.second);
                        placedBoxes.push_back({xy.first, xy.first + 2.0 * r, xy.second, xy.second + 2.0 * r});
                    }
                    curLeftX = bestMaxR + EXACT_GAP;
                }

                auto bandStartX = [&](double y0, double y1) -> double {
                    double sx = EDGE_PAD;
                    for (const auto& b : placedBoxes) {
                        if (b.yMax + EXACT_GAP > y0 && b.yMin - EXACT_GAP < y1) {
                            sx = std::max(sx, b.xMax + EXACT_GAP);
                        }
                    }
                    return sx;
                };

                // 2. Pack each polygon type tightly into remaining right fabric:
                // Optimal 2-orientation Mixed Horizontal Bands (interlocking flush against jagged circle frontier!)
                for (int ti : blockOrder) {
                    const auto& pt = prob.pieces[ti];
                    if (pt.isCircle) continue;
                    int need = N * pt.quantity;
                    double bboxFill = pt.area / std::max(1.0, pt.origW * pt.origH);

                    // Collect distinct (w, h) orientations from extVarIdx[ti]
                    std::vector<int> distinctV;
                    for (int vi : extVarIdx[ti]) {
                        const auto& sv = allVars[ti][vi];
                        if (sv.h + 2 * EDGE_PAD > prob.W || sv.w + 2 * EDGE_PAD > prob.L) continue;
                        bool dup = false;
                        for (int pv : distinctV) {
                            if (std::fabs(allVars[ti][pv].w - sv.w) < 0.5 &&
                                std::fabs(allVars[ti][pv].h - sv.h) < 0.5) { dup = true; break; }
                        }
                        if (!dup) distinctV.push_back(vi);
                    }

                    if (bboxFill > 0.88 && !distinctV.empty()) {
                        struct Band { int vi; double y, xCur, w, h; };
                        std::vector<Band> bestBands;
                        double bestMaxRight = 1e18;
                        double availH = (double)prob.W - 2.0 * EDGE_PAD;

                        auto evalConfig = [&](int v0, int r0, int v1, int r1, bool v0Bottom) {
                            int tot = r0 + r1;
                            if (tot <= 0) return;
                            std::vector<Band> bands;
                            bands.reserve(tot);
                            double y = EDGE_PAD;
                            auto pushKind = [&](int vi, int cnt) {
                                const auto& sv = allVars[ti][vi];
                                for (int k = 0; k < cnt; ++k) {
                                    double sx = bandStartX(y, y + sv.h);
                                    bands.push_back({vi, y, sx, sv.w, sv.h});
                                    y += sv.h + EXACT_GAP;
                                }
                            };
                            if (v0Bottom) { pushKind(v0, r0); pushKind(v1, r1); }
                            else          { pushKind(v1, r1); pushKind(v0, r0); }

                            // Simulate greedy min-next-right placement across bands for `need` pieces
                            std::vector<double> curX(tot);
                            for (int b = 0; b < tot; ++b) curX[b] = bands[b].xCur;
                            double maxR = 0.0;
                            for (int c = 0; c < need; ++c) {
                                int bestB = -1;
                                double bestEnd = 1e18;
                                for (int b = 0; b < tot; ++b) {
                                    double endX = curX[b] + bands[b].w;
                                    if (endX <= prob.L - EDGE_PAD && endX < bestEnd) {
                                        bestEnd = endX;
                                        bestB = b;
                                    }
                                }
                                if (bestB < 0) return;
                                maxR = std::max(maxR, bestEnd);
                                curX[bestB] = bestEnd + EXACT_GAP;
                            }
                            if (maxR < bestMaxRight) {
                                bestMaxRight = maxR;
                                bestBands = std::move(bands);
                            }
                        };

                        // Try every single orientation & every pair of distinct orientations
                        for (size_t a = 0; a < distinctV.size(); ++a) {
                            int v0 = distinctV[a];
                            double h0 = allVars[ti][v0].h;
                            int maxR0 = (int)std::floor((availH + EXACT_GAP) / (h0 + EXACT_GAP));
                            evalConfig(v0, maxR0, v0, 0, true);
                            for (size_t b = a + 1; b < distinctV.size(); ++b) {
                                int v1 = distinctV[b];
                                double h1 = allVars[ti][v1].h;
                                for (int r0 = 1; r0 <= maxR0; ++r0) {
                                    double remH = availH - r0 * (h0 + EXACT_GAP);
                                    if (remH < h1) continue;
                                    int r1 = (int)std::floor((remH + EXACT_GAP) / (h1 + EXACT_GAP));
                                    if (r1 <= 0) continue;
                                    evalConfig(v0, r0, v1, r1, true);
                                    evalConfig(v0, r0, v1, r1, false);
                                }
                            }
                        }

                        if (!bestBands.empty()) {
                            double maxR = curLeftX;
                            for (int c = 0; c < need; ++c) {
                                int bestB = -1;
                                double bestEnd = 1e18;
                                for (size_t b = 0; b < bestBands.size(); ++b) {
                                    double endX = bestBands[b].xCur + bestBands[b].w;
                                    if (endX <= prob.L - EDGE_PAD && endX < bestEnd) {
                                        bestEnd = endX;
                                        bestB = (int)b;
                                    }
                                }
                                if (bestB < 0) return false;
                                auto& bd = bestBands[bestB];
                                addContinuousItem(zSt, ti, bd.vi, bd.xCur, bd.y);
                                placedBoxes.push_back({bd.xCur, bd.xCur + bd.w, bd.y, bd.y + bd.h});
                                maxR = std::max(maxR, bd.xCur + bd.w);
                                bd.xCur += bd.w + EXACT_GAP;
                            }
                            curLeftX = std::max(curLeftX, maxR + EXACT_GAP);
                            continue;
                        }
                    }

                    // General slab placement for irregular polygons
                    std::vector<std::vector<double>> hints(allVars[ti].size(), std::vector<double>(zSt.grid.numRows, EDGE_PAD));
                    for (int c = 0; c < need; ++c) {
                        if (expired()) return false;
                        if (!placeSingle(zSt, ti, baseVarIdx[ti], 1, (double)prob.L, 0, &hints)) {
                            if (!placeSingle(zSt, ti, extVarIdx[ti], 1, (double)prob.L, 0, nullptr)) return false;
                        }
                    }
                }
                zSt.grid.recomputeActiveMaxX();
                return true;
            };

            // Binary search maximum N achievable by Hex-Circle + Zone-Block layout
            int lo = bestBlockN + 1, hi = prob.upperBound;
            while (lo <= hi && !expired()) {
                int mid = (lo + hi) / 2;
                HFPRState candSt;
                if (tryHexZoneN(mid, candSt)) {
                    bestBlockN = mid;
                    outState = std::move(candSt);
                    lo = mid + 1;
                } else {
                    hi = mid - 1;
                }
            }
        }

        (void)rng;
        return bestBlockN;
    }

    // ======================== STRATEGY 0C: BLOCK STRATEGY — PERIODIC LANE MOTIF TILING ========================
    // Builds 1-, 2-, and 3-piece motifs (A, AA, AB, BA, ABA, BAB) across ALL orientations (including longest-edge & ±2°/±3°/±6°/±9°),
    // scores each motif by its exact periodic repeat pitch m.step, tiles runs along skyline breakpoints,
    // runs Leftward Difference-Constraint Graph Compaction, then fills deferred strips & small pieces!

    void rateMotif(Motif& m) const {
        double step = 0.0;
        for (size_t s = 0; s < m.left.size(); ++s) {
            if (!m.nonEmpty[s]) continue;
            step = std::max(step, m.right[s] - m.left[s] + SLAB_GAP);
        }
        m.step = std::max(step, 1.0);
        m.cost = (0.8 * m.step + 0.2 * m.w) * (m.h + SLAB_PITCH) / std::max(1.0, m.area);
        m.need.clear();
        for (const auto& p : m.parts) {
            bool found = false;
            for (auto& kv : m.need) {
                if (kv.first == p.ti) { kv.second++; found = true; break; }
            }
            if (!found) m.need.push_back({p.ti, 1});
        }
    }

    const std::vector<Motif>& getUnitMotifs(int ti, bool useCalipers = false) {
        auto& cache = useCalipers ? unitMotifCacheCal : unitMotifCache;
        if (cache.empty()) cache.resize(prob.pieces.size());
        if (!cache[ti].empty()) return cache[ti];

        auto& list = cache[ti];
        const auto& vars = allVars[ti];
        auto pushVi = [&](int vi) {
            const auto& sv = vars[vi];
            if (sv.w > prob.L - 2.0 * EDGE_PAD || sv.h > prob.W - 2.0 * EDGE_PAD) return;
            Motif m;
            m.w = sv.w;
            m.h = sv.h;
            m.area = prob.pieces[ti].area;
            m.left = sv.left;
            m.right = sv.right;
            m.nonEmpty.resize(sv.bands.size(), 0);
            for (size_t s = 0; s < sv.bands.size(); ++s) {
                if (!sv.bands[s].empty()) m.nonEmpty[s] = 1;
            }
            m.parts.push_back({ti, vi, 0.0, 0});
            rateMotif(m);
            list.push_back(std::move(m));
        };
        if (useCalipers) {
            for (int vi : calMotifVarIdx[ti]) pushVi(vi);
        } else {
            int lim = std::min<int>((int)vars.size(), baseVarCount[ti]);
            for (int vi = 0; vi < lim; ++vi) pushVi(vi);
        }
        return list;
    }

    // Fast zero-allocation pre-screen for joinMotifs: computes exact (w, h, step, cost)
    // WITHOUT allocating any vectors, returning false if rejected or >= costCap!
    bool joinMotifsCostOnly(const Motif& a, const Motif& b, int dy, double maxRatio,
                            double costCap, double& outDx, double& outW, double& outH,
                            double& outStep, double& outCost) const {
        int ar = std::max(0, -dy);
        int br = std::max(0, dy);
        double h = std::max(ar * SLAB_PITCH + a.h, br * SLAB_PITCH + b.h);
        if (h > prob.W - 2.0 * EDGE_PAD) return false;

        int aLen = (int)a.left.size();
        int bLen = (int)b.left.size();
        int end = std::min(aLen + ar, bLen + br);
        double dx = 0.0;
        for (int j = std::max(ar, br); j < end; ++j) {
            int ja = j - ar, jb = j - br;
            if (a.nonEmpty[ja] && b.nonEmpty[jb]) {
                double d = a.right[ja] + SLAB_GAP - b.left[jb];
                if (d > dx) dx = d;
            }
        }
        double w = std::max(a.w, b.w + dx);
        double area = a.area + b.area;
        if (w > prob.L - 2.0 * EDGE_PAD || w * h > maxRatio * area) return false;

        int len = std::max(aLen + ar, bLen + br);
        double step = 0.0;
        for (int j = 0; j < len; ++j) {
            int ja = j - ar, jb = j - br;
            bool ha = (ja >= 0 && ja < aLen && a.nonEmpty[ja]);
            bool hb = (jb >= 0 && jb < bLen && b.nonEmpty[jb]);
            if (!ha && !hb) continue;
            double l = ha ? (hb ? std::min(a.left[ja], b.left[jb] + dx) : a.left[ja]) : (b.left[jb] + dx);
            double r = ha ? (hb ? std::max(a.right[ja], b.right[jb] + dx) : a.right[ja]) : (b.right[jb] + dx);
            double s = r - l + SLAB_GAP;
            if (s > step) step = s;
        }
        if (step < 1.0) step = 1.0;
        double cost = (0.8 * step + 0.2 * w) * (h + SLAB_PITCH) / std::max(1.0, area);
        if (cost >= costCap) return false;
        outDx = dx; outW = w; outH = h; outStep = step; outCost = cost;
        return true;
    }

    void materializeJoinedMotif(const Motif& a, const Motif& b, int dy, double dx,
                                double w, double h, double step, double cost, Motif& out) const {
        int ar = std::max(0, -dy);
        int br = std::max(0, dy);
        int aLen = (int)a.left.size();
        int bLen = (int)b.left.size();
        int len = std::max(aLen + ar, bLen + br);
        out.w = w;
        out.h = h;
        out.area = a.area + b.area;
        out.step = step;
        out.cost = cost;
        out.left.assign(len, 1e18);
        out.right.assign(len, -1e18);
        out.nonEmpty.assign(len, 0);
        for (int j = 0; j < len; ++j) {
            int ja = j - ar, jb = j - br;
            if (ja >= 0 && ja < aLen && a.nonEmpty[ja]) {
                out.left[j] = std::min(out.left[j], a.left[ja]);
                out.right[j] = std::max(out.right[j], a.right[ja]);
                out.nonEmpty[j] = 1;
            }
            if (jb >= 0 && jb < bLen && b.nonEmpty[jb]) {
                out.left[j] = std::min(out.left[j], b.left[jb] + dx);
                out.right[j] = std::max(out.right[j], b.right[jb] + dx);
                out.nonEmpty[j] = 1;
            }
        }
        out.parts.clear();
        out.parts.reserve(a.parts.size() + b.parts.size());
        for (const auto& p : a.parts) out.parts.push_back({p.ti, p.vi, p.x, p.row + ar});
        for (const auto& p : b.parts) out.parts.push_back({p.ti, p.vi, p.x + dx, p.row + br});
        out.need.clear();
        for (const auto& p : out.parts) {
            bool found = false;
            for (auto& kv : out.need) {
                if (kv.first == p.ti) { kv.second++; found = true; break; }
            }
            if (!found) out.need.push_back({p.ti, 1});
        }
    }

    const std::vector<Motif>& getMotifPatterns(int a, int b, int c, bool useCalipers,
                                               const std::chrono::steady_clock::time_point& deadline) {
        uint64_t key = (uint64_t(useCalipers ? 1 : 0) << 32)
                     | ((uint64_t)(a + 1) << 20) | ((uint64_t)(b + 1) << 10) | (uint64_t)(c + 1);
        auto it = motifLibCache.find(key);
        if (it != motifLibCache.end()) return it->second;

        static const std::vector<Motif> emptyVec;
        const std::vector<Motif>& bases = (c >= 0) ? getMotifPatterns(a, b, -1, useCalipers, deadline) : getUnitMotifs(a, useCalipers);
        const std::vector<Motif>& adds = getUnitMotifs(c >= 0 ? c : b, useCalipers);
        if (bases.empty() || adds.empty()) return emptyVec;

        int maxBins = (int)(prob.W / 10) + 4;
        std::vector<double> binCost(maxBins, 1e18);
        std::vector<Motif> binMotif(maxBins);
        std::vector<int> usedBins;

        for (const auto& u : bases) {
            if (std::chrono::steady_clock::now() >= deadline) return emptyVec;
            for (const auto& v : adds) {
                double mnH = std::min(u.h, v.h), mxH = std::max(u.h, v.h);
                if (mnH < 0.56 * mxH) continue;
                int delta = (int)std::lround((u.h - v.h) / SLAB_PITCH);
                int shift = std::max(1, (int)std::lround(mnH * 0.08 / SLAB_PITCH));
                int dys[9] = {0, delta, delta / 2, shift, -shift, 0, 0, 0, 0};
                int nDys = 5;
                if (a == b && c < 0) {
                    int s45 = std::max(shift + 1, (int)std::lround(mnH * 0.45 / SLAB_PITCH));
                    int s60 = std::max(s45 + 1, (int)std::lround(mnH * 0.60 / SLAB_PITCH));
                    dys[nDys++] = s45; dys[nDys++] = -s45;
                    dys[nDys++] = s60; dys[nDys++] = -s60;
                }
                for (int di = 0; di < nDys; ++di) {
                    int dy = dys[di];
                    bool seenDy = false;
                    for (int pj = 0; pj < di; ++pj) if (dys[pj] == dy) { seenDy = true; break; }
                    if (seenDy) continue;
                    int ar = std::max(0, -dy), br = std::max(0, dy);
                    double hEst = std::max(ar * SLAB_PITCH + u.h, br * SLAB_PITCH + v.h);
                    int bin = (int)std::lround(hEst / 10.0);
                    if (bin < 0 || bin >= maxBins) continue;
                    double dx, w, h, step, cost;
                    if (!joinMotifsCostOnly(u, v, dy, 2.1, binCost[bin], dx, w, h, step, cost)) continue;
                    if (binCost[bin] > 1e17) usedBins.push_back(bin);
                    binCost[bin] = cost;
                    materializeJoinedMotif(u, v, dy, dx, w, h, step, cost, binMotif[bin]);
                }
            }
        }
        std::vector<Motif> list;
        list.reserve(usedBins.size());
        for (int bin : usedBins) list.push_back(std::move(binMotif[bin]));
        std::sort(list.begin(), list.end(), [](const Motif& x, const Motif& y) { return x.cost < y.cost; });
        if (list.size() > 8) list.resize(8);
        auto res = motifLibCache.emplace(key, std::move(list));
        return res.first->second;
    }

    // Leftward Difference-Constraint Graph Compaction (order-preserving across every 2mm slab row!)
    void compactLeftConstraints(HFPRState& st, const std::chrono::steady_clock::time_point& deadline) {
        size_t M = st.items.size();
        if (M == 0) return;
        int numRows = st.grid.numRows;

        struct RowSeg { int idx; double lo, hi; };
        std::vector<std::vector<RowSeg>> rowsSegs(numRows);
        for (size_t i = 0; i < M; ++i) {
            const auto& it = st.items[i];
            const auto& sv = allVars[it.typeIdx][it.varIdx];
            for (size_t s = 0; s < sv.bands.size(); ++s) {
                int r = it.row + (int)s;
                if (r < 0 || r >= numRows) continue;
                for (const auto& sp : sv.bands[s]) {
                    rowsSegs[r].push_back({(int)i, sp.lo, sp.hi});
                }
            }
        }

        std::vector<std::vector<std::pair<int, double>>> deps(M);
        for (int r = 0; r < numRows; ++r) {
            auto& line = rowsSegs[r];
            if (line.size() < 2) continue;
            std::sort(line.begin(), line.end(), [&](const RowSeg& a, const RowSeg& b) {
                return (st.items[a.idx].x + a.lo) < (st.items[b.idx].x + b.lo);
            });
            for (size_t j = 1; j < line.size(); ++j) {
                const auto& a = line[j - 1];
                const auto& b = line[j];
                if (a.idx == b.idx) continue;
                double w = a.hi + SLAB_GAP - b.lo;
                auto& dvec = deps[b.idx];
                bool found = false;
                for (auto& kv : dvec) {
                    if (kv.first == a.idx) { if (w > kv.second) kv.second = w; found = true; break; }
                }
                if (!found) dvec.push_back({a.idx, w});
            }
        }

        std::vector<int> ord(M);
        std::iota(ord.begin(), ord.end(), 0);
        std::sort(ord.begin(), ord.end(), [&](int a, int b) { return st.items[a].x < st.items[b].x; });

        bool anyMoved = false;
        for (int pass = 0; pass < 6 && std::chrono::steady_clock::now() < deadline; ++pass) {
            bool moved = false;
            for (int i : ord) {
                double nx = EDGE_PAD;
                for (const auto& kv : deps[i]) {
                    nx = std::max(nx, st.items[kv.first].x + kv.second);
                }
                if (nx < st.items[i].x - 1e-6) {
                    st.items[i].x = nx;
                    moved = true;
                    anyMoved = true;
                    stats.compactionMoves++;
                }
            }
            if (!moved) break;
        }

        if (anyMoved) {
            st.grid.clear();
            for (const auto& it : st.items) {
                st.grid.addItem(it.uid, allVars[it.typeIdx][it.varIdx], it.x, it.row);
            }
            st.grid.recomputeActiveMaxX();
        }
    }

    bool runPeriodicMotifTrial(int targetN, int iteration, HFPRState& outSt,
                               const std::chrono::steady_clock::time_point& deadline, std::mt19937& rng) {
        auto expired = [&]() { return std::chrono::steady_clock::now() >= deadline; };
        uint64_t sig = ((uint64_t)targetN << 8) | (uint64_t)(iteration % 12);
        if (periodicTried.count(sig)) return false;
        periodicTried[sig] = true;

        int cfgSlot = iteration % 12;
        bool useCalipers = (cfgSlot >= 6);
        int localCfg = useCalipers ? (cfgSlot - 6) : cfgSlot;

        int K = (int)prob.pieces.size();
        std::vector<int> ordered(K);
        std::iota(ordered.begin(), ordered.end(), 0);
        std::sort(ordered.begin(), ordered.end(), [&](int a, int b) {
            return prob.pieces[a].area > prob.pieces[b].area;
        });
        double maxArea = prob.pieces[ordered[0]].area;

        std::vector<int> heavy;
        std::vector<bool> isSelfNester(K, false);
        for (int ti : ordered) {
            if (prob.pieces[ti].isCircle) continue;
            if (isMajorType[ti] && prob.pieces[ti].area >= 0.12 * maxArea) {
                heavy.push_back(ti);
            } else if (prob.pieces[ti].area * prob.pieces[ti].quantity >= 0.02 * prob.setArea) {
                // Detect high-concavity / crescent / collar pieces that gain >= 35% width via periodic spoon-nesting!
                double bestRatio = 1.0;
                for (const auto& um : getUnitMotifs(ti, useCalipers)) {
                    if (um.w > 1.0) bestRatio = std::min(bestRatio, um.step / um.w);
                }
                if (bestRatio < 0.65) {
                    heavy.push_back(ti);
                    isSelfNester[ti] = true;
                }
            }
        }
        if (heavy.empty()) return false;
        if (localCfg % 3 == 2) std::reverse(heavy.begin(), heavy.end());

        const int capTable[4] = {5, 3, 8, 2};
        const double endWTable[4] = {0.24, 0.48, 0.12, 0.35};
        int cap = capTable[localCfg % 4];
        double endW = endWTable[localCfg % 4];

        std::vector<int> remCount(K, 0);
        for (int ti = 0; ti < K; ++ti) remCount[ti] = targetN * prob.pieces[ti].quantity;

        int numRows = outSt.grid.numRows;
        std::vector<double> edge(numRows, -SLAB_GAP);

        for (int a : heavy) {
            if (expired()) return false;
            if (remCount[a] <= 0) continue;

            std::vector<int> partners;
            if (!isSelfNester[a]) {
                for (int b : heavy) {
                    if (b != a && !isSelfNester[b] && remCount[b] > 0) {
                        partners.push_back(b);
                        if ((int)partners.size() >= 3) break;
                    }
                }
            }

            std::vector<const Motif*> pool;
            for (const auto& m : getUnitMotifs(a, useCalipers)) pool.push_back(&m);
            for (const auto& m : getMotifPatterns(a, a, -1, useCalipers, deadline)) pool.push_back(&m);
            for (int b : partners) {
                if (expired()) return false;
                for (const auto& m : getMotifPatterns(a, b, -1, useCalipers, deadline)) pool.push_back(&m);
                for (const auto& m : getMotifPatterns(b, a, -1, useCalipers, deadline)) pool.push_back(&m);
                if (localCfg % 3 != 2) {
                    for (const auto& m : getMotifPatterns(a, b, a, useCalipers, deadline)) pool.push_back(&m);
                    for (const auto& m : getMotifPatterns(b, a, b, useCalipers, deadline)) pool.push_back(&m);
                }
            }

            while (remCount[a] > 0 && !expired()) {
                std::vector<int> breaks;
                for (int r = 1; r < numRows; ++r) {
                    if (std::fabs(edge[r] - edge[r - 1]) > 10.0) breaks.push_back(r);
                }

                const Motif* winM = nullptr;
                double winX = 0.0, winCost = 1e18;
                int winRow = 0, winRep = 0;
                std::vector<int> starts;

                for (const Motif* mp : pool) {
                    if (expired()) return false;
                    const Motif& m = *mp;
                    // Allow long unbroken spoon-nesting runs for high-concavity motifs (step < 0.65 * w)!
                    int effCap = (m.step < 0.65 * m.w) ? std::max(cap, (int)std::floor(400.0 / std::max(1.0, m.step))) : cap;
                    int maxRep = effCap;
                    for (const auto& kv : m.need) {
                        maxRep = std::min(maxRep, remCount[kv.first] / kv.second);
                    }
                    if (maxRep <= 0) continue;

                    int ns = (int)m.left.size();
                    int lastRow = (int)std::floor(((double)prob.W - 2.0 * EDGE_PAD - m.h) / SLAB_PITCH);
                    if (lastRow < 0 || ns > numRows) continue;
                    lastRow = std::min(lastRow, numRows - ns);

                    starts.clear();
                    starts.push_back(0);
                    if (lastRow > 0) starts.push_back(lastRow);
                    for (int r : breaks) {
                        if (r <= lastRow) starts.push_back(r);
                        int below = r - ns;
                        if (below >= 0 && below <= lastRow) starts.push_back(below);
                    }
                    std::sort(starts.begin(), starts.end());
                    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());

                    for (int row : starts) {
                        double x = EDGE_PAD, prevSum = 0.0;
                        for (int s = 0; s < ns; ++s) {
                            if (!m.nonEmpty[s]) continue;
                            double e = edge[row + s];
                            x = std::max(x, e + SLAB_GAP - m.left[s]);
                            prevSum += e;
                        }
                        if (x + m.w > prob.L - EDGE_PAD) continue;
                        int reps = std::min(maxRep, 1 + (int)std::floor(((double)prob.L - EDGE_PAD - x - m.w) / m.step));
                        if (reps < 1) continue;
                        double dxLast = x + (reps - 1) * m.step;
                        double rise = 0.0;
                        for (int s = 0; s < ns; ++s) {
                            if (!m.nonEmpty[s]) continue;
                            rise += dxLast + m.right[s];
                        }
                        double cost = (rise - prevSum) * SLAB_PITCH / (m.area * reps)
                                    + endW * (dxLast + m.w) / (double)prob.L
                                    + 0.035 / (double)(m.parts.size() * reps);
                        if (cost < winCost) {
                            winCost = cost; winM = mp; winX = x; winRow = row; winRep = reps;
                        }
                    }
                }
                if (!winM) break;

                const Motif& m = *winM;
                for (int r = 0; r < winRep; ++r) {
                    for (const auto& p : m.parts) {
                        remCount[p.ti]--;
                        addLiveItem(outSt, p.ti, p.vi, winX + r * m.step + p.x, winRow + p.row);
                        stats.pairPlacements++;
                    }
                }
                for (size_t s = 0; s < m.right.size(); ++s) {
                    if (m.nonEmpty[s]) edge[winRow + s] = winX + (winRep - 1) * m.step + m.right[s];
                }
            }
        }
        if (expired()) return false;

        // Global Leftward Difference-Constraint Compaction (preserves exact 2mm slab rows without Y-bloat!)
        compactLeftConstraints(outSt, deadline);

        // Fill remaining pieces (unit area descending; deferred strips use min-x!)
        std::vector<int> missing;
        for (int ti : ordered) {
            if (expired()) return false;
            int need = remCount[ti];
            if (need <= 0) continue;
            int cm = isLongStrip[ti] ? 1 : 0;
            std::vector<std::vector<double>> hints(allVars[ti].size(), std::vector<double>(numRows, EDGE_PAD));
            for (int c = 0; c < need && !expired(); ++c) {
                bool ok = placeSingle(outSt, ti, baseVarIdx[ti], 1, (double)prob.L, cm, &hints);
                if (!ok && !expired()) ok = placeSingle(outSt, ti, extVarIdx[ti], 1, (double)prob.L, cm, nullptr);
                if (!ok) {
                    for (int r = c; r < need; ++r) missing.push_back(ti);
                    break;
                }
            }
        }
        if (!missing.empty() && (int)missing.size() <= 16 && !expired()) {
            // Fast 2D continuous squeeze + retry + short ALNS burst!
            auto compDl = std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(80));
            double g = exactContinuousCompact(outSt, compDl, true);
            if (g > 0.5) stats.continuousGainMm += g;
            std::vector<int> still;
            std::vector<bool> failedT(K, false);
            for (int ti : missing) {
                if (failedT[ti] || expired()) { still.push_back(ti); continue; }
                int cm = isLongStrip[ti] ? 1 : 0;
                bool ok = placeSingle(outSt, ti, extVarIdx[ti], 1, (double)prob.L, cm, nullptr);
                if (!ok) { failedT[ti] = true; still.push_back(ti); }
            }
            missing = std::move(still);
            if (!missing.empty() && !expired()) {
                auto repDl = std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(250));
                double outE = 1e18;
                if (tryGlobalUpwardExpand(outSt, missing, ordered, repDl, rng, outE)) missing.clear();
            }
        }
        if (!missing.empty()) return false;
        for (int ti = 0; ti < K; ++ti) {
            if (outSt.typeCounts[ti] < targetN * prob.pieces[ti].quantity) return false;
        }
        return true;
    }

    // ======================== UPGRADE #2 & #4: Exact Continuous Vector Compaction + Multi-Direction Shake ========================
    // Removes 1-2 mm slab-grid slack using exact Euclidean geometry (EXACT_GAP = 1.0015 mm) and slides
    // continuously Left -> Down -> Left -> Up -> Left!
    double exactContinuousCompact(HFPRState& st, const std::chrono::steady_clock::time_point& deadline,
                                  bool allowInterior = false) {
        size_t M = st.items.size();
        if (M == 0) return 0.0;
        double origMaxX = 0.0;
        double totalShift = 0.0;

        std::vector<ExactShape> shapes(M);
        for (size_t i = 0; i < M; ++i) {
            const auto& it = st.items[i];
            const auto& sv = allVars[it.typeIdx][it.varIdx];
            shapes[i] = ExactShape::fromPlacement(prob.pieces[it.typeIdx], sv.angle, it.x - sv.minX, it.y - sv.minY);
            origMaxX = std::max(origMaxX, shapes[i].maxX);
        }

        // Spatial hash buckets for fast neighbor checks
        constexpr int BUCKET = 250;
        int bnx = prob.L / BUCKET + 2;
        int bny = prob.W / BUCKET + 2;
        std::vector<std::vector<int>> buckets((size_t)bnx * bny);
        std::vector<int> stamp(M, 0);
        int curStamp = 0;

        auto addBucket = [&](int idx) {
            const auto& s = shapes[idx];
            int x0 = std::max(0, (int)std::floor((s.minX - 2.0) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((s.maxX + 2.0) / BUCKET));
            int y0 = std::max(0, (int)std::floor((s.minY - 2.0) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((s.maxY + 2.0) / BUCKET));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    buckets[(size_t)y * bnx + x].push_back(idx);
        };
        auto removeBucket = [&](int idx) {
            const auto& s = shapes[idx];
            int x0 = std::max(0, (int)std::floor((s.minX - 2.0) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((s.maxX + 2.0) / BUCKET));
            int y0 = std::max(0, (int)std::floor((s.minY - 2.0) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((s.maxY + 2.0) / BUCKET));
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    auto& b = buckets[(size_t)y * bnx + x];
                    for (size_t k = 0; k < b.size(); ++k) {
                        if (b[k] == idx) { b[k] = b.back(); b.pop_back(); break; }
                    }
                }
            }
        };
        for (size_t i = 0; i < M; ++i) addBucket((int)i);

        auto isFreeAt = [&](int idx, double dx, double dy) -> bool {
            const auto& s = shapes[idx];
            double nMinX = s.minX + dx, nMaxX = s.maxX + dx;
            double nMinY = s.minY + dy, nMaxY = s.maxY + dy;
            if (nMinX < EDGE_PAD || nMaxX > prob.L - EDGE_PAD ||
                nMinY < EDGE_PAD || nMaxY > prob.W - EDGE_PAD) return false;

            int x0 = std::max(0, (int)std::floor((nMinX - EXACT_GAP) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((nMaxX + EXACT_GAP) / BUCKET));
            int y0 = std::max(0, (int)std::floor((nMinY - EXACT_GAP) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((nMaxY + EXACT_GAP) / BUCKET));
            ++curStamp;
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    for (int nb : buckets[(size_t)y * bnx + x]) {
                        if (nb == idx || stamp[nb] == curStamp) continue;
                        stamp[nb] = curStamp;
                        if (exactShapesConflictOffset(s, dx, dy, shapes[nb], EXACT_GAP)) return false;
                    }
                }
            }
            return true;
        };

        auto applyShift = [&](int idx, double dx, double dy) {
            removeBucket(idx);
            st.items[idx].x += dx;
            st.items[idx].y += dy;
            auto& s = shapes[idx];
            s.minX += dx; s.maxX += dx; s.minY += dy; s.maxY += dy;
            if (s.isCircle) { s.cx += dx; s.cy += dy; }
            else {
                for (auto& p : s.poly.v) { p.x += dx; p.y += dy; }
                for (auto& e : s.poly.edges) {
                    e.a.x += dx; e.a.y += dy; e.b.x += dx; e.b.y += dy;
                    e.minX += dx; e.maxX += dx; e.minY += dy; e.maxY += dy;
                }
                s.poly.minX = s.minX; s.poly.maxX = s.maxX;
                s.poly.minY = s.minY; s.poly.maxY = s.maxY;
            }
            addBucket(idx);
            totalShift += std::fabs(dx) + std::fabs(dy);
            stats.continuousShifts++;
        };

        // Slide along unit direction (ux, uy) using exponential probe + binary search
        auto slideDir = [&](int idx, double ux, double uy) {
            double maxStep = 1e18;
            if (ux < -1e-9) maxStep = std::min(maxStep, (shapes[idx].minX - EDGE_PAD) / (-ux));
            else if (ux > 1e-9) maxStep = std::min(maxStep, (prob.L - EDGE_PAD - shapes[idx].maxX) / ux);
            if (uy < -1e-9) maxStep = std::min(maxStep, (shapes[idx].minY - EDGE_PAD) / (-uy));
            else if (uy > 1e-9) maxStep = std::min(maxStep, (prob.W - EDGE_PAD - shapes[idx].maxY) / uy);
            if (maxStep <= 0.05 || maxStep > 1e12) return;

            double lo = 0.0, hi = std::min(maxStep, 4.0);
            while (isFreeAt(idx, ux * hi, uy * hi)) {
                lo = hi;
                if (hi >= maxStep - 1e-6) break;
                hi = std::min(maxStep, hi * 2.5);
            }
            if (lo < maxStep - 1e-6) {
                for (int it = 0; it < 7; ++it) {
                    double mid = 0.5 * (lo + hi);
                    if (isFreeAt(idx, ux * mid, uy * mid)) lo = mid;
                    else hi = mid;
                }
            }
            if (lo > 0.04) applyShift(idx, ux * lo, uy * lo);
        };

        // 9-direction gravity shake (cardinal + 4 diagonal slides unlock slanted garment seams!)
        const double dirs[9][2] = {
            {-1.0, 0.0}, {-0.8660254, -0.5}, {-0.8660254,  0.5},
            { 0.0, -1.0}, {-1.0, 0.0}, { 0.0,  1.0},
            {-0.7071068, -0.7071068}, {-0.7071068,  0.7071068}, {-1.0, 0.0}
        };
        std::vector<int> ord(M);
        std::iota(ord.begin(), ord.end(), 0);

        for (int p = 0; p < 9; ++p) {
            if (std::chrono::steady_clock::now() >= deadline) break;
            double ux = dirs[p][0], uy = dirs[p][1];
            std::sort(ord.begin(), ord.end(), [&](int a, int b) {
                double pa = shapes[a].minX * ux + shapes[a].minY * uy;
                double pb = shapes[b].minX * ux + shapes[b].minY * uy;
                return pa > pb;
            });
            for (int idx : ord) {
                if (std::chrono::steady_clock::now() >= deadline) break;
                slideDir(idx, ux, uy);
            }
        }

        double newMaxX = 0.0;
        for (const auto& s : shapes) newMaxX = std::max(newMaxX, s.maxX);
        if (newMaxX >= origMaxX - 0.5 && !(allowInterior && totalShift > 1.0)) return 0.0;

        // Rebuild DynamicSlabGrid from continuously-compacted ExactShapes (strictly conservative via merged[r]!)
        st.grid.clear();
        for (size_t i = 0; i < M; ++i) {
            auto& it = st.items[i];
            const auto& es = shapes[i];
            it.row = std::max(0, (int)std::lround((it.y - EDGE_PAD) / SLAB_PITCH));
            it.rMin = std::max(0, (int)std::floor((es.minY - EDGE_PAD - SLAB_PAD) / SLAB_PITCH));
            it.rMax = std::min(st.grid.numRows - 1, (int)std::ceil((es.maxY - EDGE_PAD + SLAB_PAD) / SLAB_PITCH) + 1);
            st.grid.addWorldShape(it.uid, es);
        }
        st.grid.recomputeActiveMaxX();
        return std::max(0.0, origMaxX - newMaxX);
    }

    // ======================== Right-Tail Contiguous Window Rebuild Expand ========================
    bool tailRebuildExpand(HFPRState& st, const std::vector<int>& hierarchy, double stripW,
                           const std::chrono::steady_clock::time_point& deadline, std::mt19937& rng) {
        if (st.items.empty() || std::chrono::steady_clock::now() >= deadline) return false;
        double maxX = 0.0;
        for (const auto& it : st.items) {
            maxX = std::max(maxX, it.x + allVars[it.typeIdx][it.varIdx].w);
        }
        double cutX = std::max(0.0, maxX - stripW);
        if (cutX < 200.0) return false;

        HFPRState trial = st;
        std::vector<int> todo;
        for (int ti : hierarchy) {
            for (int c = 0; c < prob.pieces[ti].quantity; ++c) todo.push_back(ti);
        }
        for (size_t i = trial.items.size(); i-- > 0;) {
            const auto& it = trial.items[i];
            if (it.x + allVars[it.typeIdx][it.varIdx].w > cutX) {
                todo.push_back(it.typeIdx);
                removeLiveItemByIndex(trial, i);
            }
        }
        if (todo.size() > 95) return false;

        std::sort(todo.begin(), todo.end(), [&](int a, int b) {
            bool sa = isLongStrip[a], sb = isLongStrip[b];
            if (sa != sb) return !sa;
            return prob.pieces[a].area > prob.pieces[b].area;
        });

        std::vector<int> stillMissing;
        std::vector<bool> typeFailed(prob.pieces.size(), false);
        std::vector<std::vector<std::vector<double>>> hints(prob.pieces.size());
        for (int ti : todo) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            if (typeFailed[ti]) { stillMissing.push_back(ti); continue; }
            if (hints[ti].empty()) {
                hints[ti].assign(allVars[ti].size(), std::vector<double>(trial.grid.numRows, EDGE_PAD));
            }
            int cm = isLongStrip[ti] ? 1 : 0;
            bool ok = placeSingle(trial, ti, extVarIdx[ti], 1, (double)prob.L, cm, &hints[ti]);
            if (!ok && !diagVarIdx[ti].empty()) {
                ok = placeSingle(trial, ti, diagVarIdx[ti], 2, (double)prob.L, cm, nullptr);
            }
            if (!ok) {
                typeFailed[ti] = true;
                stillMissing.push_back(ti);
            }
        }

        if (stillMissing.empty()) {
            trial.grid.recomputeActiveMaxX();
            st = std::move(trial);
            return true;
        }
        if (stillMissing.size() <= 8 && std::chrono::steady_clock::now() < deadline) {
            double outE = 1e18;
            if (tryGlobalUpwardExpand(trial, stillMissing, hierarchy, deadline, rng, outE)) {
                st = std::move(trial);
                return true;
            }
        }
        return false;
    }

    // ======================== Warm-Started Umetani GLS Overlap Minimization ========================
    // Breaks the constructive zero-overlap jamming barrier by force-inserting missing pieces
    // (optionally with uniform horizontal pre-compression), then iteratively minimizing weighted
    // exact concave penetration depth with Guided Local Search penalty updates until overlap == 0!
    bool glsSeparationExpand(HFPRState& st,
                             const std::vector<int>& missingIn,
                             bool preCompress,
                             const std::chrono::steady_clock::time_point& deadline,
                             std::mt19937& rng) {
        if (missingIn.empty()) return true;
        if (missingIn.size() > 8 || st.items.size() + missingIn.size() > 650) return false;
        if (std::chrono::steady_clock::now() >= deadline) return false;

        double placedArea = 0.0, missArea = 0.0;
        for (const auto& it : st.items) placedArea += prob.pieces[it.typeIdx].area;
        for (int ti : missingIn) missArea += prob.pieces[ti].area;
        if (placedArea + missArea > (double)prob.L * prob.W * 0.998) return false;

        constexpr double GLS_GAP = 1.0025;
        constexpr double GLS_PAD = 0.002;
        constexpr int BUCKET = 250;
        int bnx = prob.L / BUCKET + 2;
        int bny = prob.W / BUCKET + 2;

        std::vector<LiveItem> wItems = st.items;
        if (preCompress && !wItems.empty()) {
            double origMaxX = 0.0;
            for (const auto& it : wItems) {
                origMaxX = std::max(origMaxX, it.x + allVars[it.typeIdx][it.varIdx].w);
            }
            double needX = std::clamp(missArea / std::max(1.0, (double)prob.W) * 1.15, 25.0, 220.0);
            // Localized right-region compression when layout has > 140 pieces so GLS wave stays fast & focused!
            double splitX = (wItems.size() > 140) ? (origMaxX * 0.48) : GLS_PAD;
            double span = std::max(1.0, origMaxX - splitX);
            double alpha = std::clamp((span - needX) / span, 0.92, 0.992);
            if (alpha < 0.996) {
                for (auto& it : wItems) {
                    if (it.x <= splitX) continue;
                    const auto& sv = allVars[it.typeIdx][it.varIdx];
                    it.x = std::clamp(splitX + (it.x - splitX) * alpha, GLS_PAD, (double)prob.L - GLS_PAD - sv.w);
                }
            }
        }

        std::vector<ExactShape> shapes;
        shapes.reserve(wItems.size() + missingIn.size());
        for (const auto& it : wItems) {
            const auto& sv = allVars[it.typeIdx][it.varIdx];
            shapes.push_back(ExactShape::fromPlacement(prob.pieces[it.typeIdx], sv.angle, it.x - sv.minX, it.y - sv.minY));
        }

        std::vector<std::vector<int>> buckets((size_t)bnx * bny);
        std::vector<int> stamp(wItems.size() + missingIn.size(), 0);
        int curStamp = 0;

        auto addBucket = [&](int idx) {
            const auto& s = shapes[idx];
            int x0 = std::max(0, (int)std::floor((s.minX - 2.0) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((s.maxX + 2.0) / BUCKET));
            int y0 = std::max(0, (int)std::floor((s.minY - 2.0) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((s.maxY + 2.0) / BUCKET));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    buckets[(size_t)y * bnx + x].push_back(idx);
        };
        auto removeBucket = [&](int idx) {
            const auto& s = shapes[idx];
            int x0 = std::max(0, (int)std::floor((s.minX - 2.0) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((s.maxX + 2.0) / BUCKET));
            int y0 = std::max(0, (int)std::floor((s.minY - 2.0) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((s.maxY + 2.0) / BUCKET));
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    auto& b = buckets[(size_t)y * bnx + x];
                    for (size_t k = 0; k < b.size(); ++k) {
                        if (b[k] == idx) { b[k] = b.back(); b.pop_back(); break; }
                    }
                }
            }
        };
        for (size_t i = 0; i < shapes.size(); ++i) addBucket((int)i);

        // Step 1: Force-insert missing pieces (largest area first) at minimum-penetration positions
        std::vector<int> missing = missingIn;
        std::sort(missing.begin(), missing.end(), [&](int a, int b) {
            return prob.pieces[a].area > prob.pieces[b].area;
        });
        std::uniform_real_distribution<double> u01(0.0, 1.0);

        for (int ti : missing) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            const auto& vlist = extVarIdx[ti];
            int bestVi = -1;
            double bestX = GLS_PAD, bestY = GLS_PAD, bestPen = 1e30;
            ExactShape bestShape;

            int vCap = std::min<int>((int)vlist.size(), 8);
            for (int vk = 0; vk < vCap && bestPen > 1e-9; ++vk) {
                int vi = vlist[vk];
                const auto& sv = allVars[ti][vi];
                if (sv.w > prob.L - 2.0 * GLS_PAD || sv.h > prob.W - 2.0 * GLS_PAD) continue;
                double maxX = (double)prob.L - GLS_PAD - sv.w;
                double maxY = (double)prob.W - GLS_PAD - sv.h;
                ExactShape baseS = ExactShape::fromPlacement(prob.pieces[ti], sv.angle, -sv.minX, -sv.minY);

                auto tryPos = [&](double cx, double cy) {
                    cx = std::clamp(cx, GLS_PAD, maxX);
                    cy = std::clamp(cy, GLS_PAD, maxY);
                    int x0 = std::max(0, (int)std::floor((cx - GLS_GAP) / BUCKET));
                    int x1 = std::min(bnx - 1, (int)std::floor((cx + sv.w + GLS_GAP) / BUCKET));
                    int y0 = std::max(0, (int)std::floor((cy - GLS_GAP) / BUCKET));
                    int y1 = std::min(bny - 1, (int)std::floor((cy + sv.h + GLS_GAP) / BUCKET));
                    ++curStamp;
                    double penSum = 0.0;
                    for (int by = y0; by <= y1; ++by) {
                        for (int bx = x0; bx <= x1; ++bx) {
                            for (int nb : buckets[(size_t)by * bnx + bx]) {
                                if (stamp[nb] == curStamp) continue;
                                stamp[nb] = curStamp;
                                double p, px, py;
                                if (exactPenetrationOffset(baseS, cx, cy, shapes[nb], GLS_GAP, p, px, py)) {
                                    penSum += p;
                                    if (penSum >= bestPen - 1e-9) return;
                                }
                            }
                        }
                    }
                    if (penSum < bestPen - 1e-9) {
                        bestPen = penSum;
                        bestVi = vi;
                        bestX = cx;
                        bestY = cy;
                    }
                };

                // Right frontier strip samples (8 vertical positions x 2 depths)
                for (int sy = 0; sy < 8 && bestPen > 1e-9; ++sy) {
                    double cy = (maxY > GLS_PAD) ? (GLS_PAD + (maxY - GLS_PAD) * sy / 7.0) : GLS_PAD;
                    tryPos(maxX, cy);
                    if (bestPen > 1e-9 && maxX > sv.w * 0.5) tryPos(maxX - sv.w * 0.45, cy);
                }
                // Interior / right-half random samples
                for (int s = 0; s < 10 && bestPen > 1e-9; ++s) {
                    double rx = GLS_PAD + (maxX - GLS_PAD) * (0.35 + 0.65 * u01(rng));
                    double ry = GLS_PAD + (maxY - GLS_PAD) * u01(rng);
                    tryPos(rx, ry);
                }
            }
            if (bestVi < 0) return false;
            const auto& sv = allVars[ti][bestVi];
            LiveItem li;
            li.typeIdx = ti;
            li.varIdx = bestVi;
            li.x = bestX;
            li.y = bestY;
            wItems.push_back(li);
            shapes.push_back(ExactShape::fromPlacement(prob.pieces[ti], sv.angle, bestX - sv.minX, bestY - sv.minY));
            addBucket((int)shapes.size() - 1);
        }

        // Step 2: Build initial sparse conflict graph & GLS weights
        int M = (int)shapes.size();
        struct CEdge { int nb; double pen; double px; double py; };
        std::vector<std::vector<CEdge>> adj(M);
        std::unordered_map<uint64_t, float> glsW;
        glsW.reserve(128);
        auto pairKey = [](int u, int v) -> uint64_t {
            if (u > v) std::swap(u, v);
            return (uint64_t(u) << 20) | uint64_t(v);
        };
        auto getW = [&](int u, int v) -> double {
            auto it = glsW.find(pairKey(u, v));
            return (it == glsW.end()) ? 1.0 : (double)it->second;
        };

        double totalPen = 0.0, totalWPen = 0.0;
        for (int i = 0; i < M; ++i) {
            const auto& s = shapes[i];
            int x0 = std::max(0, (int)std::floor((s.minX - GLS_GAP) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((s.maxX + GLS_GAP) / BUCKET));
            int y0 = std::max(0, (int)std::floor((s.minY - GLS_GAP) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((s.maxY + GLS_GAP) / BUCKET));
            ++curStamp;
            for (int by = y0; by <= y1; ++by) {
                for (int bx = x0; bx <= x1; ++bx) {
                    for (int nb : buckets[(size_t)by * bnx + bx]) {
                        if (nb <= i || stamp[nb] == curStamp) continue;
                        stamp[nb] = curStamp;
                        double p, px, py;
                        if (exactPenetrationOffset(s, 0.0, 0.0, shapes[nb], GLS_GAP, p, px, py)) {
                            adj[i].push_back({nb, p, px, py});
                            adj[nb].push_back({i, p, -px, -py});
                            totalPen += p;
                            totalWPen += p;
                        }
                    }
                }
            }
        }

        auto evalShapeMove = [&](int idx, const ExactShape& baseS, double dx, double dy,
                                 double cutoffW, double& outW, double& outRaw) -> bool {
            double nMinX = baseS.minX + dx, nMaxX = baseS.maxX + dx;
            double nMinY = baseS.minY + dy, nMaxY = baseS.maxY + dy;
            if (nMinX < GLS_PAD - 1e-9 || nMaxX > prob.L - GLS_PAD + 1e-9 ||
                nMinY < GLS_PAD - 1e-9 || nMaxY > prob.W - GLS_PAD + 1e-9) return false;
            int x0 = std::max(0, (int)std::floor((nMinX - GLS_GAP) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((nMaxX + GLS_GAP) / BUCKET));
            int y0 = std::max(0, (int)std::floor((nMinY - GLS_GAP) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((nMaxY + GLS_GAP) / BUCKET));
            ++curStamp;
            double ws = 0.0, rs = 0.0;
            for (int by = y0; by <= y1; ++by) {
                for (int bx = x0; bx <= x1; ++bx) {
                    for (int nb : buckets[(size_t)by * bnx + bx]) {
                        if (nb == idx || stamp[nb] == curStamp) continue;
                        stamp[nb] = curStamp;
                        double p, px, py;
                        if (exactPenetrationOffset(baseS, dx, dy, shapes[nb], GLS_GAP, p, px, py)) {
                            double w = getW(idx, nb);
                            ws += w * p;
                            rs += p;
                            if (ws >= cutoffW) return false;
                        }
                    }
                }
            }
            outW = ws;
            outRaw = rs;
            return true;
        };

        auto commitMove = [&](int idx, int newVi, double newX, double newY, const ExactShape& newS) {
            removeBucket(idx);
            for (const auto& e : adj[idx]) {
                double w = getW(idx, e.nb);
                totalPen -= e.pen;
                totalWPen -= w * e.pen;
                auto& nlist = adj[e.nb];
                for (size_t k = 0; k < nlist.size(); ++k) {
                    if (nlist[k].nb == idx) { nlist[k] = nlist.back(); nlist.pop_back(); break; }
                }
            }
            adj[idx].clear();
            wItems[idx].varIdx = newVi;
            wItems[idx].x = newX;
            wItems[idx].y = newY;
            shapes[idx] = newS;
            addBucket(idx);

            const auto& s = shapes[idx];
            int x0 = std::max(0, (int)std::floor((s.minX - GLS_GAP) / BUCKET));
            int x1 = std::min(bnx - 1, (int)std::floor((s.maxX + GLS_GAP) / BUCKET));
            int y0 = std::max(0, (int)std::floor((s.minY - GLS_GAP) / BUCKET));
            int y1 = std::min(bny - 1, (int)std::floor((s.maxY + GLS_GAP) / BUCKET));
            ++curStamp;
            for (int by = y0; by <= y1; ++by) {
                for (int bx = x0; bx <= x1; ++bx) {
                    for (int nb : buckets[(size_t)by * bnx + bx]) {
                        if (nb == idx || stamp[nb] == curStamp) continue;
                        stamp[nb] = curStamp;
                        double p, px, py;
                        if (exactPenetrationOffset(s, 0.0, 0.0, shapes[nb], GLS_GAP, p, px, py)) {
                            double w = getW(idx, nb);
                            adj[idx].push_back({nb, p, px, py});
                            adj[nb].push_back({idx, p, -px, -py});
                            totalPen += p;
                            totalWPen += w * p;
                        }
                    }
                }
            }
            if (totalPen < 0.0) totalPen = 0.0;
            if (totalWPen < 0.0) totalWPen = 0.0;
        };

        auto shiftShapeInPlace = [&](ExactShape s, double dx, double dy) {
            s.minX += dx; s.maxX += dx; s.minY += dy; s.maxY += dy;
            if (s.isCircle) { s.cx += dx; s.cy += dy; }
            else {
                for (auto& p : s.poly.v) { p.x += dx; p.y += dy; }
                for (auto& e : s.poly.edges) {
                    e.a.x += dx; e.a.y += dy; e.b.x += dx; e.b.y += dy;
                    e.minX += dx; e.maxX += dx; e.minY += dy; e.maxY += dy;
                }
                s.poly.minX = s.minX; s.poly.maxX = s.maxX;
                s.poly.minY = s.minY; s.poly.maxY = s.maxY;
            }
            return s;
        };

        // Step 3: Fast Umetani GLS Separation Loop
        std::vector<int> tabuUntil(M, 0);
        double bestRawTotal = totalPen;
        int stuck = 0, noImpStreak = 0, glsUpdates = 0;

        for (int iter = 0; iter < 520 && totalPen > 1e-9; ++iter) {
            if ((iter & 7) == 0 && std::chrono::steady_clock::now() >= deadline) break;

            // Periodic drift-proof exact recompute when close to zero
            if (totalPen < 1e-4) {
                double checkP = 0.0;
                for (int i = 0; i < M; ++i)
                    for (const auto& e : adj[i]) if (e.nb > i) checkP += e.pen;
                totalPen = checkP;
                if (totalPen <= 1e-9) break;
            }

            // Pick highest-weighted colliding piece (preferring non-tabu)
            int pick = -1, fallback = -1;
            double bestScore = -1.0, fbScore = -1.0;
            for (int i = 0; i < M; ++i) {
                if (adj[i].empty()) continue;
                double ws = 0.0;
                for (const auto& e : adj[i]) ws += getW(i, e.nb) * e.pen;
                double sc = ws * (0.90 + 0.20 * u01(rng));
                if (iter >= tabuUntil[i]) {
                    if (sc > bestScore) { bestScore = sc; pick = i; }
                }
                if (sc > fbScore) { fbScore = sc; fallback = i; }
            }
            if (pick < 0) pick = fallback;
            if (pick < 0) break;

            const auto& curS = shapes[pick];
            int ti = wItems[pick].typeIdx;
            int curVi = wItems[pick].varIdx;
            double curW = 0.0, curRaw = 0.0, rx = 0.0, ry = 0.0, maxP = 0.0;
            int worstNb = -1;
            double worstW = -1.0;
            for (const auto& e : adj[pick]) {
                double wp = getW(pick, e.nb) * e.pen;
                curW += wp;
                curRaw += e.pen;
                rx += wp * e.px;
                ry += wp * e.py;
                if (e.pen > maxP) maxP = e.pen;
                if (wp > worstW) { worstW = wp; worstNb = e.nb; }
            }
            double rn = std::hypot(rx, ry);
            double ux = (rn > 1e-9) ? (rx / rn) : -1.0;
            double uy = (rn > 1e-9) ? (ry / rn) : 0.0;

            double minDx = GLS_PAD - curS.minX;
            double maxDx = (prob.L - GLS_PAD) - curS.maxX;
            double minDy = GLS_PAD - curS.minY;
            double maxDy = (prob.W - GLS_PAD) - curS.maxY;

            bool improved = false;
            bool isRotBest = false;
            int bestVi = curVi;
            double bestDx = 0.0, bestDy = 0.0;
            double bestNewX = wItems[pick].x, bestNewY = wItems[pick].y;
            ExactShape bestRotS;
            double bestCandW = curW - 1e-7;
            double bestCandRaw = curRaw;

            auto probeDelta = [&](double dx, double dy) {
                dx = std::clamp(dx, minDx, maxDx);
                dy = std::clamp(dy, minDy, maxDy);
                if (std::fabs(dx) < 1e-3 && std::fabs(dy) < 1e-3) return;
                double wv, rv;
                if (evalShapeMove(pick, curS, dx, dy, bestCandW + 1e-7, wv, rv)) {
                    if (wv < bestCandW - 1e-7 || (wv <= bestCandW + 1e-7 && rv < bestCandRaw - 1e-6)) {
                        bestCandW = wv;
                        bestCandRaw = rv;
                        bestDx = dx;
                        bestDy = dy;
                        isRotBest = false;
                        improved = true;
                    }
                }
            };

            // Group A: Repulsion ray + perpendicular groove-escape slides
            double baseStep = std::max(1.5, maxP);
            for (double sc : {0.65, 1.08, 1.55, 2.35}) {
                probeDelta(ux * baseStep * sc, uy * baseStep * sc);
            }
            double perp1 = std::max(6.0, 1.15 * baseStep);
            double perp2 = std::max(22.0, 2.3 * baseStep);
            probeDelta(-uy * perp1,  ux * perp1);
            probeDelta( uy * perp1, -ux * perp1);
            probeDelta(-uy * perp2,  ux * perp2);
            probeDelta( uy * perp2, -ux * perp2);

            // Group B: Exact clearance jumps around worst colliding neighbor
            if (worstNb >= 0) {
                const auto& nbS = shapes[worstNb];
                probeDelta((nbS.minX - GLS_GAP) - curS.maxX, 0.0);
                probeDelta((nbS.maxX + GLS_GAP) - curS.minX, 0.0);
                probeDelta(0.0, (nbS.minY - GLS_GAP) - curS.maxY);
                probeDelta(0.0, (nbS.maxY + GLS_GAP) - curS.minY);
            }

            // Group C: Cardinal & diagonal probes (extra leftward step to drain slack)
            double cStep = std::max(2.5, 1.08 * baseStep);
            probeDelta(-cStep, 0.0);
            probeDelta(-std::max(14.0, 2.1 * baseStep), 0.0);
            probeDelta( cStep, 0.0);
            probeDelta(0.0, -cStep);
            probeDelta(0.0,  cStep);
            double dStep = std::max(5.0, 1.15 * baseStep) * 0.70710678;
            probeDelta(-dStep, -dStep);
            probeDelta(-dStep,  dStep);
            probeDelta( dStep, -dStep);
            probeDelta( dStep,  dStep);

            // Group D: Orientation flip/rotation around center when needed
            if ((!improved || (iter % 3 == 0)) && !prob.pieces[ti].isCircle) {
                double cx = 0.5 * (curS.minX + curS.maxX);
                double cy = 0.5 * (curS.minY + curS.maxY);
                const auto& vlist = extVarIdx[ti];
                int vLim = std::min<int>((int)vlist.size(), 6);
                for (int vk = 0; vk < vLim; ++vk) {
                    int nvi = vlist[vk];
                    if (nvi == curVi) continue;
                    const auto& sv = allVars[ti][nvi];
                    if (sv.w > prob.L - 2.0 * GLS_PAD || sv.h > prob.W - 2.0 * GLS_PAD) continue;
                    double nx = std::clamp(cx - 0.5 * sv.w, GLS_PAD, prob.L - GLS_PAD - sv.w);
                    double ny = std::clamp(cy - 0.5 * sv.h, GLS_PAD, prob.W - GLS_PAD - sv.h);
                    ExactShape rs = ExactShape::fromPlacement(prob.pieces[ti], sv.angle, nx - sv.minX, ny - sv.minY);
                    double wv, rv;
                    if (evalShapeMove(pick, rs, 0.0, 0.0, bestCandW + 1e-7, wv, rv)) {
                        if (wv < bestCandW - 1e-7 || (wv <= bestCandW + 1e-7 && rv < bestCandRaw - 1e-6)) {
                            bestCandW = wv;
                            bestCandRaw = rv;
                            bestVi = nvi;
                            bestNewX = nx;
                            bestNewY = ny;
                            bestRotS = std::move(rs);
                            isRotBest = true;
                            improved = true;
                        }
                    }
                }
            }

            if (improved) {
                if (isRotBest) {
                    commitMove(pick, bestVi, bestNewX, bestNewY, bestRotS);
                } else {
                    ExactShape moved = shiftShapeInPlace(curS, bestDx, bestDy);
                    commitMove(pick, curVi, wItems[pick].x + bestDx, wItems[pick].y + bestDy, moved);
                }
                tabuUntil[pick] = iter + 2;
                noImpStreak = 0;
                if (totalPen < bestRawTotal - 1e-4) {
                    bestRawTotal = totalPen;
                    stuck = 0;
                } else {
                    stuck++;
                }
            } else {
                tabuUntil[pick] = iter + 4;
                noImpStreak++;
                stuck++;
            }

            // Umetani GLS penalty weight update on true local minimum / stagnation
            if (noImpStreak >= 2 || stuck >= 5) {
                noImpStreak = 0;
                double maxUtil = -1.0;
                for (int u = 0; u < M; ++u) {
                    for (const auto& e : adj[u]) {
                        if (e.nb <= u) continue;
                        double ut = e.pen / (1.0 + getW(u, e.nb));
                        if (ut > maxUtil) maxUtil = ut;
                    }
                }
                if (maxUtil > 0.0) {
                    double thr = 0.85 * maxUtil;
                    for (int u = 0; u < M; ++u) {
                        for (const auto& e : adj[u]) {
                            if (e.nb <= u) continue;
                            double w = getW(u, e.nb);
                            if (e.pen / (1.0 + w) >= thr) {
                                uint64_t pk = pairKey(u, e.nb);
                                glsW[pk] = (float)(w + 1.0);
                                totalWPen += e.pen;
                            }
                        }
                    }
                    glsUpdates++;
                    if (glsUpdates % 12 == 0) {
                        for (auto& kv : glsW) kv.second = 1.0f + 0.75f * (kv.second - 1.0f);
                    }
                }
            }

            // Escape relocate kick when stuck in deep local minimum
            if (stuck >= 14) {
                stuck = 0;
                const auto& vlist = extVarIdx[ti];
                int kVi = curVi;
                double kX = wItems[pick].x, kY = wItems[pick].y, kBest = 1e30;
                ExactShape kShape;
                for (int s = 0; s < 10; ++s) {
                    int nvi = vlist[rng() % std::min<size_t>(vlist.size(), 6)];
                    const auto& sv = allVars[ti][nvi];
                    if (sv.w > prob.L - 2.0 * GLS_PAD || sv.h > prob.W - 2.0 * GLS_PAD) continue;
                    double nx = GLS_PAD + (prob.L - 2.0 * GLS_PAD - sv.w) * u01(rng);
                    double ny = GLS_PAD + (prob.W - 2.0 * GLS_PAD - sv.h) * u01(rng);
                    ExactShape rs = ExactShape::fromPlacement(prob.pieces[ti], sv.angle, nx - sv.minX, ny - sv.minY);
                    double wv, rv;
                    if (evalShapeMove(pick, rs, 0.0, 0.0, kBest, wv, rv)) {
                        if (rv < kBest) {
                            kBest = rv; kVi = nvi; kX = nx; kY = ny; kShape = std::move(rs);
                        }
                    }
                }
                if (kBest < 1e29) {
                    commitMove(pick, kVi, kX, kY, kShape);
                    tabuUntil[pick] = iter + 3;
                }
            }
        }

        // Exact final drift-proof verification!
        double finalPen = 0.0;
        for (int i = 0; i < M; ++i)
            for (const auto& e : adj[i]) if (e.nb > i) finalPen += e.pen;
        if (finalPen > 1e-9) return false;

        // Rebuild HFPRState from separated continuous shapes
        st.items.clear();
        st.grid.clear();
        std::fill(st.typeCounts.begin(), st.typeCounts.end(), 0);
        st.nextUid = 1;
        for (int i = 0; i < M; ++i) {
            addContinuousItem(st, wItems[i].typeIdx, wItems[i].varIdx, wItems[i].x, wItems[i].y);
        }
        st.grid.recomputeActiveMaxX();
        stats.upwardGains++;
        return true;
    }

    // ======================== Skyline Beam HFPR (Width-4 Beam on Major Paired Layers + HFPR Evict/Rearrange) ========================
    // Combines V3+'s diagonal paired beam precision on major panels (84°/264°, 96°/276°, 171°/351°)
    // with HFPR's synchronized Frontier Eviction, Rearrange & Upward Re-Insertion Probe!
    template <typename CommitFn>
    int runBeamHFPR(HFPRState& st,
                    const std::vector<int>& hierarchy,
                    int initN,
                    bool useDiag,
                    bool deferStrips,
                    int stride,
                    double skyBias,
                    const std::chrono::steady_clock::time_point& deadline,
                    std::mt19937& rng,
                    int currentBestN,
                    CommitFn&& tryCommit,
                    HFPRState* outNearSt = nullptr,
                    std::vector<int>* outNearMiss = nullptr,
                    double* outNearEnergy = nullptr) {
        int K = (int)hierarchy.size();
        if (K == 0 || initN <= 0) return 0;
        auto expired = [&]() { return std::chrono::steady_clock::now() >= deadline; };

        // Split hierarchy into major non-strip types (seeded by paired Beam) and remaining types (filled by HFPR)
        std::vector<int> majorLayers, fillLayers;
        for (int ti : hierarchy) {
            if (isMajorType[ti] && !(deferStrips && isLongStrip[ti]) && !prob.pieces[ti].isCircle) {
                majorLayers.push_back(ti);
            } else {
                fillLayers.push_back(ti);
            }
        }
        if (majorLayers.empty()) {
            return runFourPhaseHFPR(st, hierarchy, initN, 0, 0, true, useDiag, deferStrips, stride, skyBias,
                                    deadline, rng, currentBestN, tryCommit);
        }
        // Sort fillLayers descending by unit area so deferred long strips (e.g. 456x42)
        // claim unbroken top/bottom corridors BEFORE tiny fillers fragment those corridors!
        std::sort(fillLayers.begin(), fillLayers.end(), [&](int a, int b) {
            return prob.pieces[a].area > prob.pieces[b].area;
        });

        // Skip Skyline Beam when major group count is huge (e.g. 200+ sets where Block Strategy + ALNS dominates!)
        int estGroups = 0;
        for (int ti : majorLayers) estGroups += (initN * prob.pieces[ti].quantity + 1) / 2;
        if (estGroups > 180) return 0;

        // Build grouped units for a given N using majorLayers (paired same-type!)
        auto buildBeamForN = [&](int targetN, HFPRState& outSt) -> bool {
            struct Group { int ti; bool paired; };
            std::vector<Group> groups;
            for (int ti : majorLayers) {
                int cnt = targetN * prob.pieces[ti].quantity;
                const auto& plist = useDiag ? diagPairs[ti] : basePairs[ti];
                bool canPair = !plist.empty();
                for (int i = 0; i < cnt; ++i) {
                    if (canPair && i + 1 < cnt) {
                        groups.push_back({ti, true});
                        ++i;
                    } else {
                        groups.push_back({ti, false});
                    }
                }
            }

            struct BeamNode {
                std::vector<double> edge;
                struct PlacedRec { int ti, vi; double x; int row; };
                std::vector<PlacedRec> placed;
                double loss = 0.0, area = 0.0, end = 0.0;
                int missed = 0;
            };

            int numRows = st.grid.numRows;
            std::vector<BeamNode> beam(1);
            beam[0].edge.assign(numRows, -SLAB_GAP);

            for (size_t gi = 0; gi < groups.size(); ++gi) {
                if (expired()) return false;
                const auto& grp = groups[gi];
                int width = (gi < 18 || gi % 14 == 0) ? 4 : 1;
                std::vector<BeamNode> next;

                const auto& plist = useDiag ? diagPairs[grp.ti] : basePairs[grp.ti];
                const auto& vlist = useDiag ? diagVarIdx[grp.ti] : baseVarIdx[grp.ti];

                for (const auto& parent : beam) {
                    struct Move {
                        bool isPair;
                        int idx; // pair index or var index
                        double x;
                        int row;
                        double cost, rise, w;
                    };
                    std::vector<Move> moves;

                    auto evalCandidate = [&](const SlabVariant& sv, bool isPair, int idx) {
                        if (sv.w > prob.L - 2 * EDGE_PAD || sv.h > prob.W - 2 * EDGE_PAD) return;
                        int maxRow = (int)std::floor(((double)prob.W - 2 * EDGE_PAD - sv.h) / SLAB_PITCH);
                        int ns = (int)sv.left.size();
                        struct RowCand { double x; int row; double rough; };
                        std::vector<RowCand> rcands;

                        for (int row = 0; row <= maxRow; row += stride) {
                            if (row + ns > numRows) break;
                            double x = EDGE_PAD, sumE = 0.0;
                            int activeCnt = 0;
                            for (int s = 0; s < ns; ++s) {
                                if (sv.bands[s].empty()) continue;
                                double e = parent.edge[row + s];
                                x = std::max(x, e + SLAB_GAP - sv.left[s]);
                                sumE += e;
                                activeCnt++;
                            }
                            if (x + sv.w > prob.L - EDGE_PAD) continue;
                            double rough = x + sv.w + skyBias * (x - (activeCnt ? sumE / activeCnt : 0.0));
                            if (!rcands.empty() && row - rcands.back().row < std::max(2, ns / 4)) {
                                if (rough < rcands.back().rough) rcands.back() = {x, row, rough};
                            } else {
                                rcands.push_back({x, row, rough});
                            }
                        }
                        std::sort(rcands.begin(), rcands.end(), [](const RowCand& a, const RowCand& b) {
                            return a.rough < b.rough;
                        });
                        int take = std::min((int)rcands.size(), 3);
                        for (int k = 0; k < take; ++k) {
                            double x = rcands[k].x, rough = rcands[k].rough;
                            int row = rcands[k].row;
                            double waste = 0.0, rise = 0.0;
                            int contact = 0, frags = 0;
                            bool prevGap = false;
                            int activeCnt = 0;
                            for (int s = 0; s < ns; ++s) {
                                if (sv.bands[s].empty()) continue;
                                double e = parent.edge[row + s];
                                double sp = x + sv.left[s] - e - SLAB_GAP;
                                if (sp < 3.0) contact++;
                                if (sp > 3.0 && !prevGap) frags++;
                                prevGap = (sp > 3.0);
                                if (sp > 0.0) waste += sp * (sp < 20.0 ? 1.5 : 1.0);
                                rise += (x + sv.right[s] - e);
                                activeCnt++;
                            }
                            double bot = (row > 0 && !sv.bands[0].empty()) ? std::fabs(x + sv.right[0] - parent.edge[row - 1]) : 0.0;
                            double top = (row + ns < numRows && !sv.bands[ns - 1].empty()) ? std::fabs(x + sv.right[ns - 1] - parent.edge[row + ns]) : 0.0;
                            double cost = rough + (activeCnt ? (1.2 * waste - 14.0 * contact) / activeCnt : 0.0)
                                        + 0.07 * (bot + top) + 4.0 * frags;
                            moves.push_back({isPair, idx, x, row, cost, rise, sv.w});
                        }
                    };

                    if (grp.paired) {
                        for (size_t pi = 0; pi < plist.size(); ++pi) evalCandidate(plist[pi].combined, true, (int)pi);
                    } else {
                        for (int vi : vlist) evalCandidate(allVars[grp.ti][vi], false, vi);
                    }

                    std::sort(moves.begin(), moves.end(), [](const Move& a, const Move& b) { return a.cost < b.cost; });

                    int kept = 0;
                    int maxKeep = std::min(3, width);
                    std::vector<int> sigs;
                    for (const auto& mv : moves) {
                        int sig = (mv.row / 12) * 1000 + (int)std::lround(mv.w / 10.0);
                        if (std::find(sigs.begin(), sigs.end(), sig) != sigs.end()) continue;
                        sigs.push_back(sig);

                        BeamNode child;
                        child.edge = parent.edge;
                        child.placed = parent.placed;
                        child.missed = parent.missed;
                        if (mv.isPair) {
                            const auto& pv = plist[mv.idx];
                            const auto& comb = pv.combined;
                            for (size_t s = 0; s < comb.right.size(); ++s) {
                                if (!comb.bands[s].empty()) child.edge[mv.row + s] = mv.x + comb.right[s];
                            }
                            child.placed.push_back({grp.ti, pv.varA, mv.x + pv.offXA, mv.row + pv.offRowA});
                            child.placed.push_back({grp.ti, pv.varB, mv.x + pv.offXB, mv.row + pv.offRowB});
                        } else {
                            const auto& sv = allVars[grp.ti][mv.idx];
                            for (size_t s = 0; s < sv.right.size(); ++s) {
                                if (!sv.bands[s].empty()) child.edge[mv.row + s] = mv.x + sv.right[s];
                            }
                            child.placed.push_back({grp.ti, mv.idx, mv.x, mv.row});
                        }
                        child.end = std::max(parent.end, mv.x + mv.w);
                        child.area = parent.area + mv.rise * SLAB_PITCH;
                        child.loss = child.area / prob.W + child.end * 0.2 + mv.cost * 0.045 + child.missed * (double)prob.L;
                        next.push_back(std::move(child));
                        if (++kept >= maxKeep) break;
                    }
                    if (kept == 0) {
                        BeamNode missNode = parent;
                        missNode.missed += grp.paired ? 2 : 1;
                        missNode.loss += (double)prob.L;
                        next.push_back(std::move(missNode));
                    }
                }
                std::sort(next.begin(), next.end(), [](const BeamNode& a, const BeamNode& b) { return a.loss < b.loss; });
                if ((int)next.size() > width) next.resize(width);
                beam = std::move(next);
            }

            if (beam.empty()) return false;
            const auto& top = beam[0];
            outSt = HFPRState(prob.L, prob.W, (int)prob.pieces.size());
            for (const auto& pr : top.placed) {
                addLiveItem(outSt, pr.ti, pr.vi, pr.x, pr.row);
                stats.pairPlacements++;
            }
            outSt.grid.recomputeActiveMaxX();
            return top.missed == 0;
        };

        // Run Beam seeding for majorLayers, starting at initN
        bool beamClean = buildBeamForN(initN, st);
        int curN = initN;
        for (int ti : majorLayers) {
            curN = std::min(curN, st.typeCounts[ti] / prob.pieces[ti].quantity);
        }
        stats.phase1SeededN = curN;
        if (verboseTrace && currentBestN > 0 && initN == currentBestN + 1 && !beamClean) {
            std::cerr << "[HFPR Beam] target=" << initN << " major incomplete (curN=" << curN << ")\n";
        }
        if (curN <= 0) return 0;

        // Trim any excess major pieces above curN
        int lastMajorH = (int)majorLayers.size() - 1;
        std::vector<int> beamHierarchy = majorLayers;
        beamHierarchy.insert(beamHierarchy.end(), fillLayers.begin(), fillLayers.end());
        evictOneFrontierSlice(st, beamHierarchy, lastMajorH, curN);

        // Now fill deferred strips + small fillers; for long narrow strips (aspect >= 7:1),
        // use costMode=1 (minimize x, not x+w!) so 456x42 strips slide HORIZONTALLY into edge cracks
        // instead of standing vertically and eating up the right frontier!
        std::vector<int> missingFill;
        if (currentBestN > 0 && curN == currentBestN + 1) {
            for (int h = (int)majorLayers.size(); h < K; ++h) {
                if (expired()) return 0;
                int tk = beamHierarchy[h];
                int qk = prob.pieces[tk].quantity;
                int fillCostMode = isLongStrip[tk] ? 1 : 0;
                const auto& vlist = baseVarIdx[tk];
                std::vector<std::vector<double>> hintsK(allVars[tk].size(), std::vector<double>(st.grid.numRows, EDGE_PAD));
                int need = curN * qk;
                for (int c = 0; c < need && !expired(); ++c) {
                    bool ok = placeSingle(st, tk, vlist, 1, (double)prob.L, fillCostMode, &hintsK);
                    if (!ok && !expired()) ok = placeSingle(st, tk, extVarIdx[tk], 1, (double)prob.L, fillCostMode, nullptr);
                    if (!ok && useDiag && !expired()) ok = placeSingle(st, tk, diagVarIdx[tk], 2, (double)prob.L, fillCostMode, nullptr);
                    if (!ok) {
                        for (int rem = c; rem < need; ++rem) missingFill.push_back(tk);
                        break;
                    }
                }
            }
            if (!missingFill.empty()) {
                if (verboseTrace) {
                    std::cerr << "[HFPR Beam] target=" << curN << " fill missing=" << missingFill.size() << " [";
                    size_t showN = std::min<size_t>(missingFill.size(), 12);
                    for (size_t mi = 0; mi < showN; ++mi) {
                        if (mi) std::cerr << ",";
                        std::cerr << prob.pieces[missingFill[mi]].id;
                    }
                    if (missingFill.size() > showN) std::cerr << ",+" << (missingFill.size() - showN) << " more";
                    std::cerr << "] maxX=" << std::fixed << std::setprecision(1) << st.grid.activeMaxX << "\n";
                }
                // Try a fast exact continuous squeeze on the nearly-full layout before ALNS!
                if ((int)missingFill.size() <= 24 && !expired()) {
                    auto postCompDl = std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(120));
                    double postGain = exactContinuousCompact(st, postCompDl, true);
                    if (postGain > 0.5) stats.continuousGainMm += postGain;
                    std::vector<int> still;
                    std::vector<bool> failedT(prob.pieces.size(), false);
                    for (int tk : missingFill) {
                        if (failedT[tk] || expired()) { still.push_back(tk); continue; }
                        int cm = isLongStrip[tk] ? 1 : 0;
                        bool ok = placeSingle(st, tk, extVarIdx[tk], 1, (double)prob.L, cm, nullptr);
                        if (!ok && useDiag && !expired()) ok = placeSingle(st, tk, diagVarIdx[tk], 2, (double)prob.L, cm, nullptr);
                        if (!ok) { failedT[tk] = true; still.push_back(tk); }
                    }
                    missingFill = std::move(still);
                }
                if (!missingFill.empty() && (int)missingFill.size() <= 24 && !expired()) {
                    auto repairDl = std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(650));
                    double outE = 1e18;
                    if (tryGlobalUpwardExpand(st, missingFill, beamHierarchy, repairDl, rng, outE)) {
                        missingFill.clear();
                    } else if (missingFill.size() <= 4 && !expired()) {
                        auto glsDl = std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(100));
                        HFPRState gw = st;
                        if (glsSeparationExpand(gw, missingFill, false, glsDl, rng)) {
                            st = std::move(gw);
                            missingFill.clear();
                        }
                    }
                    if (!missingFill.empty() && outNearSt && outNearMiss && outNearEnergy) {
                        *outNearSt = st;
                        *outNearMiss = missingFill;
                        *outNearEnergy = outE;
                    }
                }
                if (!missingFill.empty()) return 0;
            }
        } else {
            // Full HFPR Phase 2 with Synchronized Frontier Eviction when exploring from scratch
            for (int h = (int)majorLayers.size(); h < K; ++h) {
                if (expired() || curN <= 0) return 0;
                int tk = beamHierarchy[h];
                int qk = prob.pieces[tk].quantity;
                int fillCostMode = isLongStrip[tk] ? 1 : 0;
                const auto& vlist = baseVarIdx[tk];
                std::vector<std::vector<double>> hintsK(allVars[tk].size(), std::vector<double>(st.grid.numRows, EDGE_PAD));

                while (st.typeCounts[tk] < curN * qk && !expired()) {
                    bool ok = placeSingle(st, tk, vlist, 1, (double)prob.L, fillCostMode, &hintsK);
                    if (!ok) ok = placeSingle(st, tk, extVarIdx[tk], 1, (double)prob.L, fillCostMode, nullptr);
                    if (ok) continue;

                    int placedSetsK = st.typeCounts[tk] / qk;
                    int gapSets = curN - placedSetsK;
                    int dropStep = (gapSets >= 6) ? std::max(1, gapSets / 3) : 1;
                    curN -= dropStep;
                    if (curN <= 0 || (currentBestN > 0 && curN < currentBestN)) return 0;
                    double minEvictX = evictOneFrontierSlice(st, beamHierarchy, h, curN);
                    for (size_t vi = 0; vi < hintsK.size(); ++vi) {
                        double clampX = std::max(EDGE_PAD, minEvictX - allVars[tk][vi].w - SLAB_GAP - 2.0);
                        for (double& hx : hintsK[vi]) hx = std::min(hx, clampX);
                    }
                }
                if (st.typeCounts[tk] < curN * qk) return 0;
            }
        }

        // Phase 3: Final Rearrange + Upward Probe (n -> n + 1)
        if (!expired() && curN < prob.upperBound) {
            double beforeX = st.grid.activeMaxX;
            rearrangeState(st, 10, 2, deadline, rng);
            if (st.grid.activeMaxX < beforeX - 0.5 || curN == currentBestN) {
                if (tryUpwardReinsert(st, beamHierarchy, K - 1, 0, deadline)) curN++;
            }
        }

        for (int ti : beamHierarchy) {
            if (st.typeCounts[ti] < curN * prob.pieces[ti].quantity) return 0;
        }
        (void)tryCommit;
        return curN;
    }

    // ======================== Skyline & Core 4-Phase HFPR ========================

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
            double bestCost = 1e18, bestX = 0.0;
            int bestRow = 0;

            for (int row = 0; row <= maxRow; row += stride) {
                if (row + ns > numRows) break;
                double x = EDGE_PAD, sumEdge = 0.0;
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
                    bestCost = cost; bestX = x; bestRow = row; found = true;
                }
            }
            if (!found) return false;
            outX = bestX; outRow = bestRow; outCost = bestCost;
            return true;
        };

        if (usePairs && remainingCopies >= 2 && !pairList.empty()) {
            int bestPi = -1;
            double bestX = 0.0, bestCost = 1e18;
            int bestRow = 0;
            for (size_t pi = 0; pi < pairList.size(); ++pi) {
                double px, pcost;
                int prow;
                if (evalSkyline(pairList[pi].combined, px, prow, pcost)) {
                    if (pcost < bestCost) { bestCost = pcost; bestX = px; bestRow = prow; bestPi = (int)pi; }
                }
            }
            if (bestPi >= 0) {
                const auto& pv = pairList[bestPi];
                const auto& comb = pv.combined;
                for (size_t s = 0; s < comb.right.size(); ++s) {
                    if (!comb.bands[s].empty()) edge[bestRow + s] = std::max(edge[bestRow + s], bestX + comb.right[s]);
                }
                addLiveItem(st, typeIdx, pv.varA, bestX + pv.offXA, bestRow + pv.offRowA);
                addLiveItem(st, typeIdx, pv.varB, bestX + pv.offXB, bestRow + pv.offRowB);
                stats.pairPlacements++;
                return true;
            }
        }

        int bestVi = -1;
        double bestX = 0.0, bestCost = 1e18;
        int bestRow = 0;
        for (int vi : varList) {
            double sx, scost;
            int srow;
            if (evalSkyline(allVars[typeIdx][vi], sx, srow, scost)) {
                if (scost < bestCost) { bestCost = scost; bestX = sx; bestRow = srow; bestVi = vi; }
            }
        }
        if (bestVi < 0) return false;
        const auto& sv = allVars[typeIdx][bestVi];
        for (size_t s = 0; s < sv.right.size(); ++s) {
            if (!sv.bands[s].empty()) edge[bestRow + s] = std::max(edge[bestRow + s], bestX + sv.right[s]);
        }
        addLiveItem(st, typeIdx, bestVi, bestX, bestRow);
        return true;
    }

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
                    cands.push_back({it.x + allVars[ti][it.varIdx].w, it.uid});
                }
            }
            std::sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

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

    void rearrangeState(HFPRState& st, int maxPieces, int ruinPasses,
                        const std::chrono::steady_clock::time_point& deadline, std::mt19937& rng) {
        stats.rearrangePasses++;
        if (st.items.empty()) return;

        std::vector<int> uids;
        {
            std::vector<std::pair<double, int>> ranked;
            ranked.reserve(st.items.size());
            for (const auto& it : st.items) ranked.push_back({it.x + allVars[it.typeIdx][it.varIdx].w, it.uid});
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
                addContinuousItem(st, orig.typeIdx, orig.varIdx, orig.x, orig.y, orig.regret);
            }
        }
        st.grid.recomputeActiveMaxX();

        for (int pass = 0; pass < ruinPasses; ++pass) {
            if (std::chrono::steady_clock::now() >= deadline) break;
            double beforeMaxX = st.grid.activeMaxX;
            int ruinSize = std::min((int)st.items.size(), 4 + (int)(rng() % 5));
            std::vector<std::pair<double, int>> ranked;
            ranked.reserve(st.items.size());
            for (const auto& it : st.items) {
                ranked.push_back({it.x + allVars[it.typeIdx][it.varIdx].w + (double)(rng() % 140), it.uid});
            }
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

            std::vector<LiveItem> savedOrig;
            std::vector<int> removedTypes;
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
                for (int uid : addedUids) {
                    for (size_t k = 0; k < st.items.size(); ++k) {
                        if (st.items[k].uid == uid) { removeLiveItemByIndex(st, k); break; }
                    }
                }
                for (const auto& orig : savedOrig) {
                    addContinuousItem(st, orig.typeIdx, orig.varIdx, orig.x, orig.y, orig.regret);
                }
                st.grid.activeMaxX = beforeMaxX;
            }
        }
    }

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

    template <typename CommitFn>
    int runFourPhaseHFPR(HFPRState& st,
                         const std::vector<int>& hierarchy,
                         int initN,
                         int costMode,
                         int seedMode,
                         bool usePairs,
                         bool useDiag,
                         bool deferStrips,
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

        int t0 = hierarchy[0];
        int q0 = prob.pieces[t0].quantity;
        int targetCopies0 = initN * q0;
        std::vector<double> skyEdge(st.grid.numRows, -SLAB_GAP);

        if (seedMode == 0) {
            while (st.typeCounts[t0] < targetCopies0 && !expired()) {
                int rem = targetCopies0 - st.typeCounts[t0];
                if (!placeOnSkyline(st, skyEdge, t0, rem, getFastVars(t0), usePairs, useDiag, baseStride, skyBias)) {
                    if (!placeSingle(st, t0, extVarIdx[t0], 2, (double)prob.L, costMode, nullptr)) break;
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
        if (st.typeCounts[t0] > curN * q0) evictOneFrontierSlice(st, hierarchy, 0, curN);
        stats.phase1SeededN = curN;
        if (curN <= 0) return 0;

        // Phase 1B: First-Set Anchor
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

        auto syncSkylineFromGrid = [&]() {
            for (int r = 0; r < st.grid.numRows; ++r) {
                const auto& m = st.grid.merged[r];
                skyEdge[r] = m.empty() ? -SLAB_GAP : m.back().hi;
            }
        };

        for (int h = 1; h < K; ++h) {
            if (expired() || curN <= 0) return 0;
            int tk = hierarchy[h];
            int qk = prob.pieces[tk].quantity;
            const auto& vlist = getFastVars(tk);

            bool trySkyline = (seedMode == 0) && isMajorType[tk] && !(deferStrips && isLongStrip[tk])
                              && usePairs && !(useDiag ? diagPairs[tk] : basePairs[tk]).empty();
            if (trySkyline) syncSkylineFromGrid();

            std::vector<std::vector<double>> hintsK(allVars[tk].size(), std::vector<double>(st.grid.numRows, EDGE_PAD));
            int evictionsAtStage = 0;

            int stageCostMode = (deferStrips && isLongStrip[tk]) ? 1 : costMode;
            while (st.typeCounts[tk] < curN * qk && !expired()) {
                int rem = curN * qk - st.typeCounts[tk];
                bool ok = false;

                if (trySkyline && rem >= 2 && evictionsAtStage == 0) {
                    ok = placeOnSkyline(st, skyEdge, tk, rem, vlist, true, useDiag, baseStride, skyBias);
                    if (!ok) trySkyline = false;
                }
                if (!ok) {
                    trySkyline = false;
                    ok = placeSingle(st, tk, vlist, baseStride, (double)prob.L, stageCostMode, &hintsK);
                }
                if (!ok) {
                    ok = placeSingle(st, tk, extVarIdx[tk], 2, (double)prob.L, stageCostMode, nullptr);
                }
                if (ok) continue;

                int placedSetsK = st.typeCounts[tk] / qk;
                int gapSets = curN - placedSetsK;
                int dropStep = (gapSets >= 6) ? std::max(1, gapSets / 3) : 1;
                curN -= dropStep;
                if (curN <= 0 || (currentBestN > 0 && curN < currentBestN)) return 0;
                double minEvictX = evictOneFrontierSlice(st, hierarchy, h, curN);
                evictionsAtStage += dropStep;
                trySkyline = false;

                for (size_t vi = 0; vi < hintsK.size(); ++vi) {
                    double clampX = std::max(EDGE_PAD, minEvictX - allVars[tk][vi].w - SLAB_GAP - 2.0);
                    for (double& hx : hintsK[vi]) hx = std::min(hx, clampX);
                }
            }

            if (curN <= 0 || st.typeCounts[tk] < curN * qk) return 0;

            if (isMajorType[tk] || h == K - 1) {
                double beforeX = st.grid.activeMaxX;
                rearrangeState(st, (h == K - 1) ? 10 : 6, (h == K - 1) ? 2 : 1, deadline, rng);
                int maxProbes = (h == K - 1) ? 2 : 1;
                for (int pr = 0; pr < maxProbes && curN < prob.upperBound && !expired(); ++pr) {
                    if (pr > 0 && st.grid.activeMaxX >= beforeX - 0.5) break;
                    if (tryUpwardReinsert(st, hierarchy, h, costMode, deadline)) {
                        curN++;
                        beforeX = st.grid.activeMaxX;
                    } else break;
                }
            }
        }

        for (int h = 0; h < K; ++h) {
            int ti = hierarchy[h];
            if (st.typeCounts[ti] < curN * prob.pieces[ti].quantity) return 0;
        }
        return curN;
    }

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

        auto fillMissing = [&](HFPRState& work, std::vector<int>& todo, int stride, bool useFine) -> bool {
            std::sort(todo.begin(), todo.end(), [&](int a, int b) {
                return prob.pieces[a].area > prob.pieces[b].area;
            });
            std::vector<int> stillMissing;
            std::vector<bool> typeFailed(prob.pieces.size(), false);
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
                    int cMode = isLongStrip[ti] ? 1 : 0;
                    auto res = work.grid.probeVariants(allVars[ti], vlist, stride, (double)prob.L, cMode, 1e-4, &fillHints[ti]);
                    if (!res.found) typeFailed[ti] = true;
                    else if (winPos < 0 || res.regret > bestRegret) {
                        winPos = (int)j; winRes = res; bestRegret = res.regret;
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

        for (int iter = 0; iter < 24 && !workMiss.empty() && !expired(); ++iter) {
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
            double pivY = trial.items[pivotIdx].y;

            int focusTi = trialMiss[0];
            double fw = allVars[focusTi][0].w, fh = allVars[focusTi][0].h;
            double tx = std::max(0.0, (double)prob.L - fw - u01(rng) * prob.L * 0.35);
            double ty = u01(rng) * std::max(0.0, (double)prob.W - fh);

            std::vector<std::pair<double, int>> ranked;
            ranked.reserve(trial.items.size());
            for (const auto& it : trial.items) {
                const auto& sv = allVars[it.typeIdx][it.varIdx];
                double k = 0.0;
                if (op == 0) k = (double)prob.L - (it.x + sv.w) + u01(rng) * 120.0;
                else if (op == 1) k = std::hypot(it.x - pivX, it.y - pivY);
                else if (op == 2) k = prob.pieces[it.typeIdx].area * (0.1 + u01(rng));
                else {
                    double dx = std::max({0.0, tx - (it.x + sv.w), it.x - (tx + fw)});
                    double dy = std::max({0.0, ty - (it.y + sv.h), it.y - (ty + fh)});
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
                po.ty = it->y - sv.minY;
                out.push_back(po);
            }
        }
        return out;
    }
};

} // namespace hfpr
