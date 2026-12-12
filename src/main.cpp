#include "geometry.hpp"
#include "hfpr_solver.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

static std::vector<std::filesystem::path> getArgs(int argc, char** argv) {
    std::vector<std::filesystem::path> res;
#ifdef _WIN32
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv) {
        res.reserve(wargc);
        for (int i = 0; i < wargc; ++i) res.emplace_back(wargv[i]);
        LocalFree(wargv);
        return res;
    }
#endif
    res.reserve(argc);
    for (int i = 0; i < argc; ++i) res.emplace_back(argv[i]);
    return res;
}

int main(int argc, char** argv) {
    auto args = getArgs(argc, argv);
    if (args.size() < 3) {
        std::cerr << "Usage: hfpr_solver <input.json> <output.json> [time_sec] [--time|-t SEC] [--seed S] [--svg out.svg] [--trace]\n"
                  << "  Default time_sec: $HFPR_TIME env var if set, otherwise 5.0s\n";
        return 1;
    }

    std::filesystem::path inputPath = args[1];
    std::filesystem::path outputPath = args[2];
    double timeSec = 5.0;
    if (const char* envTime = std::getenv("HFPR_TIME")) {
        try {
            double v = std::stod(envTime);
            if (v > 0.0) timeSec = v;
        } catch (...) {}
    }
    uint32_t seed = 42;
    std::filesystem::path svgPath;
    bool trace = false;

    for (size_t i = 3; i < args.size(); ++i) {
        std::string arg = args[i].string();
        if (arg == "--trace") {
            trace = true;
        } else if ((arg == "--time" || arg == "-t") && i + 1 < args.size()) {
            timeSec = std::stod(args[++i].string());
        } else if (arg.rfind("--time=", 0) == 0) {
            timeSec = std::stod(arg.substr(7));
        } else if (arg == "--seed" && i + 1 < args.size()) {
            seed = (uint32_t)std::stoul(args[++i].string());
        } else if (arg == "--svg" && i + 1 < args.size()) {
            svgPath = args[++i];
        } else if (!arg.empty() && arg[0] != '-') {
            timeSec = std::stod(arg);
        }
    }
    if (!(timeSec > 0.0)) timeSec = 5.0;
    if (trace) {
        std::cerr << "[HFPR] time_budget=" << std::fixed << std::setprecision(1) << timeSec
                  << "s seed=" << seed << "\n";
    }

    auto t0 = std::chrono::steady_clock::now();
    hfpr::Problem prob = hfpr::loadProblem(inputPath);
    hfpr::HFPRSolver solver(prob, trace);

    int bestN = 0;
    auto placements = solver.solve(timeSec, bestN, seed);
    bool valid = hfpr::verifySolution(prob, placements, bestN);
    if (!valid) {
        std::cerr << "INTERNAL ERROR: verification failed, falling back to empty layout\n";
        placements.clear();
        bestN = 0;
    }

    hfpr::writeSolutionJson(outputPath, prob, placements);
    if (!svgPath.empty()) {
        hfpr::writeSolutionSvg(svgPath, prob, placements);
    }

    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double wa = (double)prob.L * prob.W - bestN * prob.setArea;
    double util = (prob.L > 0 && prob.W > 0) ? (bestN * prob.setArea) / ((double)prob.L * prob.W) : 0.0;

    std::cout << std::fixed
              << "{\"valid\":" << (valid ? "true" : "false")
              << ",\"n\":" << bestN
              << ",\"upper\":" << prob.upperBound
              << ",\"placements\":" << placements.size()
              << ",\"wa\":" << std::setprecision(4) << wa
              << ",\"utilization\":" << std::setprecision(6) << util
              << ",\"time_budget\":" << std::setprecision(1) << timeSec
              << ",\"elapsed\":" << std::setprecision(3) << elapsed
              << ",\"stats\":{\"block_n\":" << solver.stats.blockStrategyN
              << ",\"seeded_n\":" << solver.stats.phase1SeededN
              << ",\"evictions\":" << solver.stats.evictions
              << ",\"rearrange\":" << solver.stats.rearrangePasses
              << ",\"compactions\":" << solver.stats.compactionMoves
              << ",\"cont_shifts\":" << solver.stats.continuousShifts
              << ",\"cont_gain_mm\":" << std::setprecision(1) << solver.stats.continuousGainMm
              << ",\"upward_probes\":" << solver.stats.upwardProbes
              << ",\"upward_gains\":" << solver.stats.upwardGains
              << ",\"pairs\":" << solver.stats.pairPlacements
              << ",\"restarts\":" << solver.stats.globalRestarts
              << ",\"alns_rounds\":" << solver.stats.alnsRounds
              << "}}\n";
    return 0;
}
