#include "score_all.hpp"
#include "server.hpp"
#include "tests.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;

static std::string readText(const fs::path& p) {
    if (p.string() == "-") {
        std::ostringstream oss;
        oss << std::cin.rdbuf();
        return oss.str();
    }
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) throw std::runtime_error("Cannot open file: " + p.string());
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

static void writeNewFile(const fs::path& p, const std::string& content) {
    if (fs::exists(p)) throw std::runtime_error("Output file already exists: " + p.string());
    std::ofstream ofs(p, std::ios::binary);
    if (!ofs) throw std::runtime_error("Cannot write file: " + p.string());
    ofs << content;
}

static fs::path findWebRoot(const fs::path& exePath, const fs::path& explicitRoot) {
    if (!explicitRoot.empty()) return explicitRoot;
    if (fs::exists(fs::current_path() / "index.html")) return fs::current_path();
    fs::path exeDir = exePath.parent_path();
    if (fs::exists(exeDir / "index.html")) return exeDir;
    if (fs::exists(exeDir.parent_path() / "index.html")) return exeDir.parent_path();
    return fs::current_path();
}

static flab::Json inspectSolution(const flab::Json& inputJson, const flab::Json& solJson) {
    flab::Problem prob = flab::prepareProblem(inputJson, false);
    int n = 0;
    if (!flab::verifyJsonSolution(prob, solJson, n)) {
        throw std::runtime_error("Kết quả không đạt kiểm tra hình học hoặc số lượng");
    }
    double used = n * prob.setArea;
    double fabric = static_cast<double>(prob.L) * prob.W;
    flab::Json res = flab::Json::object();
    res["n"] = n;
    res["wa"] = fabric - used;
    res["utilization"] = fabric > 0 ? used / fabric : 0.0;
    return res;
}

static std::string makePlacementsJson(const std::vector<flab::PlacementOut>& pls) {
    flab::Json root = flab::Json::object();
    flab::Json arr = flab::Json::array();
    arr.arr.reserve(pls.size());
    for (const auto& p : pls) arr.push(flab::placementToJson(p));
    root["placements"] = std::move(arr);
    return root.dump();
}

