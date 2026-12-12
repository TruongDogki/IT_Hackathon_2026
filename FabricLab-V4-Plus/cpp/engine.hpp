#pragma once

#include "contour_repair.hpp"
#include "plus.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>

namespace flab {

inline bool isValidMode(const std::string& mode) {
    return mode == "v4plus" || mode == "v4" || mode == "v3plus" ||
           mode == "v3" || mode == "hybrid" || mode == "contour";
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
    Problem prob = prepareProblem(inputJson, true);
    Clock clock;
    clock.start = std::chrono::steady_clock::now();
    clock.budgetMs = std::min(110.0, seconds) * 1000.0;
    clock.cancelFlag = cancelFlag;

    const int limit = prob.limit;
    const int upper = prob.upper;
    const int qty = prob.totalQty;
    const double A = prob.setArea;
    const bool enhanced = (mode == "v4plus");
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

    return makeSnapshot("done");
}

} // namespace flab
