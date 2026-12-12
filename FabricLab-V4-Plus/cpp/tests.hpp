#pragma once

#include "engine.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace flab {

inline std::string readFileText(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) throw std::runtime_error("Cannot open file: " + p.string());
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

inline void requireCond(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("Test failed: " + msg);
}

inline int runAllTests(const std::filesystem::path& samplesDir) {
    auto verifyWrap = [](const Json& inputJson, const Json& solJson) -> int {
        Problem prob = prepareProblem(inputJson, false);
        int n = 0;
        if (!verifyJsonSolution(prob, solJson, n)) {
            throw std::runtime_error("Verification failed");
        }
        return n;
    };

    auto expectFailVerify = [&](const Json& inputJson, const Json& solJson, const std::string& label) {
        Problem prob = prepareProblem(inputJson, false);
        int n = 0;
        if (verifyJsonSolution(prob, solJson, n)) {
            throw std::runtime_error("Expected verification failure for: " + label);
        }
    };

    // 1. Geometry & solver integration (tests/check.cjs)
    {
        Json square = Json::parse("[[0,0],[10,0],[10,10],[0,10]]");
        Json revSquare = Json::parse("[[0,10],[10,10],[10,0],[0,0]]");
        Json input = Json::object();
        input["L"] = 30;
        input["W"] = 20;
        Json pieces = Json::array();
        Json ps = Json::object(); ps["id"] = "s"; ps["quantity"] = 1; ps["vertices"] = square;
        Json pc = Json::object(); pc["id"] = "c"; pc["quantity"] = 1; pc["radius"] = 2;
        pieces.push(ps); pieces.push(pc);
        input["pieces"] = pieces;

        auto makeLayout = [&](double cx, const Json& verts) {
            Json pl = Json::object();
            Json arr = Json::array();
            Json a = Json::object(); a["piece_id"] = "s"; a["set_id"] = 1; a["vertices"] = verts;
            Json b = Json::object(); b["piece_id"] = "c"; b["set_id"] = 1;
            Json ctr = Json::array(); ctr.push(cx); ctr.push(5);
            b["center"] = ctr;
            arr.push(a); arr.push(b);
            pl["placements"] = arr;
            return pl;
        };

        requireCond(verifyWrap(input, makeLayout(13, square)) == 1, "check layout(13)");
        for (double cx : {5.0, 12.99, 29.0}) {
            expectFailVerify(input, makeLayout(cx, square), "bad circle pos");
        }
        expectFailVerify(input, makeLayout(13, revSquare), "reversed vertices");
        {
            Json partial = makeLayout(13, square);
            partial["placements"].arr.erase(partial["placements"].arr.begin());
            expectFailVerify(input, partial, "missing piece");
        }

        Json poly = Json::parse(R"({"L":40,"W":20,"pieces":[{"id":"s","quantity":2,"vertices":[[0,0],[10,0],[10,10],[0,10]]}]})");
        auto makeTwo = [](double dx) {
            Json pl = Json::object();
            Json arr = Json::array();
            for (double off : {0.0, dx}) {
                Json a = Json::object();
                a["piece_id"] = "s"; a["set_id"] = 1;
                Json vs = Json::array();
                for (auto [vx, vy] : std::vector<std::pair<double,double>>{{0,0},{10,0},{10,10},{0,10}}) {
                    Json pt = Json::array(); pt.push(vx + off); pt.push(vy); vs.push(pt);
                }
                a["vertices"] = vs;
                arr.push(a);
            }
            pl["placements"] = arr;
            return pl;
        };
        requireCond(verifyWrap(poly, makeTwo(11.0)) == 1, "check two(11)");
        expectFailVerify(poly, makeTwo(10.99), "two(10.99)");

        Json circleOnly = Json::parse(R"({"L":10,"W":10,"pieces":[{"id":"circle","quantity":1,"radius":2}]})");
        for (const Json& d : {input, poly, circleOnly}) {
            Snapshot sn = solveProblem(d, 0.3, "v3", 1);
            requireCond(sn.n > 0, "check solve n > 0");
            Problem prob = prepareProblem(d, false);
            requireCond(verifyPlacements(prob, sn.placements, sn.n), "check solve verify");
        }
        std::cout << "[C++ Test] Geometry and solver integration passed\n";
    }

    // 2. V4 motifs, periodic packing, and checker (tests/v4.cjs)
    {
        Json d9 = Json::parse(readFileText(samplesDir / "set_000009.json"));
        Problem prob9 = prepareProblem(d9, true);
        Stats stats;
        Clock clock{std::chrono::steady_clock::now(), 30000.0, nullptr};
        V3Solver v3(prob9, stats, clock, 1, true, false);
        V4Solver v4(prob9, v3, stats, clock);
        for (int i = 0; i < 4; ++i) v4.search(24, i);
        requireCond(stats.v4.motifs > 0, "v4 motifs > 0");
        requireCond(stats.v4.mixed > 0, "v4 mixed > 0");
        requireCond(stats.v4.triples > 0, "v4 triples > 0");
        requireCond(stats.v4.repeats > 0, "v4 repeats > 0");
        requireCond(stats.v4.completed == 4, "v4 completed == 4");
        v4.search(24, 12);
        requireCond(stats.v4.trials == 4, "v4 duplicate signature skipped");

        Json mixed = Json::parse(R"({"L":500,"W":250,"pieces":[{"id":"R","quantity":2,"vertices":[[0,0],[100,0],[100,50],[0,50]]},{"id":"C","quantity":1,"radius":25}]})");
        Json d0 = Json::parse(readFileText(samplesDir / "set_000000.json"));
        for (const Json& inp : {mixed, d0}) {
            Snapshot sn = solveProblem(inp, 3.0, "v4", 1);
            requireCond(sn.stats.v4.trials > 0, "v4 trials > 0");
            requireCond(sn.n > 0, "v4 solve n > 0");
            Problem pr = prepareProblem(inp, false);
            requireCond(verifyPlacements(pr, sn.placements, sn.n), "v4 solve verify");
        }
        std::cout << "[C++ Test] V4 motifs, periodic packing, and checker passed\n";
    }

    // 3. V4+ rollback, geometry, mixed, impossible (tests/plus.cjs)
    {
        Json input = Json::parse(R"({"L":44,"W":10,"pieces":[{"id":"A","quantity":1,"vertices":[[0,0],[10,0],[10,10],[0,10]]},{"id":"B","quantity":1,"vertices":[[0,0],[10,0],[10,10],[0,10]]}]})");
        Problem prob = prepareProblem(input, true);
        Stats stats;
        Clock clock{std::chrono::steady_clock::now(), 10000.0, nullptr};
        V3Solver v3(prob, stats, clock, 1, true, true);
        V4Solver v4(prob, v3, stats, clock);
        PlusSolver fusion(prob, v3, v4, stats, clock);

        V3State fr;
        double xs[3] = {0.0, 11.001, 22.002};
        for (int i = 0; i < 3; ++i) {
            PlacedItem pi;
            pi.uid = v3.allocUid();
            pi.typeIdx = 0;
            pi.varIdx = 0;
            pi.x = xs[i];
            pi.y = 0.0;
            pi.row = 0;
            pi.hasRow = true;
            pi.pair = i ? 1 : 0;
            pi.copy = i;
            fr.placed.push_back(pi);
        }
        auto p = fusion.buildFromFrame(fr, 3, 2);
        requireCond(p.has_value() && p->n == 2, "plus rollback p.n == 2");
        requireCond(stats.plus.rollbacks == 1, "plus rollbacks == 1");
        requireCond(stats.plus.split == 1, "plus split == 1");
        auto out = buildOutput(prob, p->placed);
        requireCond(verifyPlacements(prob, out, 2), "plus rollback verified");

        auto ex = fusion.expand(2, &p->placed);
        requireCond(!ex.has_value(), "plus expand returns nullopt");

        Json mixed2 = Json::parse(R"({"L":100,"W":60,"pieces":[{"id":"A","quantity":1,"vertices":[[0,0],[10,0],[10,10],[0,10]]},{"id":"C","quantity":2,"radius":6}]})");
        Json imp = Json::parse(R"({"L":5,"W":5,"pieces":[{"id":"A","quantity":1,"vertices":[[0,0],[10,0],[10,10],[0,10]]}]})");
        Json d9 = Json::parse(readFileText(samplesDir / "set_000009.json"));
        for (const Json& d : {input, mixed2, imp, d9}) {
            double sec = (d.at("L").asInt() == 6000) ? 3.0 : 0.4;
            Snapshot sn = solveProblem(d, sec, "v4plus", 1);
            Problem pr = prepareProblem(d, false);
            requireCond(verifyPlacements(pr, sn.placements, sn.n), "plus solve verify");
            if (d.at("L").asInt() == 5) requireCond(sn.n == 0, "impossible n == 0");
            else requireCond(sn.n > 0, "possible n > 0");
            if (d.at("L").asInt() == 6000) requireCond(sn.stats.plus.frames > 0, "d9 frames > 0");
        }
        std::cout << "[C++ Test] V4+ rollback, geometry, mixed, impossible checks passed\n";
    }

    return 0;
}

} // namespace flab
