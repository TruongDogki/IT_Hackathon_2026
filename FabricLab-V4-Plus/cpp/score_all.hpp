#pragma once

#include "engine.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace flab {

struct SampleScore {
    std::string file;
    std::string mode = "v4plus";
    uint32_t seed = 1;
    double budgetSec = 5.0;
    int n = 0;
    int upper = 0;
    double utilization = 0.0;
    double wa = 0.0;
    double foundSec = 0.0;
    double wallSec = 0.0;
    std::string method = "empty";
    bool valid = false;
    int attempts = 0;

    Json toJson() const {
        Json o = Json::object();
        o["file"] = file;
        o["mode"] = mode;
        o["seed"] = static_cast<int>(seed);
        o["budget_s"] = budgetSec;
        o["n"] = n;
        o["upper"] = upper;
        o["utilization"] = utilization;
        o["wa"] = wa;
        o["found_s"] = foundSec;
        o["wall_s"] = wallSec;
        o["method"] = method;
        o["valid"] = valid;
        o["attempts"] = attempts;
        return o;
    }

    static SampleScore fromJson(const Json& o) {
        SampleScore s;
        s.file = o.at("file").asString();
        s.mode = o.at("mode").asString("v4plus");
        s.seed = static_cast<uint32_t>(o.at("seed").asInt(1));
        s.budgetSec = o.at("budget_s").asDouble(5.0);
        s.n = o.at("n").asInt(0);
        s.upper = o.at("upper").asInt(0);
        s.utilization = o.at("utilization").asDouble(0.0);
        s.wa = o.at("wa").asDouble(0.0);
        s.foundSec = o.at("found_s").asDouble(0.0);
        s.wallSec = o.at("wall_s").asDouble(0.0);
        s.method = o.at("method").asString("empty");
        s.valid = o.at("valid").asBool(false);
        s.attempts = o.at("attempts").asInt(0);
        return s;
    }
};

struct ScoreConfig {
    std::filesystem::path inputDir;
    std::filesystem::path outDir = "scores_out";
    std::string mode = "v4plus";
    double seconds = 5.0;
    uint32_t seed = 1;
    size_t offset = 0;
    size_t limit = 0; // 0 = all files
    int threads = 1;
    bool resume = false;
};

namespace sc_detail {

inline std::string readFile(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) throw std::runtime_error("Cannot open: " + p.string());
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

inline std::string padRight(const std::string& s, size_t w) {
    return s.size() >= w ? s : (s + std::string(w - s.size(), ' '));
}

inline std::string padLeft(const std::string& s, size_t w) {
    return s.size() >= w ? s : (std::string(w - s.size(), ' ') + s);
}

inline std::string fmtDouble(double v, int prec) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(prec) << v;
    return oss.str();
}

} // namespace sc_detail

