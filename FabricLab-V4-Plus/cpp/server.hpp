#pragma once

#include "engine.hpp"
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketType = SOCKET;
constexpr SocketType INVALID_SOCK = INVALID_SOCKET;
inline void closeSocket(SocketType s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketType = int;
constexpr SocketType INVALID_SOCK = -1;
inline void closeSocket(SocketType s) { close(s); }
#endif

namespace flab {

struct SolveJob {
    std::string id;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> finished{false};
    std::mutex mtx;
    std::condition_variable cv;
    std::deque<std::string> events;
    std::thread worker;

    ~SolveJob() {
        cancelled.store(true);
        if (worker.joinable()) worker.join();
    }

    void pushEvent(std::string payload) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            events.push_back(std::move(payload));
        }
        cv.notify_all();
    }
};

class HttpServer {
public:
    explicit HttpServer(std::filesystem::path webRoot) : webRoot_(std::move(webRoot)) {}

    ~HttpServer() {
        std::lock_guard<std::mutex> lk(jobsMtx_);
        for (auto& kv : jobs_) kv.second->cancelled.store(true);
        jobs_.clear();
    }

    int run(int port) {
#ifdef _WIN32
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            std::cerr << "WSAStartup failed\n";
            return 1;
        }
#endif
        SocketType serverFd = socket(AF_INET, SOCK_STREAM, 0);
        if (serverFd == INVALID_SOCK) {
            std::cerr << "Cannot create socket\n";
            return 1;
        }

        int opt = 1;
        setsockopt(serverFd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<uint16_t>(port));

        if (bind(serverFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            std::cerr << "Cannot bind port " << port << "\n";
            closeSocket(serverFd);
            return 1;
        }
        if (listen(serverFd, 32) != 0) {
            std::cerr << "Listen failed\n";
            closeSocket(serverFd);
            return 1;
        }

        std::cout << "Fabric Lab C++ server listening on http://127.0.0.1:" << port << "/\n";
        std::cout.flush();

        while (true) {
            SocketType client = accept(serverFd, nullptr, nullptr);
            if (client == INVALID_SOCK) continue;
            std::thread(&HttpServer::handleClient, this, client).detach();
        }

        closeSocket(serverFd);
#ifdef _WIN32
        WSACleanup();
#endif
        return 0;
    }

private:
    std::filesystem::path webRoot_;
    std::mutex jobsMtx_;
    std::unordered_map<std::string, std::shared_ptr<SolveJob>> jobs_;
    std::atomic<uint64_t> nextJobId_{1};

