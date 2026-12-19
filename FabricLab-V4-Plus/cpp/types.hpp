#pragma once

#include "json.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace flab {

constexpr double PI = 3.14159265358979323846;
constexpr double PITCH = 2.0;
constexpr double STEP = 2.0;
constexpr double PAD = 0.501;
constexpr double GAP = 1.001;
constexpr double CHECK_EPS = 1e-7;
constexpr double INF = std::numeric_limits<double>::infinity();

struct Pt {
    double x = 0.0;
    double y = 0.0;
};

struct Slices {
    bool built = false;
    std::vector<std::vector<double>> bands; // flattened [lo, hi, lo, hi, ...]
    std::vector<double> left;
    std::vector<double> right;
    std::vector<int> order;
};

struct Profile {
    bool built = false;
    std::vector<double> left;
    std::vector<double> right;
};

struct Variant {
    double angle = 0.0;
    double minx = 0.0;
    double miny = 0.0;
    double w = 0.0;
    double h = 0.0;
    int uid = -1;     // 16 * typeIdx + j for orientations(t)
    int slot = 0;     // index in PieceType::views
    Profile profile;
    Slices slices;
};

struct PieceType {
    int typeIdx = 0;
    std::string id;
    int quantity = 0;
    bool isCircle = false;
    double radius = 0.0;
    std::vector<Pt> vertices;
    double area = 0.0;

    // Unified view storage matching JS variants / orientations / fine / diagonal / app views:
    // [0 .. baseEnd)        : base variants (1 for circle, 4 for polygon: 0, 90, 180, 270 deg)
    // [0 .. extEnd)         : orientations(t) (longest-edge aligned + +-2 deg)
    // [0 .. fineEnd)        : angles(t, true) (orientations + +-0.5, +-0.1 deg)
    // [fineEnd .. views.size()) : diagonal extra angles (+-3, +-6, +-9 deg)
    std::vector<Variant> views;
    int baseEnd = 0;
    int extEnd = 0;
    int fineEnd = 0;
    std::vector<int> diagIndices; // base indices + [fineEnd .. views.size())
};

struct Problem {
    int L = 0;
    int W = 0;
    std::vector<PieceType> types;
    double setArea = 0.0;
    int totalQty = 0;
    int upper = 0;
    int limit = 0;
};

struct Choice {
    bool valid = false;
    double cost = 0.0;
    double x = 0.0;
    double y = 0.0;
};

struct PlacedItem {
    uint64_t uid = 0;
    int typeIdx = 0;
    int copy = 0;
    int varIdx = 0; // index into types[typeIdx].views
    double x = 0.0;
    double y = 0.0;
    int row = 0;
    bool hasRow = true;
    int pair = 0;
    bool hole = false;
    double regret = 0.0;
    std::vector<Choice> choices;
};

struct ItemRef {
    int typeIdx = 0;
    int copy = 0;
    std::vector<Choice> choices; // optional previous choices for regret in repair
};

struct PlacementOut {
    int setId = 1;
    int typeIdx = 0;
    std::string pieceId;
    bool isCircle = false;
    Pt center;
    std::vector<Pt> vertices;
};

struct ArmStat {
    std::string name;
    int count = 0;
    double reward = 0.0;
};

struct V4Stats {
    bool enabled = false;
    int trials = 0;
    int motifs = 0;
    int mixed = 0;
    int triples = 0;
    int repeats = 0;
    int shifted = 0;
    int completed = 0;
};

struct PlusStats {
    bool enabled = false;
    int frames = 0;
    int rollbacks = 0;
    int removed = 0;
    int split = 0;
    int repacked = 0;
    int remembered = 0;
    int resumes = 0;
    int probes = 0;
    int gains = 0;
    int rollbackWins = 0;
};

struct HFPRStatsData {
    bool enabled = false;
    int blockN = 0;
    int importedN = 0;
    int seeded = 0;
    int evictions = 0;
    int rearrange = 0;
    int upwardGains = 0;
    double contGainMm = 0.0;
};

struct Stats {
    int hits = 0;
    int misses = 0;
    int insertions = 0;
    int rounds = 0;
    int accepted = 0;
    std::vector<ArmStat> arms;

    bool hasV3 = false;
    int beam = 0;
    int pairs = 0;
    int pairUses = 0;
    int uphill = 0;
    int compacted = 0;
    int restarts = 0;
    std::vector<std::pair<std::string, int>> missing;

    V4Stats v4;
    PlusStats plus;
    HFPRStatsData hfpr;
};

struct TraceItem {
    double angle = 0.0;
    int slot = 0;
    int pair = 0;
    bool hole = false;
    std::vector<Choice> choices;
    int row = 0;
    double x = 0.0;
};

struct Snapshot {
    std::string phase;
    std::string method;
    Stats stats;
    std::vector<TraceItem> trace;
    int n = 0;
    int attempt = 0;
    int upper = 0;
    double elapsed = 0.0;
    std::vector<PlacementOut> placements;
    bool validated = true;
    double utilization = 0.0;
};

struct RNG {
    uint32_t state = 1;
    explicit RNG(uint32_t seed = 1) : state(seed) {}
    double next() {
        state = static_cast<uint32_t>(1664525u * state + 1013904223u);
        return static_cast<double>(state) / 4294967296.0;
    }
};

