#include "score_all.hpp"
#include <iostream>
#include <string>

static void printUsage() {
    std::cerr << "Usage:\n"
              << "  score_all.exe <samplesDir> [outDir=scores_out] [options]\n"
              << "Options:\n"
              << "  --mode M       Solver mode (default: v4plus; valid: v5,hfpr,v4plus,v4,v3plus,v3,hybrid,contour)\n"
              << "  --seconds N    Time budget in seconds per sample (default: 5, max: 110)\n"
              << "  --seed S       PRNG seed (default: 1)\n"
              << "  --offset N     Start from sample index N (default: 0)\n"
              << "  --limit N      Max samples to run, 0 = all (default: 0)\n"
              << "  --threads T    Parallel worker threads (default: 1)\n"
              << "  --resume       Skip samples already recorded in <outDir>/scores.jsonl\n";
}

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            printUsage();
            return 1;
        }
        flab::ScoreConfig cfg;
        cfg.inputDir = argv[1];
        int optStart = 2;
        if (argc >= 3 && argv[2][0] != '-') {
            cfg.outDir = argv[2];
            optStart = 3;
        }

        for (int i = optStart; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--mode" && i + 1 < argc) {
                cfg.mode = argv[++i];
            } else if (a == "--seconds" && i + 1 < argc) {
                cfg.seconds = std::stod(argv[++i]);
            } else if (a == "--seed" && i + 1 < argc) {
                cfg.seed = static_cast<uint32_t>(std::stoul(argv[++i]));
            } else if (a == "--offset" && i + 1 < argc) {
                cfg.offset = std::stoull(argv[++i]);
            } else if (a == "--limit" && i + 1 < argc) {
                cfg.limit = std::stoull(argv[++i]);
            } else if (a == "--threads" && i + 1 < argc) {
                cfg.threads = std::stoi(argv[++i]);
            } else if (a == "--resume") {
                cfg.resume = true;
            } else if (a == "--help" || a == "-h") {
                printUsage();
                return 0;
            } else {
                throw std::runtime_error("Unknown option: " + a);
            }
        }
        return flab::runScoreAll(cfg);
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