    static bool sendAll(SocketType s, const char* data, size_t len) {
        size_t sent = 0;
        while (sent < len) {
            int n = send(s, data + sent, static_cast<int>(len - sent), 0);
            if (n <= 0) return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    static bool sendStr(SocketType s, const std::string& str) {
        return sendAll(s, str.data(), str.size());
    }

    static void sendHttp(SocketType s, int code, const std::string& statusText, const std::string& contentType, const std::string& body) {
        std::ostringstream oss;
        oss << "HTTP/1.1 " << code << " " << statusText << "\r\n"
            << "Content-Type: " << contentType << "\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Cache-Control: no-store\r\n"
            << "Access-Control-Allow-Origin: *\r\n"
            << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
            << "Access-Control-Allow-Headers: Content-Type\r\n"
            << "Connection: close\r\n\r\n";
        std::string hdr = oss.str();
        if (sendStr(s, hdr)) sendStr(s, body);
    }

    static std::string toLower(std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    static std::string urlDecode(const std::string& s) {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '%' && i + 2 < s.size()) {
                int v = 0;
                std::istringstream iss(s.substr(i + 1, 2));
                if (iss >> std::hex >> v) {
                    out.push_back(static_cast<char>(v));
                    i += 2;
                    continue;
                }
            } else if (s[i] == '+') {
                out.push_back(' ');
                continue;
            }
            out.push_back(s[i]);
        }
        return out;
    }

    static std::string queryParam(const std::string& target, const std::string& name) {
        size_t q = target.find('?');
        if (q == std::string::npos) return "";
        std::string qs = target.substr(q + 1);
        size_t pos = 0;
        while (pos < qs.size()) {
            size_t amp = qs.find('&', pos);
            std::string part = (amp == std::string::npos) ? qs.substr(pos) : qs.substr(pos, amp - pos);
            size_t eq = part.find('=');
            if (eq != std::string::npos && urlDecode(part.substr(0, eq)) == name) {
                return urlDecode(part.substr(eq + 1));
            }
            if (amp == std::string::npos) break;
            pos = amp + 1;
        }
        return "";
    }

    bool readRequest(SocketType s, std::string& method, std::string& target, std::string& body) {
        std::string buf;
        char tmp[8192];
        size_t headerEnd = std::string::npos;
        while ((headerEnd = buf.find("\r\n\r\n")) == std::string::npos) {
            int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) return false;
            buf.append(tmp, static_cast<size_t>(n));
            if (buf.size() > 65536 && headerEnd == std::string::npos) return false;
        }
        std::string hdr = buf.substr(0, headerEnd);
        body = buf.substr(headerEnd + 4);

        size_t lineEnd = hdr.find("\r\n");
        std::string reqLine = (lineEnd == std::string::npos) ? hdr : hdr.substr(0, lineEnd);
        std::istringstream rls(reqLine);
        if (!(rls >> method >> target)) return false;

        size_t contentLength = 0;
        size_t pos = (lineEnd == std::string::npos) ? hdr.size() : lineEnd + 2;
        while (pos < hdr.size()) {
            size_t nxt = hdr.find("\r\n", pos);
            std::string line = (nxt == std::string::npos) ? hdr.substr(pos) : hdr.substr(pos, nxt - pos);
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                std::string k = toLower(line.substr(0, colon));
                std::string v = line.substr(colon + 1);
                while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
                if (k == "content-length") {
                    contentLength = static_cast<size_t>(std::stoull(v));
                }
            }
            if (nxt == std::string::npos) break;
            pos = nxt + 2;
        }