struct Clock {
    std::chrono::steady_clock::time_point start;
    double budgetMs = 10000.0;
    std::atomic<bool>* cancelFlag = nullptr;

    double nowMs() const {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
    }
    double elapsedSec() const {
        return nowMs() / 1000.0;
    }
    bool expired() const {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) return true;
        return nowMs() >= budgetMs;
    }
    bool expiredAt(double untilMs) const {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) return true;
        return nowMs() >= untilMs;
    }
};

inline Json placementToJson(const PlacementOut& p) {
    Json o = Json::object();
    o["set_id"] = p.setId;
    o["piece_id"] = p.pieceId;
    if (p.isCircle) {
        Json c = Json::array();
        c.push(p.center.x);
        c.push(p.center.y);
        o["center"] = std::move(c);
    } else {
        Json vs = Json::array();
        for (const auto& pt : p.vertices) {
            Json q = Json::array();
            q.push(pt.x);
            q.push(pt.y);
            vs.push(std::move(q));
        }
        o["vertices"] = std::move(vs);
    }
    return o;
}

inline Json statsToJson(const Stats& s) {
    Json o = Json::object();
    o["hits"] = s.hits;
    o["misses"] = s.misses;
    o["insertions"] = s.insertions;
    o["rounds"] = s.rounds;
    o["accepted"] = s.accepted;
    Json arms = Json::array();
    for (const auto& a : s.arms) {
        Json ao = Json::object();
        ao["name"] = a.name;
        ao["count"] = a.count;
        ao["reward"] = a.reward;
        arms.push(std::move(ao));
    }
    o["arms"] = std::move(arms);

    if (s.hasV3) {
        o["beam"] = s.beam;
        o["pairs"] = s.pairs;
        o["pairUses"] = s.pairUses;
        o["uphill"] = s.uphill;
        o["compacted"] = s.compacted;
        o["restarts"] = s.restarts;
        Json miss = Json::object();
        for (const auto& kv : s.missing) {
            miss[kv.first] = kv.second;
        }
        o["missing"] = std::move(miss);
    }
    if (s.v4.enabled) {
        Json v4 = Json::object();
        v4["trials"] = s.v4.trials;
        v4["motifs"] = s.v4.motifs;
        v4["mixed"] = s.v4.mixed;
        v4["triples"] = s.v4.triples;
        v4["repeats"] = s.v4.repeats;
        v4["shifted"] = s.v4.shifted;
        v4["completed"] = s.v4.completed;
        o["v4"] = std::move(v4);
    }
    if (s.plus.enabled) {
        Json p = Json::object();
        p["frames"] = s.plus.frames;
        p["rollbacks"] = s.plus.rollbacks;
        p["removed"] = s.plus.removed;
        p["split"] = s.plus.split;
        p["repacked"] = s.plus.repacked;
        p["remembered"] = s.plus.remembered;
        p["resumes"] = s.plus.resumes;
        p["probes"] = s.plus.probes;
        p["gains"] = s.plus.gains;
        p["rollbackWins"] = s.plus.rollbackWins;
        o["plus"] = std::move(p);
    }
    if (s.hfpr.enabled) {
        o["hfpr"] = true;
        o["beam"] = 0;
        o["blockN"] = s.hfpr.blockN;
        o["importedN"] = s.hfpr.importedN;
        o["seeded"] = s.hfpr.seeded;
        o["evictions"] = s.hfpr.evictions;
        o["rearrange"] = s.hfpr.rearrange;
        o["upwardGains"] = s.hfpr.upwardGains;
        o["contGainMm"] = s.hfpr.contGainMm;
        Json miss = Json::object();
        for (const auto& kv : s.missing) {
            miss[kv.first] = kv.second;
        }
        o["missing"] = std::move(miss);
    }
    return o;
}

inline Json snapshotToJson(const Snapshot& sn) {
    Json o = Json::object();
    o["phase"] = sn.phase;
    o["stats"] = statsToJson(sn.stats);
    o["attempt"] = sn.attempt;
    o["n"] = sn.n;
    o["elapsed"] = sn.elapsed;
    if (sn.phase != "search") {
        o["method"] = sn.method;
        o["upper"] = sn.upper;
        o["validated"] = sn.validated;
        o["utilization"] = sn.utilization;

        Json pls = Json::array();
        pls.arr.reserve(sn.placements.size());
        for (const auto& p : sn.placements) pls.push(placementToJson(p));
        o["placements"] = std::move(pls);

        Json trs = Json::array();
        trs.arr.reserve(sn.trace.size());
        for (const auto& tr : sn.trace) {
            Json t = Json::object();
            t["angle"] = tr.angle;
            t["slot"] = tr.slot;
            t["pair"] = tr.pair;
            t["hole"] = tr.hole;
            t["row"] = tr.row;
            t["x"] = tr.x;
            Json ch = Json::array();
            for (const auto& c : tr.choices) {
                if (!c.valid) {
                    ch.push(Json(nullptr));
                } else {
                    Json co = Json::object();
                    co["x"] = c.x;
                    co["y"] = c.y;
                    co["cost"] = c.cost;
                    ch.push(std::move(co));
                }
            }
            t["choices"] = std::move(ch);
            trs.push(std::move(t));
        }
        o["trace"] = std::move(trs);
    }
    return o;
}

} // namespace flab