inline int runScoreAll(const ScoreConfig& cfg) {
    namespace fs = std::filesystem;
    if (!isValidMode(cfg.mode)) throw std::runtime_error("Invalid mode: " + cfg.mode);
    if (!std::isfinite(cfg.seconds) || cfg.seconds <= 0.0 || cfg.seconds > 110.0) {
        throw std::runtime_error("seconds must be in (0, 110]");
    }
    if (!fs::exists(cfg.inputDir) || !fs::is_directory(cfg.inputDir)) {
        throw std::runtime_error("Input directory not found: " + cfg.inputDir.string());
    }

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(cfg.inputDir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    if (cfg.offset >= files.size()) {
        throw std::runtime_error("Offset exceeds number of JSON files");
    }
    size_t endIdx = (cfg.limit > 0) ? std::min(files.size(), cfg.offset + cfg.limit) : files.size();
    std::vector<fs::path> selected(files.begin() + static_cast<std::ptrdiff_t>(cfg.offset),
                                   files.begin() + static_cast<std::ptrdiff_t>(endIdx));
    if (selected.empty()) throw std::runtime_error("No JSON files selected");

    fs::create_directories(cfg.outDir);
    fs::path jsonlPath = cfg.outDir / "scores.jsonl";

    std::unordered_set<std::string> doneFiles;
    if (cfg.resume && fs::exists(jsonlPath)) {
        std::ifstream ifs(jsonlPath);
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.empty()) continue;
            try {
                SampleScore s = SampleScore::fromJson(Json::parse(line));
                if (s.mode == cfg.mode && s.seed == cfg.seed) {
                    doneFiles.insert(s.file);
                }
            } catch (...) {}
        }
    } else if (fs::exists(jsonlPath)) {
        fs::remove(jsonlPath);
    }

    std::vector<size_t> pendingIdx;
    for (size_t i = 0; i < selected.size(); ++i) {
        if (!doneFiles.count(selected[i].filename().string())) {
            pendingIdx.push_back(i);
        }
    }

    int numThreads = std::max(1, cfg.threads);
    std::cout << "Scoring " << pendingIdx.size() << " samples (total selected=" << selected.size()
              << ", mode=" << cfg.mode << ", seconds=" << cfg.seconds
              << ", seed=" << cfg.seed << ", threads=" << numThreads << ")\n";
    if (!doneFiles.empty()) {
        std::cout << "Skipped " << doneFiles.size() << " already scored samples (--resume)\n";
    }
    std::cout << "Idx          | Sample           | Sets    | Util    | WA (mm^2)     | Found   | Wall    | Method    | Status\n";
    std::cout << "-------------|------------------|---------|---------|---------------|---------|---------|-----------|-------\n";

    std::atomic<size_t> nextPos{0};
    std::atomic<size_t> finishedCount{0};
    std::mutex ioMtx;
    std::ofstream jsonlOut(jsonlPath, std::ios::app | std::ios::binary);

    auto workerFn = [&]() {
        while (true) {
            size_t pi = nextPos.fetch_add(1);
            if (pi >= pendingIdx.size()) break;
            const fs::path& fpath = selected[pendingIdx[pi]];
            std::string fname = fpath.filename().string();

            SampleScore s;
            s.file = fname;
            s.mode = cfg.mode;
            s.seed = cfg.seed;
            s.budgetSec = cfg.seconds;

            auto t0 = std::chrono::steady_clock::now();
            try {
                Json inputJson = Json::parse(sc_detail::readFile(fpath));
                Problem prob = prepareProblem(inputJson, true);
                s.upper = prob.upper;
                double fabricArea = static_cast<double>(prob.L) * prob.W;

                Snapshot bestSnap;
                bestSnap.n = 0;
                bestSnap.method = "empty";
                double foundSec = 0.0;

                Snapshot done = solveProblem(inputJson, cfg.seconds, cfg.mode, cfg.seed, [&](const Snapshot& sn) {
                    if ((sn.phase == "base" || sn.phase == "gain") && sn.n >= bestSnap.n) {
                        bestSnap = sn;
                        foundSec = sn.elapsed;
                    }
                });

                bool ok = verifyPlacements(prob, bestSnap.placements, bestSnap.n);
                s.wallSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                s.attempts = done.attempt;
                s.valid = ok;
                if (ok) {
                    s.n = bestSnap.n;
                    s.method = bestSnap.method;
                    s.foundSec = foundSec;
                    s.wa = fabricArea - s.n * prob.setArea;
                    s.utilization = fabricArea > 0.0 ? (s.n * prob.setArea) / fabricArea : 0.0;
                } else {
                    s.n = 0;
                    s.method = "invalid";
                    s.wa = fabricArea;
                    s.utilization = 0.0;
                }
            } catch (const std::exception& e) {
                s.wallSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                s.valid = false;
                s.method = std::string("error:") + e.what();
                s.n = 0;
                s.wa = 6000.0 * 1500.0;
                s.utilization = 0.0;
            }

            size_t idxDone = finishedCount.fetch_add(1) + 1;
            std::lock_guard<std::mutex> lk(ioMtx);
            jsonlOut << s.toJson().dump() << "\n";
            jsonlOut.flush();

            std::string prog = "[" + std::to_string(idxDone) + "/" + std::to_string(pendingIdx.size()) + "]";
            std::string setsStr = std::to_string(s.n) + "/" + std::to_string(s.upper);
            std::cout << sc_detail::padRight(prog, 12) << " | "
                      << sc_detail::padRight(s.file, 16) << " | "
                      << sc_detail::padLeft(setsStr, 7) << " | "
                      << sc_detail::padLeft(sc_detail::fmtDouble(s.utilization * 100.0, 2) + "%", 7) << " | "
                      << sc_detail::padLeft(sc_detail::fmtDouble(s.wa, 2), 13) << " | "
                      << sc_detail::padLeft(sc_detail::fmtDouble(s.foundSec, 2) + "s", 7) << " | "
                      << sc_detail::padLeft(sc_detail::fmtDouble(s.wallSec, 2) + "s", 7) << " | "
                      << sc_detail::padRight(s.method, 9) << " | "
                      << (s.valid ? "OK" : "FAIL") << "\n";
        }
    };

    std::vector<std::thread> workers;
    workers.reserve(numThreads);
    for (int i = 0; i < numThreads; ++i) workers.emplace_back(workerFn);
    for (auto& w : workers) w.join();
    jsonlOut.close();

    // Collect ordered list of all selected sample scores
    std::map<std::string, SampleScore> byFile;
    {
        std::ifstream ifs(jsonlPath);
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.empty()) continue;
            SampleScore s = SampleScore::fromJson(Json::parse(line));
            if (s.mode == cfg.mode && s.seed == cfg.seed) {
                byFile[s.file] = std::move(s);
            }
        }
    }

    std::vector<SampleScore> allScores;
    allScores.reserve(selected.size());
    int validCount = 0;
    long long totalN = 0;
    long long totalUpper = 0;
    double totalWA = 0.0;
    double totalUtil = 0.0;
    double totalFound = 0.0;
    double totalWall = 0.0;

    for (const auto& fpath : selected) {
        auto it = byFile.find(fpath.filename().string());
        if (it == byFile.end()) continue;
        const SampleScore& s = it->second;
        allScores.push_back(s);
        if (s.valid) validCount++;
        totalN += s.n;
        totalUpper += s.upper;
        totalWA += s.wa;
        totalUtil += s.utilization;
        totalFound += s.foundSec;
        totalWall += s.wallSec;
    }

    // Write scores.csv
    fs::path csvPath = cfg.outDir / "scores.csv";
    {
        std::ofstream csv(csvPath, std::ios::binary);
        csv << "sample,mode,seed,budget_s,sets,upper,utilization_pct,waste_mm2,found_s,wall_s,method,valid,attempts\n";
        for (const auto& s : allScores) {
            csv << s.file << "," << s.mode << "," << s.seed << "," << s.budgetSec << ","
                << s.n << "," << s.upper << ","
                << std::fixed << std::setprecision(3) << (s.utilization * 100.0) << ","
                << std::setprecision(2) << s.wa << ","
                << std::setprecision(4) << s.foundSec << "," << s.wallSec << ","
                << s.method << "," << (s.valid ? "true" : "false") << "," << s.attempts << "\n";
        }
    }

    // Write scores.json
    fs::path jsonPath = cfg.outDir / "scores.json";
    {
        double denom = allScores.empty() ? 1.0 : static_cast<double>(allScores.size());
        Json root = Json::object();
        Json summary = Json::object();
        summary["mode"] = cfg.mode;
        summary["seed"] = static_cast<int>(cfg.seed);
        summary["budget_s"] = cfg.seconds;
        summary["samples"] = static_cast<int>(allScores.size());
        summary["valid"] = validCount;
        summary["total_sets"] = static_cast<double>(totalN);
        summary["total_upper"] = static_cast<double>(totalUpper);
        summary["avg_util_pct"] = 100.0 * totalUtil / denom;
        summary["total_wa_mm2"] = totalWA;
        summary["avg_wa_mm2"] = totalWA / denom;
        summary["avg_found_s"] = totalFound / denom;
        summary["avg_wall_s"] = totalWall / denom;
        root["summary"] = std::move(summary);

        Json arr = Json::array();
        arr.arr.reserve(allScores.size());
        for (const auto& s : allScores) arr.push(s.toJson());
        root["scores"] = std::move(arr);

        std::ofstream jfs(jsonPath, std::ios::binary);
        jfs << root.dump() << "\n";
    }

    double denom = allScores.empty() ? 1.0 : static_cast<double>(allScores.size());
    std::cout << "\nSummary (" << allScores.size() << " samples, mode=" << cfg.mode << "):\n"
              << "  Valid       : " << validCount << "/" << allScores.size() << "\n"
              << "  Total Sets  : " << totalN << " / " << totalUpper << "\n"
              << "  Avg Util    : " << std::fixed << std::setprecision(2) << (100.0 * totalUtil / denom) << "%\n"
              << "  Total WA    : " << std::setprecision(2) << totalWA << " mm^2\n"
              << "  Avg Found   : " << std::setprecision(3) << (totalFound / denom) << " s\n"
              << "Saved list of all sample scores to:\n"
              << "  " << csvPath.string() << "\n"
              << "  " << jsonPath.string() << "\n"
              << "  " << jsonlPath.string() << "\n";
    return 0;
}

} // namespace flab