        if (contentLength > 16 * 1024 * 1024) return false;
        while (body.size() < contentLength) {
            int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) return false;
            body.append(tmp, static_cast<size_t>(n));
        }
        if (body.size() > contentLength) body.resize(contentLength);
        return true;
    }

    static Json prepareResponse(const Json& inputJson, bool checkBounds) {
        Problem prob = prepareProblem(inputJson, checkBounds);
        Json res = Json::object();
        res["L"] = prob.L;
        res["W"] = prob.W;
        res["upper"] = prob.upper;
        res["totalQty"] = prob.totalQty;
        res["supportsV5"] = true;
        Json typesArr = Json::array();
        for (auto& t : prob.types) {
            Json to = Json::object();
            to["id"] = t.id;
            to["quantity"] = t.quantity;
            to["area"] = t.area;
            if (t.isCircle) {
                to["radius"] = t.radius;
            } else {
                Json vs = Json::array();
                for (const auto& pt : t.vertices) {
                    Json q = Json::array();
                    q.push(pt.x);
                    q.push(pt.y);
                    vs.push(std::move(q));
                }
                to["vertices"] = std::move(vs);
            }
            auto viewToJson = [&](Variant& v, bool withProfile) {
                Json vo = Json::object();
                vo["angle"] = v.angle;
                vo["minx"] = v.minx;
                vo["miny"] = v.miny;
                vo["w"] = v.w;
                vo["h"] = v.h;
                if (withProfile) {
                    const Profile& prof = ensureProfile(t, v);
                    Json rArr = Json::array();
                    rArr.arr.reserve(prof.right.size());
                    for (double rv : prof.right) rArr.push(rv);
                    vo["right"] = std::move(rArr);
                }
                return vo;
            };
            Json baseArr = Json::array();
            for (int i = 0; i < t.baseEnd; ++i) baseArr.push(viewToJson(t.views[i], false));
            to["variants"] = std::move(baseArr);

            Json viewsArr = Json::array();
            for (auto& v : t.views) viewsArr.push(viewToJson(v, true));
            to["views"] = std::move(viewsArr);
            typesArr.push(std::move(to));
        }
        res["types"] = std::move(typesArr);
        return res;
    }

    void handleClient(SocketType client) {
        std::string method, target, body;
        if (!readRequest(client, method, target, body)) {
            closeSocket(client);
            return;
        }
        std::string path = target;
        size_t q = path.find('?');
        if (q != std::string::npos) path = path.substr(0, q);

        if (method == "OPTIONS") {
            sendHttp(client, 204, "No Content", "text/plain", "");
            closeSocket(client);
            return;
        }

        if (method == "GET" && (path == "/" || path == "/index.html")) {
            std::filesystem::path idxPath = webRoot_ / "index.html";
            std::ifstream ifs(idxPath, std::ios::binary);
            if (!ifs) {
                sendHttp(client, 404, "Not Found", "text/plain; charset=utf-8", "Missing index.html");
            } else {
                std::ostringstream oss;
                oss << ifs.rdbuf();
                sendHttp(client, 200, "OK", "text/html; charset=utf-8", oss.str());
            }
            closeSocket(client);
            return;
        }

        if (method == "GET" && path == "/api/health") {
            sendHttp(client, 200, "OK", "application/json", "{\"ok\":true,\"engine\":\"cpp20\"}");
            closeSocket(client);
            return;
        }

        if (method == "POST" && path == "/api/prepare") {
            try {
                Json req = Json::parse(body);
                const Json* checkB = req.find("checkBounds");
                const Json* input = req.find("input") ? req.find("input") : &req;
                bool cb = checkB ? checkB->asBool(false) : false;
                Json out = prepareResponse(*input, cb);
                sendHttp(client, 200, "OK", "application/json; charset=utf-8", out.dump());
            } catch (const std::exception& e) {
                Json err = Json::object();
                err["error"] = std::string(e.what());
                sendHttp(client, 400, "Bad Request", "application/json; charset=utf-8", err.dump());
            }
            closeSocket(client);
            return;
        }

        if (method == "POST" && path == "/api/verify") {
            try {
                Json req = Json::parse(body);
                const Json& input = req.at("input");
                Problem prob = prepareProblem(input, false);
                int actualN = 0;
                bool ok = verifyJsonSolution(prob, req, actualN);
                Json res = Json::object();
                res["valid"] = ok;
                res["n"] = actualN;
                double used = actualN * prob.setArea;
                double fabricArea = static_cast<double>(prob.L) * prob.W;
                res["upper"] = prob.upper;
                res["utilization"] = fabricArea > 0 ? used / fabricArea : 0.0;
                res["wa"] = fabricArea - used;
                sendHttp(client, 200, "OK", "application/json; charset=utf-8", res.dump());
            } catch (const std::exception& e) {
                Json err = Json::object();
                err["valid"] = false;
                err["error"] = std::string(e.what());
                sendHttp(client, 400, "Bad Request", "application/json; charset=utf-8", err.dump());
            }
            closeSocket(client);
            return;
        }

        if (method == "POST" && path == "/api/solve") {
            try {
                Json req = Json::parse(body);
                Json input = req.at("input");
                double seconds = req.find("seconds") ? req.at("seconds").asDouble(10.0) : 10.0;
                std::string mode = req.find("mode") ? req.at("mode").asString("v4plus") : "v4plus";
                uint32_t seed = req.find("seed") ? static_cast<uint32_t>(req.at("seed").asInt(1)) : 1u;

                // Validate early so invalid input returns 400 immediately
                if (!isValidMode(mode)) throw std::runtime_error("Chế độ không hợp lệ");
                prepareProblem(input, true);

                auto job = std::make_shared<SolveJob>();
                job->id = std::to_string(nextJobId_.fetch_add(1));

                {
                    std::lock_guard<std::mutex> lk(jobsMtx_);
                    // Keep map bounded: cancel/drop finished old jobs
                    for (auto it = jobs_.begin(); it != jobs_.end();) {
                        if (it->second->finished.load()) it = jobs_.erase(it);
                        else ++it;
                    }
                    jobs_[job->id] = job;
                }

                job->worker = std::thread([job, input = std::move(input), seconds, mode, seed]() {
                    try {
                        Snapshot done = solveProblem(
                            input, seconds, mode, seed,
                            [&](const Snapshot& sn) {
                                job->pushEvent(snapshotToJson(sn).dump());
                            },
                            &job->cancelled
                        );
                        job->pushEvent(snapshotToJson(done).dump());
                    } catch (const std::exception& e) {
                        Json err = Json::object();
                        err["error"] = std::string(e.what());
                        job->pushEvent(err.dump());
                    }
                    job->finished.store(true);
                    job->cv.notify_all();
                });

                Json res = Json::object();
                res["jobId"] = job->id;
                sendHttp(client, 200, "OK", "application/json; charset=utf-8", res.dump());
            } catch (const std::exception& e) {
                Json err = Json::object();
                err["error"] = std::string(e.what());
                sendHttp(client, 400, "Bad Request", "application/json; charset=utf-8", err.dump());
            }
            closeSocket(client);
            return;
        }

        if (method == "GET" && path == "/api/events") {
            std::string id = queryParam(target, "id");
            std::shared_ptr<SolveJob> job;
            {
                std::lock_guard<std::mutex> lk(jobsMtx_);
                auto it = jobs_.find(id);
                if (it != jobs_.end()) job = it->second;
            }
            if (!job) {
                sendHttp(client, 404, "Not Found", "application/json", "{\"error\":\"Job not found\"}");
                closeSocket(client);
                return;
            }

            std::string hdr =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: text/event-stream; charset=utf-8\r\n"
                "Cache-Control: no-cache\r\n"
                "Access-Control-Allow-Origin: *\r\n"
                "Connection: close\r\n\r\n";
            if (!sendStr(client, hdr)) {
                job->cancelled.store(true);
                closeSocket(client);
                return;
            }

            while (true) {
                std::string payload;
                {
                    std::unique_lock<std::mutex> lk(job->mtx);
                    job->cv.wait(lk, [&]() {
                        return !job->events.empty() || job->finished.load();
                    });
                    if (job->events.empty() && job->finished.load()) break;
                    payload = std::move(job->events.front());
                    job->events.pop_front();
                }
                std::string frame = "data: " + payload + "\n\n";
                if (!sendStr(client, frame)) {
                    job->cancelled.store(true);
                    break;
                }
            }
            closeSocket(client);
            return;
        }

        if (method == "POST" && path == "/api/stop") {
            std::string id = queryParam(target, "id");
            if (id.empty() && !body.empty()) {
                try {
                    Json req = Json::parse(body);
                    if (const Json* jid = req.find("jobId")) id = jid->asString();
                } catch (...) {}
            }
            std::lock_guard<std::mutex> lk(jobsMtx_);
            if (!id.empty()) {
                auto it = jobs_.find(id);
                if (it != jobs_.end()) it->second->cancelled.store(true);
            } else {
                for (auto& kv : jobs_) kv.second->cancelled.store(true);
            }
            sendHttp(client, 200, "OK", "application/json", "{\"stopped\":true}");
            closeSocket(client);
            return;
        }

        sendHttp(client, 404, "Not Found", "text/plain", "Not Found");
        closeSocket(client);
    }
};

} // namespace flab