int main(int argc, char** argv) {
    try {
        std::vector<std::string> args;
        for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);

        if (args.size() >= 2 && args[1] == "--serve") {
            int port = 8080;
            fs::path explicitWeb;
            bool openBrowser = false;
            for (size_t i = 2; i < args.size(); ++i) {
                if (args[i] == "--web" && i + 1 < args.size()) {
                    explicitWeb = args[++i];
                } else if (args[i] == "--open") {
                    openBrowser = true;
                } else if (args[i] == "--port" && i + 1 < args.size()) {
                    port = std::stoi(args[++i]);
                } else if (!args[i].empty() && std::isdigit(static_cast<unsigned char>(args[i][0]))) {
                    port = std::stoi(args[i]);
                }
            }
            fs::path webRoot = findWebRoot(args[0], explicitWeb);
            if (openBrowser) {
#ifdef _WIN32
                std::string url = "http://127.0.0.1:" + std::to_string(port) + "/";
                ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
            }
            flab::HttpServer server(webRoot);
            return server.run(port);
        }

        if (args.size() >= 2 && args[1] == "--test") {
            fs::path samplesDir = (args.size() >= 3) ? fs::path(args[2]) : (findWebRoot(args[0], {}) / "samples");
            return flab::runAllTests(samplesDir);
        }

        if (args.size() >= 2 && args[1] == "scores") {
            if (args.size() < 3) {
                std::cerr << "Usage: fabric_lab scores <samplesDir> [outDir=scores_out] [--mode v4plus] [--seconds 5] [--seed 1] [--offset 0] [--limit 0] [--threads 1] [--resume]\n";
                return 1;
            }
            flab::ScoreConfig cfg;
            cfg.inputDir = args[2];
            size_t optStart = 3;
            if (args.size() >= 4 && !args[3].empty() && args[3][0] != '-') {
                cfg.outDir = args[3];
                optStart = 4;
            }
            for (size_t i = optStart; i < args.size(); ++i) {
                const std::string& a = args[i];
                if (a == "--mode" && i + 1 < args.size()) cfg.mode = args[++i];
                else if (a == "--seconds" && i + 1 < args.size()) cfg.seconds = std::stod(args[++i]);
                else if (a == "--seed" && i + 1 < args.size()) cfg.seed = static_cast<uint32_t>(std::stoul(args[++i]));
                else if (a == "--offset" && i + 1 < args.size()) cfg.offset = std::stoull(args[++i]);
                else if (a == "--limit" && i + 1 < args.size()) cfg.limit = std::stoull(args[++i]);
                else if (a == "--threads" && i + 1 < args.size()) cfg.threads = std::stoi(args[++i]);
                else if (a == "--resume") cfg.resume = true;
            }
            return flab::runScoreAll(cfg);
        }

        if (args.size() < 3) {
            std::cerr << "Usage:\n"
                      << "  fabric_lab --serve [port=8080] [--web dir] [--open]\n"
                      << "  fabric_lab --test [samplesDir]\n"
                      << "  fabric_lab scores <samplesDir> [outDir=scores_out] [--mode v4plus] [--seconds 5] [--seed 1] [--offset 0] [--limit 0] [--threads 1] [--resume]\n"
                      << "  fabric_lab solve <input.json> <output.json|-> [seconds=110] [mode=v4plus] [seed=1]\n"
                      << "  fabric_lab check <input.json> <output.json>\n"
                      << "  fabric_lab batch <inputDir> <newOutputDir> [seconds=110] [mode=v4plus] [seed=1]\n";
            return 1;
        }

        const std::string& cmd = args[1];
        const std::string& file = args[2];
        if (cmd != "solve" && cmd != "check" && cmd != "batch") {
            throw std::runtime_error("Unknown command: " + cmd);
        }

        if (cmd == "check") {
            if (args.size() < 4) throw std::runtime_error("Missing output.json");
            auto inJson = flab::Json::parse(readText(file));
            auto outJson = flab::Json::parse(readText(args[3]));
            std::cout << inspectSolution(inJson, outJson).dump() << "\n";
            return 0;
        }

        std::string out = (args.size() >= 4) ? args[3] : "-";
        double sec = (args.size() >= 5) ? std::stod(args[4]) : 110.0;
        std::string mode = (args.size() >= 6) ? args[5] : "v4plus";
        uint32_t seed = (args.size() >= 7) ? static_cast<uint32_t>(std::stoul(args[6])) : 1u;

        if (!std::isfinite(sec) || sec <= 0.0 || sec > 110.0 || !flab::isValidMode(mode)) {
            throw std::runtime_error("Chọn thời gian tìm kiếm trong (0,110] giây và hfpr, v4plus, v4, v3plus, v3, hybrid hoặc contour");
        }

        bool isBatch = (cmd == "batch");
        std::vector<fs::path> files;
        if (isBatch) {
            if (out == "-") throw std::runtime_error("Cần thư mục đầu vào có JSON và thư mục đầu ra mới");
            for (const auto& entry : fs::directory_iterator(file)) {
                if (entry.is_regular_file() && entry.path().extension() == ".json") {
                    files.push_back(entry.path());
                }
            }
            std::sort(files.begin(), files.end());
            if (files.empty()) throw std::runtime_error("Không tìm thấy tệp JSON trong thư mục đầu vào");
            fs::create_directory(out);
        } else {
            files.emplace_back(file);
        }

        for (const auto& fpath : files) {
            auto t0 = std::chrono::steady_clock::now();
            flab::Json input = flab::Json::parse(readText(fpath));
            flab::Problem prob = flab::prepareProblem(input, false);
            double foundSec = 0.0;
            flab::Snapshot bestSnap;
            bestSnap.n = 0;
            bestSnap.method = "empty";

            flab::Snapshot done = flab::solveProblem(input, sec, mode, seed, [&](const flab::Snapshot& sn) {
                if ((sn.phase == "base" || sn.phase == "gain") && sn.n >= bestSnap.n) {
                    bestSnap = sn;
                    foundSec = sn.elapsed;
                }
            });

            std::string jsonStr = makePlacementsJson(bestSnap.placements);
            if (isBatch) {
                writeNewFile(fs::path(out) / fpath.filename(), jsonStr);
            } else if (out == "-") {
                std::cout << jsonStr << "\n";
            } else {
                writeNewFile(out, jsonStr);
            }

            double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            double used = bestSnap.n * prob.setArea;
            double fabric = static_cast<double>(prob.L) * prob.W;
            flab::Json rep = flab::Json::object();
            rep["file"] = fpath.filename().string();
            rep["n"] = bestSnap.n;
            rep["method"] = bestSnap.method;
            rep["found"] = foundSec;
            rep["mode"] = mode;
            rep["wa"] = fabric - used;
            rep["utilization"] = fabric > 0 ? used / fabric : 0.0;
            rep["stats"] = flab::statsToJson(done.stats);
            rep["attempts"] = done.attempt;
            rep["seconds"] = wall;
            std::string line = rep.dump();
            std::cerr << line << "\n";
            if (isBatch) {
                std::ofstream rfs(fs::path(out) / "report.jsonl", std::ios::app);
                rfs << line << "\n";
            }
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
