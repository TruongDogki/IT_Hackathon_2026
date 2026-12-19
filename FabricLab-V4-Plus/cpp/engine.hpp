#pragma once

#include "contour_repair.hpp"
#include "plus.hpp"
#include "../../src/hfpr_solver.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>

namespace flab {

inline bool isValidMode(const std::string& mode) {
    return mode == "v5" || mode == "hfpr" || mode == "v4plus" || mode == "v4" || mode == "v3plus" ||
           mode == "v3" || mode == "hybrid" || mode == "contour";
}

inline Snapshot solveHFPRProblem(
    const Problem& prob,
    double seconds,
    uint32_t initialSeed,
    const std::function<void(const Snapshot&)>& emit,
    std::atomic<bool>* cancelFlag,
    const std::vector<hfpr::PlacementOut>* warm = nullptr, int warmN = 0
) {
    Clock clock;
    clock.start = std::chrono::steady_clock::now();
    double safeSec = std::max(0.1, std::min(110.0, seconds));
    clock.budgetMs = safeSec * 1000.0;
    clock.cancelFlag = cancelFlag;

    hfpr::Problem hp;
    hp.L = prob.L;
    hp.W = prob.W;
    hp.pieces.reserve(prob.types.size());
    for (const auto& t : prob.types) {
        hfpr::PieceType pt;
        pt.typeIdx = t.typeIdx;
        pt.id = t.id;
        pt.quantity = t.quantity;
        pt.isCircle = t.isCircle;
        pt.radius = t.radius;
        if (t.isCircle) {
            pt.area = hfpr::PI * t.radius * t.radius;
            pt.perim = 2.0 * hfpr::PI * t.radius;
            pt.origW = pt.origH = 2.0 * t.radius;
            pt.maxDim = 2.0 * t.radius;
        } else {
            pt.origVerts.reserve(t.vertices.size());
            for (const auto& q : t.vertices) pt.origVerts.push_back({q.x, q.y});
            hfpr::Poly tmp;
            tmp.v = pt.origVerts;
            tmp.build();
            pt.area = tmp.area;
            pt.perim = tmp.perim;
            pt.origW = tmp.maxX - tmp.minX;
            pt.origH = tmp.maxY - tmp.minY;
            pt.maxDim = std::max(pt.origW, pt.origH);
        }
        pt.effArea = pt.area + 0.5 * pt.perim + hfpr::PI * 0.25;
        hp.setArea += pt.area * pt.quantity;
        hp.setEffArea += pt.effArea * pt.quantity;
        hp.totalQty += pt.quantity;
        hp.pieces.push_back(std::move(pt));
    }
    double fabricArea = static_cast<double>(hp.L) * hp.W;
    hp.upperBound = hp.setArea > 0 ? static_cast<int>(std::floor(fabricArea / hp.setArea)) : 0;
    hp.effUpperBound = hp.setEffArea > 0 ? static_cast<int>(std::floor(fabricArea / hp.setEffArea)) : 0;
    hp.upperBound = std::min(hp.upperBound, hp.totalQty > 0 ? 10000 / hp.totalQty : 0);
    hp.effUpperBound = std::min(hp.effUpperBound, hp.upperBound);

    auto convertOut = [&](const std::vector<hfpr::PlacementOut>& src) {
        std::vector<PlacementOut> dst;
        dst.reserve(src.size());
        for (const auto& pl : src) {
            const auto& pt = hp.pieces[pl.typeIdx];
            PlacementOut o;
            o.setId = pl.setId;
            o.typeIdx = pl.typeIdx;
            o.pieceId = pt.id;
            o.isCircle = pt.isCircle;
            if (pt.isCircle) {
                o.center = {pl.tx, pl.ty};
            } else {
                double c = std::cos(pl.angle), s = std::sin(pl.angle);
                o.vertices.reserve(pt.origVerts.size());
                for (const auto& q : pt.origVerts) {
                    o.vertices.push_back({q.x * c - q.y * s + pl.tx, q.x * s + q.y * c + pl.ty});
                }
            }
            dst.push_back(std::move(o));
        }
        return dst;
    };

    auto mapTag = [](const std::string& tag) -> std::string {
        if (tag == "V5-Expand") return "v5_expand";
        if (tag == "V5-Import") return "v5_import";
        if (tag.rfind("HFPR-BlockStrategy", 0) == 0) return "hfpr_block";
        if (tag.find("BeamDiag") != std::string::npos) return "hfpr_diag";
        if (tag.find("Expand") != std::string::npos || tag.find("Compact") != std::string::npos) return "hfpr_expand";
        return "hfpr";
    };

    auto fillStats = [](const hfpr::HFPRStats& hs) {
        Stats st;
        st.hfpr.enabled = true;
        st.hfpr.blockN = hs.blockStrategyN;
        st.hfpr.importedN = hs.importedN;
        st.hfpr.seeded = hs.phase1SeededN;
        st.hfpr.evictions = hs.evictions;
        st.hfpr.rearrange = hs.rearrangePasses;
        st.hfpr.upwardGains = hs.upwardGains;
        st.hfpr.contGainMm = hs.continuousGainMm;
        st.insertions = hs.pairPlacements + hs.compactionMoves;
        st.rounds = hs.alnsRounds;
        st.accepted = hs.alnsAccepted;
        return st;
    };

    int bestN = 0;
    int attempt = 0;
    std::string bestMethod = "hfpr";
    std::vector<PlacementOut> bestOut;
    Stats lastStats;
    lastStats.hfpr.enabled = true;
    bool emittedInitial = false;

    auto makeSnap = [&](const std::string& phase, double elapsed) {
        Snapshot sn;
        sn.phase = phase;
        sn.method = bestMethod;
        sn.stats = lastStats;
        sn.n = bestN;
        sn.attempt = attempt;
        sn.upper = prob.upper;
        sn.elapsed = elapsed;
        sn.validated = true;
        sn.utilization = (prob.L > 0 && prob.W > 0)
            ? (bestN * prob.setArea / (static_cast<double>(prob.L) * prob.W))
            : 0.0;
        if (phase != "search") {
            sn.placements = bestOut;
        }
        return sn;
    };

    hfpr::HFPRSolver solver(hp, false);
    if (warm) {
        safeSec -= clock.elapsedSec();
        if (safeSec < 0.1 || clock.expired()) return makeSnap("done", clock.elapsedSec());
    }
    int outN = 0;
    uint32_t hfprSeed = (initialSeed == 1) ? 42u : initialSeed;
    auto finalPls = solver.solve(
        safeSec, outN, hfprSeed,
        [&](int gainN, const std::string& tag, const std::vector<hfpr::PlacementOut>& pls, const hfpr::HFPRStats& hs, double el) {
            auto cand = convertOut(pls);
            if (!verifyPlacements(prob, cand, gainN)) return;
            bestN = gainN;
            bestOut = std::move(cand);
            bestMethod = mapTag(tag);
            lastStats = fillStats(hs);
            attempt = std::max(attempt + 1, hs.globalRestarts + hs.alnsRounds);
            if (emit) {
                emit(makeSnap(emittedInitial ? "gain" : "base", el));
                emittedInitial = true;
            }
        },
        [&](int progAttempt, const hfpr::HFPRStats& hs, double el) {
            lastStats = fillStats(hs);
            attempt = std::max(attempt, progAttempt + hs.alnsRounds);
            if (emit) emit(makeSnap("search", el));
        },
        cancelFlag, warm, warmN
    );

    lastStats = fillStats(solver.stats);
    attempt = std::max(attempt, solver.stats.globalRestarts + solver.stats.alnsRounds + 1);
    if (outN > bestN) {
        auto cand = convertOut(finalPls);
        if (verifyPlacements(prob, cand, outN)) {
            bestN = outN;
            bestOut = std::move(cand);
        }
    }
    if (!emittedInitial && emit) {
        emit(makeSnap("base", clock.elapsedSec()));
    }
    return makeSnap("done", clock.elapsedSec());
}

inline Snapshot solveProblem(
    const Json& inputJson,
    double seconds,
    const std::string& mode = "v3",
    uint32_t initialSeed = 1,
    const std::function<void(const Snapshot&)>& emit = nullptr,
    std::atomic<bool>* cancelFlag = nullptr
) {
    if (!isValidMode(mode)) {
        throw std::runtime_error("Chế độ không hợp lệ: " + mode);
    }
    const bool v5 = mode == "v5";
    Clock total;
    total.start = std::chrono::steady_clock::now();
    total.cancelFlag = cancelFlag;
    total.budgetMs = std::clamp(seconds, 0.1, 110.0) * 1000;
    Problem prob = prepareProblem(inputJson, true);
    if (mode == "hfpr") {
        return solveHFPRProblem(prob, seconds, initialSeed, emit, cancelFlag);
    }
    Clock clock;
    clock.start = std::chrono::steady_clock::now();
    clock.budgetMs = std::min(110.0, seconds) * 1000.0;
    if (v5) {
        // Front-load construction on short runs. Reserve the rest for exact repair.
        clock.start = total.start;
        clock.budgetMs = total.budgetMs < 850 ? total.budgetMs :
            std::min(total.budgetMs * 0.72, 1300.0 + total.budgetMs * 0.29);
    }
    clock.cancelFlag = cancelFlag;

    const int limit = prob.limit;
    const int upper = prob.upper;
    const int qty = prob.totalQty;
    const double A = prob.setArea;
    const bool enhanced = v5 || (mode == "v4plus");
    const bool plus = enhanced || (mode == "v3plus") || (mode == "v4");

    Stats stats;
    RepairContext repairCtx(prob, stats, clock, enhanced);

    std::unique_ptr<V3Solver> v3;
    std::unique_ptr<V4Solver> v4;
    std::unique_ptr<PlusSolver> fusion;

    if (plus || mode == "v3") {
        v3 = std::make_unique<V3Solver>(
            prob, stats, clock, initialSeed, plus, enhanced,
            [&](int k, const V3State& st) {
                if (fusion) fusion->remember(k, st);
            }
        );
    }
    if (enhanced || mode == "v4") {
        v4 = std::make_unique<V4Solver>(prob, *v3, stats, clock);
        v4->adaptiveNesting = v5;
    }
    if (enhanced) {
        fusion = std::make_unique<PlusSolver>(prob, *v3, *v4, stats, clock);
    }

    int tiers = 0, trials = 0, builds = 0, failures = 0;
    bool hasIncumbent = false;
    std::vector<PlacedItem> incumbent;
    std::string method = "base";
    int n = 0, attempt = 0;
    std::vector<PlacedItem> base;
    std::vector<PlacementOut> best;
    std::vector<TraceItem> trace;
    double lastEmit = 0.0;

    auto makeSnapshot = [&](const std::string& phase) -> Snapshot {
        Snapshot sn;
        sn.phase = phase;
        sn.method = method;
        sn.stats = stats;
        if (phase != "search") {
            sn.trace = trace;
            sn.placements = best;
        }
        sn.n = n;
        sn.attempt = attempt;
        sn.upper = upper;
        sn.elapsed = clock.elapsedSec();
        sn.validated = true;
        sn.utilization = (prob.L > 0 && prob.W > 0) ? (n * A / (static_cast<double>(prob.L) * prob.W)) : 0.0;
        return sn;
    };

    for (int fails = 0; n < limit && fails < 48 && !clock.expired();) {
        int k = (limit > 60 && fails == 0) ? std::min(limit, std::max(n + 1, 2 * n)) : (n + 1);
        auto p = packShelves(prob, k, static_cast<uint32_t>(++attempt));
        if (p) {
            base = std::move(*p);
            n = k;
            fails = 0;
        } else {
            fails++;
        }
    }
    best = buildOutput(prob, base);
    if (!verifyPlacements(prob, best, n)) {
        throw std::runtime_error("Bố cục theo hàng chưa đạt kiểm tra");
    }
    if (emit) emit(makeSnapshot("base"));

    for (uint32_t seed = initialSeed; n < limit && !clock.expired(); ++seed) {
        attempt++;
        bool tier = enhanced && (tiers == 0 || (tiers == 1 && n < 0.79 * limit) || (failures % 7 == 5));
        bool doRepair = enhanced && !tier && failures >= 3 && (failures % 4 == 3);
        bool combined = tier || doRepair;
        int tierOrder = (tiers == 1) ? 2 : (tiers == 2 ? 1 : tiers);

        std::optional<PlusResult> plusRes;
        if (tier) {
            plusRes = fusion->build(n, limit, tierOrder);
            // Long runs can block a wide piece. Keep a bounded-run alternative.
            if (v5 && tiers == 1 && !clock.expired() && (!plusRes || plusRes->n < limit * 0.80)) {
                v4->adaptiveNesting = false;
                auto bounded = fusion->build(plusRes ? plusRes->n : n, limit, tierOrder);
                if (bounded && (!plusRes || bounded->n > plusRes->n)) plusRes = std::move(bounded);
                v4->adaptiveNesting = true;
            }
            tiers++;
        } else if (doRepair) {
            plusRes = fusion->expand(n, hasIncumbent ? &incumbent : nullptr);
        }

        bool firstTrial = !combined && v4 && (trials == 0);
        bool periodic = !combined && v4 && (firstTrial || (failures % 5 == 2) || (method == "v4" && failures == 0));
        int target = plusRes ? plusRes->n
                             : ((periodic && trials == 0) ? std::max(n + 1, static_cast<int>(std::floor(0.77 * limit))) : (n + 1));
        bool angled = plus && ((failures % 4 == 1) || (failures == 0 && method == "diagonal") || (seed == initialSeed + 4));
        bool warm = !angled && v3 && (method == "v3") && (seed % 7 == 0);
        bool advanced = combined || periodic || angled || warm ||
                        (v3 && (seed % 5 == 0 || (failures > 1 && seed % 3 != 0)));
        bool reuse = (method != "balance" && method != "repack" && method != "v4" &&
                      method != "diagonal" && mode != "contour" && hasIncumbent && (seed % 7 == 0));

        std::optional<std::vector<PlacedItem>> p;
        ContourResult contourState;
        bool hasContourState = false;

        if (combined) {
            if (plusRes) p = std::move(plusRes->placed);
        } else if (periodic) {
            p = v4->search(target, trials++);
        } else if (advanced) {
            p = v3->search(n + 1, ++builds, warm && hasIncumbent ? &incumbent : nullptr, angled);
        } else if (reuse) {
            contourState.placed = incumbent;
            for (const auto& t : prob.types) {
                for (int i = 0; i < t.quantity; ++i) {
                    contourState.missing.push_back({t.typeIdx, n * t.quantity + i, {}});
                }
            }
            hasContourState = true;
            if (contourState.missing.empty()) p = contourState.placed;
        } else {
            auto cr = runContour(prob, n + 1, seed, clock, mode != "contour" && (seed % 3 != 0));
            if (!cr) break;
            contourState = std::move(*cr);
            hasContourState = true;
            if (contourState.missing.empty()) p = contourState.placed;
        }

        int beforeRounds = stats.rounds;
        if (!advanced && !p && hasContourState && mode != "contour" &&
            static_cast<int>(contourState.missing.size()) <= std::max(75, qty * 3) &&
            (reuse || (seed % 3 != 0))) {
            p = repairCtx.improve(contourState, seed, 3);
        }
        if (!firstTrial) failures++;

        if (p) {
            auto candidate = buildOutput(prob, *p);
            if (verifyPlacements(prob, candidate, target)) {
                failures = 0;
                if (combined) stats.plus.gains++;
                if (tier) method = "balance";
                else if (doRepair) method = "repack";
                else if (periodic) method = "v4";
                else if (angled) method = "diagonal";
                else if (advanced) method = "v3";
                else if (hasContourState && contourState.missing.empty()) method = "contour";
                else if (stats.rounds > beforeRounds) method = "alns";
                else method = "holes";

                trace.clear();
                trace.reserve(p->size());
                for (const auto& a : *p) {
                    TraceItem tr;
                    tr.angle = prob.types[a.typeIdx].views[a.varIdx].angle * 180.0 / PI;
                    tr.slot = a.varIdx;
                    tr.pair = a.pair;
                    tr.hole = a.hole;
                    tr.choices = a.choices;
                    tr.row = a.row;
                    tr.x = a.x;
                    trace.push_back(std::move(tr));
                }
                incumbent = std::move(*p);
                hasIncumbent = true;
                best = std::move(candidate);
                n = target;
                if (v3) stats.missing.clear();
                if (emit) emit(makeSnapshot("gain"));
            }
        }

        double nowEl = clock.elapsedSec();
        if (nowEl - lastEmit > 0.25) {
            lastEmit = nowEl;
            if (emit) emit(makeSnapshot("search"));
        }
    }

    Snapshot result = makeSnapshot("done");
    if (!v5 || n >= limit || total.expired() || total.budgetMs - total.nowMs() < 200)
        return result;

    std::vector<hfpr::PlacementOut> warm;
    for (const auto& a : (hasIncumbent ? incumbent : base)) {
        const auto& t = prob.types[a.typeIdx];
        const auto& v = t.views[a.varIdx];
        warm.push_back({a.copy / t.quantity + 1, a.typeIdx, t.isCircle ? 0.0 : v.angle,
                        a.x - v.minx, a.y - v.miny});
    }
    auto relay = [&](const Snapshot& sn) {
        if (sn.phase == "search") {
            if (emit) {
                Snapshot progress = sn;
                progress.elapsed = total.elapsedSec();
                progress.attempt += attempt;
                progress.n = result.n;
                progress.method = result.method;
                emit(progress);
            }
        } else if (sn.n > result.n) {
            result = sn;
            result.phase = "gain";
            result.elapsed = total.elapsedSec();
            result.attempt += attempt;
            if (emit) emit(result);
        }
    };
    auto end = solveHFPRProblem(prob, (total.budgetMs - total.nowMs()) / 1000,
                                initialSeed, relay, cancelFlag, &warm, n);
    relay(end);
    result.phase = "done";
    result.elapsed = total.elapsedSec();
    result.attempt = attempt + end.attempt;
    result.stats.hfpr = end.stats.hfpr;
    return result;
}

} // namespace flab
