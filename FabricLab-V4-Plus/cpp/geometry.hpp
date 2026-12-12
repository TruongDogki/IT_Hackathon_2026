#pragma once

#include "types.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace flab {

inline double calcArea(const std::vector<Pt>& verts) {
    double s = 0.0;
    size_t n = verts.size();
    for (size_t i = 0; i < n; ++i) {
        const Pt& a = verts[i];
        const Pt& b = verts[(i + 1) % n];
        s += a.x * b.y - a.y * b.x;
    }
    return std::abs(s) * 0.5;
}

inline Variant makeVariant(const PieceType& p, double angle, int slot) {
    Variant v;
    v.angle = angle;
    v.slot = slot;
    if (p.isCircle) {
        v.minx = -p.radius;
        v.miny = -p.radius;
        v.w = 2.0 * p.radius;
        v.h = 2.0 * p.radius;
        return v;
    }
    double c = std::cos(angle), s = std::sin(angle);
    double minx = INF, miny = INF, maxx = -INF, maxy = -INF;
    for (const auto& pt : p.vertices) {
        double rx = pt.x * c - pt.y * s;
        double ry = pt.x * s + pt.y * c;
        if (rx < minx) minx = rx;
        if (rx > maxx) maxx = rx;
        if (ry < miny) miny = ry;
        if (ry > maxy) maxy = ry;
    }
    v.minx = minx;
    v.miny = miny;
    v.w = maxx - minx;
    v.h = maxy - miny;
    return v;
}

inline void buildViews(PieceType& p) {
    p.views.clear();
    p.diagIndices.clear();
    if (p.isCircle) {
        p.views.push_back(makeVariant(p, 0.0, 0));
        p.views[0].uid = 16 * p.typeIdx + 0;
        p.baseEnd = 1;
        p.extEnd = 1;
        p.fineEnd = 1;
        p.diagIndices.push_back(0);
        return;
    }
    double baseAngles[4] = {0.0, PI / 2.0, PI, 3.0 * PI / 2.0};
    for (int k = 0; k < 4; ++k) {
        p.views.push_back(makeVariant(p, baseAngles[k], static_cast<int>(p.views.size())));
    }
    p.baseEnd = 4;

    // orientations(t)
    double maxLen2 = 0.0, theta = 0.0;
    size_t n = p.vertices.size();
    for (size_t i = 0; i < n; ++i) {
        const Pt& a = p.vertices[i];
        const Pt& b = p.vertices[(i + 1) % n];
        double dx = b.x - a.x, dy = b.y - a.y;
        double size = dx * dx + dy * dy;
        if (size > maxLen2) {
            maxLen2 = size;
            theta = std::atan2(a.y - b.y, a.x - b.x);
        }
    }
    double a = std::fmod(theta + 2.0 * PI, PI / 2.0);
    if (a < 0.0) a += PI / 2.0;
    if (std::min(a, PI / 2.0 - a) >= 0.001) {
        for (int k = 0; k < 4; ++k) {
            p.views.push_back(makeVariant(p, baseAngles[k] + a, static_cast<int>(p.views.size())));
        }
    }
    for (double delta : {-2.0, 2.0}) {
        double rad = delta * PI / 180.0;
        for (int k = 0; k < 4; ++k) {
            p.views.push_back(makeVariant(p, baseAngles[k] + rad, static_cast<int>(p.views.size())));
        }
    }
    p.extEnd = static_cast<int>(p.views.size());
    for (int j = 0; j < p.extEnd; ++j) {
        p.views[j].uid = 16 * p.typeIdx + j;
    }

    // fine: orientations + [-0.5, 0.5, -0.1, 0.1] deg
    for (double delta : {-0.5, 0.5, -0.1, 0.1}) {
        double rad = delta * PI / 180.0;
        for (int k = 0; k < 4; ++k) {
            p.views.push_back(makeVariant(p, baseAngles[k] + rad, static_cast<int>(p.views.size())));
        }
    }
    p.fineEnd = static_cast<int>(p.views.size());

    // diagonal: base + [-3, 3, -6, 6, -9, 9] deg
    for (int k = 0; k < 4; ++k) p.diagIndices.push_back(k);
    for (double delta : {-3.0, 3.0, -6.0, 6.0, -9.0, 9.0}) {
        double rad = delta * PI / 180.0;
        for (int k = 0; k < 4; ++k) {
            int idx = static_cast<int>(p.views.size());
            p.views.push_back(makeVariant(p, baseAngles[k] + rad, idx));
            p.diagIndices.push_back(idx);
        }
    }
}

inline Problem prepareProblem(const Json& d, bool checkFabricBounds = false) {
    if (!d.isObject()) throw std::runtime_error("JSON cần L, W và pieces.");
    const Json* jL = d.find("L");
    const Json* jW = d.find("W");
    const Json* jPieces = d.find("pieces");
    if (!jL || !jW || !jL->isNumber() || !jW->isNumber() || !(jL->nval > 0.0 && jW->nval > 0.0) ||
        !jPieces || !jPieces->isArray() || jPieces->arr.empty()) {
        throw std::runtime_error("JSON cần L, W và pieces.");
    }
    if (checkFabricBounds) {
        if (!jL->isInteger() || !jW->isInteger() || jL->nval > 6000.0 || jW->nval > 1500.0) {
            throw std::runtime_error("Khổ vải ngoài phạm vi demo");
        }
    }
    if (jPieces->arr.size() > 30) {
        throw std::runtime_error("Vượt giới hạn 30 loại, 40 mảnh hoặc 256 đỉnh");
    }
    int totalQty = 0;
    for (const auto& jp : jPieces->arr) {
        if (!jp.isObject()) throw std::runtime_error("Hình học không hợp lệ");
        const Json* jv = jp.find("vertices");
        if (jv && jv->isArray() && jv->arr.size() > 256) {
            throw std::runtime_error("Vượt giới hạn 30 loại, 40 mảnh hoặc 256 đỉnh");
        }
        const Json* jq = jp.find("quantity");
        if (jq && jq->isNumber()) totalQty += jq->asInt();
    }
    if (totalQty > 40) {
        throw std::runtime_error("Vượt giới hạn 30 loại, 40 mảnh hoặc 256 đỉnh");
    }

    Problem prob;
    prob.L = jL->asInt();
    prob.W = jW->asInt();
    std::set<std::string> ids;
    prob.types.reserve(jPieces->arr.size());

    for (size_t idx = 0; idx < jPieces->arr.size(); ++idx) {
        const Json& jp = jPieces->arr[idx];
        const Json* jid = jp.find("id");
        const Json* jq = jp.find("quantity");
        if (!jid || !jid->isString() || jid->sval.empty() || ids.count(jid->sval) ||
            !jq || !jq->isInteger() || jq->asInt() < 1) {
            throw std::runtime_error("ID hoặc quantity không hợp lệ");
        }
        ids.insert(jid->sval);

        PieceType pt;
        pt.typeIdx = static_cast<int>(idx);
        pt.id = jid->sval;
        pt.quantity = jq->asInt();

        const Json* jr = jp.find("radius");
        const Json* jv = jp.find("vertices");
        if (jr && !jr->isNull()) {
            if (!jr->isNumber() || !std::isfinite(jr->nval) || jr->nval <= 0.0 || (jv && !jv->isNull())) {
                throw std::runtime_error("Hình học không hợp lệ");
            }
            pt.isCircle = true;
            pt.radius = jr->nval;
            pt.area = PI * pt.radius * pt.radius;
        } else {
            if (!jv || !jv->isArray() || jv->arr.size() < 3) {
                throw std::runtime_error("Hình học không hợp lệ");
            }
            pt.vertices.reserve(jv->arr.size());
            for (const auto& jpt : jv->arr) {
                if (!jpt.isArray() || jpt.arr.size() != 2 ||
                    !jpt.arr[0].isNumber() || !std::isfinite(jpt.arr[0].nval) ||
                    !jpt.arr[1].isNumber() || !std::isfinite(jpt.arr[1].nval)) {
                    throw std::runtime_error("Hình học không hợp lệ");
                }
                pt.vertices.push_back({jpt.arr[0].nval, jpt.arr[1].nval});
            }
            pt.area = calcArea(pt.vertices);
        }
        if (!(pt.area > 0.0)) throw std::runtime_error("Diện tích phải dương");
        buildViews(pt);
        prob.setArea += pt.area * pt.quantity;
        prob.totalQty += pt.quantity;
        prob.types.push_back(std::move(pt));
    }

    double fabricArea = static_cast<double>(prob.L) * prob.W;
    if (!std::isfinite(prob.setArea) || prob.setArea <= 0.0) {
        throw std::runtime_error("Diện tích không hợp lệ");
    }
    prob.upper = static_cast<int>(std::floor(fabricArea / prob.setArea));
    prob.limit = std::min(prob.upper, prob.totalQty > 0 ? 10000 / prob.totalQty : 0);
    return prob;
}

inline const Profile& ensureProfile(const PieceType& t, Variant& v) {
    if (v.profile.built) return v.profile;
    int rows = static_cast<int>(std::ceil((v.h + GAP) / STEP)) + 1;
    v.profile.left.assign(rows, INF);
    v.profile.right.assign(rows, -INF);
    if (t.isCircle) {
        double r = t.radius;
        for (int i = 0; i < rows; ++i) {
            double dy = std::max({0.0, (i - 1) * STEP - GAP - r, r - i * STEP - GAP});
            double dx = std::sqrt(std::max(0.0, r * r - dy * dy));
            v.profile.left[i] = r - dx;
            v.profile.right[i] = r + dx;
        }
        v.profile.built = true;
        return v.profile;
    }
    double c = std::cos(v.angle), s = std::sin(v.angle);
    std::vector<Pt> pts(t.vertices.size());
    for (size_t i = 0; i < t.vertices.size(); ++i) {
        double x = t.vertices[i].x, y = t.vertices[i].y;
        pts[i] = {x * c - y * s - v.minx, x * s + y * c - v.miny};
    }
    size_t n = pts.size();
    for (size_t i = 0; i < n; ++i) {
        double x = pts[i].x, y = pts[i].y;
        double X = pts[(i + 1) % n].x, Y = pts[(i + 1) % n].y;
        if (y > Y) { std::swap(x, X); std::swap(y, Y); }
        int jStart = static_cast<int>(std::floor((y - GAP) / STEP));
        int jEnd = static_cast<int>(std::floor((Y + GAP) / STEP));
        for (int j = jStart; j <= jEnd && j + 1 < rows; ++j) {
            if (j + 1 < 0) continue;
            double a = (Y == y) ? x : x + (X - x) * std::max(0.0, (j * STEP - GAP - y) / (Y - y));
            double b = (Y == y) ? X : x + (X - x) * std::min(1.0, ((j + 1) * STEP + GAP - y) / (Y - y));
            v.profile.left[j + 1] = std::min({v.profile.left[j + 1], a, b});
            v.profile.right[j + 1] = std::max({v.profile.right[j + 1], a, b});
        }
    }
    v.profile.built = true;
    return v.profile;
}

inline const Slices& ensureShape(const PieceType& t, Variant& v, Stats& stats) {
    if (v.slices.built) {
        stats.hits++;
        return v.slices;
    }
    stats.misses++;
    double c = std::cos(v.angle), s = std::sin(v.angle);
    std::vector<Pt> points;
    if (!t.isCircle) {
        points.resize(t.vertices.size());
        for (size_t i = 0; i < t.vertices.size(); ++i) {
            double x = t.vertices[i].x, y = t.vertices[i].y;
            points[i] = {c * x - s * y - v.minx, s * x + c * y - v.miny};
        }
    }
    std::vector<std::pair<double, double>> spans;
    std::vector<double> cross;
    for (int j = -1; j * PITCH < v.h + PAD; ++j) {
        double lo = j * PITCH - PAD;
        double hi = (j + 1) * PITCH + PAD;
        double mid = (lo + hi) * 0.5;
        spans.clear();
        cross.clear();
        if (t.isCircle) {
            double r = t.radius;
            double dy = std::max({0.0, lo - r, r - hi});
            double dx = std::sqrt(std::max(0.0, r * r - dy * dy));
            spans.emplace_back(r - dx, r + dx);
        } else {
            size_t n = points.size();
            for (size_t i = 0; i < n; ++i) {
                double x = points[i].x, y = points[i].y;
                double u = points[(i + 1) % n].x, w = points[(i + 1) % n].y;
                if (y > w) { std::swap(x, u); std::swap(y, w); }
                if (y > hi || w < lo) continue;
                auto at = [&](double h) { return x + (u - x) * (h - y) / (w - y); };
                if (y <= mid && w > mid) cross.push_back(at(mid));
                double a = (y == w) ? x : at(std::max(y, lo));
                double b = (y == w) ? u : at(std::min(w, hi));
                spans.emplace_back(std::min(a, b), std::max(a, b));
            }
            std::sort(cross.begin(), cross.end());
            for (size_t i = 1; i < cross.size(); i += 2) {
                spans.emplace_back(cross[i - 1], cross[i]);
            }
        }
        std::sort(spans.begin(), spans.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
        std::vector<double> band;
        for (const auto& sp : spans) {
            if (band.empty() || sp.first > band.back() + 1e-8) {
                band.push_back(sp.first);
                band.push_back(sp.second);
            } else {
                band.back() = std::max(band.back(), sp.second);
            }
        }
        v.slices.left.push_back(band.front());
        v.slices.right.push_back(band.back());
        v.slices.bands.push_back(std::move(band));
    }
    int nb = static_cast<int>(v.slices.bands.size());
    v.slices.order.resize(nb);
    for (int j = 0; j < nb; ++j) v.slices.order[j] = j;
    std::sort(v.slices.order.begin(), v.slices.order.end(), [&](int a, int b) {
        return (v.slices.right[b] - v.slices.left[b]) < (v.slices.right[a] - v.slices.left[a]) ? false
             : (v.slices.right[b] - v.slices.left[b]) > (v.slices.right[a] - v.slices.left[a]);
    });
    v.slices.built = true;
    return v.slices;
}

inline std::vector<PlacementOut> buildOutput(const Problem& prob, const std::vector<PlacedItem>& placed) {
    std::vector<PlacementOut> res;
    res.reserve(placed.size());
    for (const auto& a : placed) {
        const PieceType& t = prob.types[a.typeIdx];
        const Variant& v = t.views[a.varIdx];
        PlacementOut p;
        p.setId = (a.copy / t.quantity) + 1;
        p.typeIdx = a.typeIdx;
        p.pieceId = t.id;
        p.isCircle = t.isCircle;
        double tx = a.x - v.minx, ty = a.y - v.miny;
        double c = std::cos(v.angle), s = std::sin(v.angle);
        if (t.isCircle) {
            p.center = {tx, ty};
        } else {
            p.vertices.reserve(t.vertices.size());
            for (const auto& pt : t.vertices) {
                p.vertices.push_back({pt.x * c - pt.y * s + tx, pt.x * s + pt.y * c + ty});
            }
        }
        res.push_back(std::move(p));
    }
    return res;
}

// ======================== Independent Geometry Verifier (geometry.js) ========================

namespace detail {

struct VerifyEdge {
    Pt p, q;
    double l, r, s, t;
};

struct VerifyBox {
    Pt p;
    double r = 0.0;
    double l = 0.0, h = 0.0, b = 0.0, t = 0.0;
    std::vector<VerifyEdge> edges;
};

inline double dist(const Pt& a, const Pt& b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

inline double cross(const Pt& a, const Pt& b, const Pt& p) {
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

inline bool nearSeg(const Pt& p, const Pt& a, const Pt& b, double g) {
    double x = b.x - a.x, y = b.y - a.y;
    double denom = x * x + y * y;
    double t = denom == 0.0 ? 0.0 : std::min(1.0, std::max(0.0, ((p.x - a.x) * x + (p.y - a.y) * y) / denom));
    double dx = p.x - a.x - t * x;
    double dy = p.y - a.y - t * y;
    return dx * dx + dy * dy < g * g;
}

inline bool insidePoly(const Pt& pt, const VerifyBox& poly) {
    bool hit = false;
    for (const auto& e : poly.edges) {
        if ((e.p.y > pt.y) != (e.q.y > pt.y) &&
            pt.x < e.p.x + (pt.y - e.p.y) * (e.q.x - e.p.x) / (e.q.y - e.p.y)) {
            hit = !hit;
        }
    }
    return hit;
}

inline bool boxConflict(const VerifyBox& a, const VerifyBox& b) {
    double g = 1.0 - CHECK_EPS + a.r + b.r;
    if (a.r > 0.0 && b.r > 0.0) return dist(a.p, b.p) < g;
    if (b.r > 0.0) return boxConflict(b, a);
    if (insidePoly(a.p, b)) return true;
    if (a.r > 0.0) {
        for (const auto& e : b.edges) {
            if (nearSeg(a.p, e.p, e.q, g)) return true;
        }
        return false;
    }
    if (insidePoly(b.p, a)) return true;
    for (const auto& ea : a.edges) {
        for (const auto& eb : b.edges) {
            if (ea.l > eb.r + g || eb.l > ea.r + g || ea.s > eb.t + g || eb.s > ea.t + g) continue;
            if (cross(ea.p, ea.q, eb.p) * cross(ea.p, ea.q, eb.q) < 0.0 &&
                cross(eb.p, eb.q, ea.p) * cross(eb.p, eb.q, ea.q) < 0.0) {
                return true;
            }
            if (nearSeg(ea.p, eb.p, eb.q, g) || nearSeg(ea.q, eb.p, eb.q, g) ||
                nearSeg(eb.p, ea.p, ea.q, g) || nearSeg(eb.q, ea.p, ea.q, g)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace detail

inline bool verifyPlacements(const Problem& prob, const std::vector<PlacementOut>& placements, int n) {
    std::unordered_map<std::string, const PieceType*> byId;
    for (const auto& t : prob.types) byId[t.id] = &t;

    std::map<int, std::map<std::string, int>> counts;
    std::vector<detail::VerifyBox> boxes;
    boxes.reserve(placements.size());

    for (const auto& a : placements) {
        auto it = byId.find(a.pieceId);
        if (it == byId.end()) return false;
        const PieceType* t = it->second;
        if (t->isCircle != a.isCircle) return false;
        if (a.setId < 1 || a.setId > n) return false;
        counts[a.setId][t->id]++;

        double r = t->isCircle ? t->radius : 0.0;
        std::vector<Pt> v;
        if (t->isCircle) {
            if (!std::isfinite(a.center.x) || !std::isfinite(a.center.y)) return false;
            v.push_back(a.center);
        } else {
            if (a.vertices.size() != t->vertices.size()) return false;
            for (const auto& p : a.vertices) {
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
            }
            v = a.vertices;
            const auto& w = t->vertices;
            auto angle = [](const std::vector<Pt>& z) {
                return std::atan2(z[1].y - z[0].y, z[1].x - z[0].x);
            };
            double theta = angle(v) - angle(w);
            double c = std::cos(theta), s = std::sin(theta);
            for (size_t i = 0; i < w.size(); ++i) {
                double x = w[i].x - w[0].x;
                double y = w[i].y - w[0].y;
                Pt expected{v[0].x + x * c - y * s, v[0].y + x * s + y * c};
                if (detail::dist(v[i], expected) > 1e-6) return false;
            }
        }

        double minx = INF, maxx = -INF, miny = INF, maxy = -INF;
        for (const auto& p : v) {
            minx = std::min(minx, p.x);
            maxx = std::max(maxx, p.x);
            miny = std::min(miny, p.y);
            maxy = std::max(maxy, p.y);
        }
        detail::VerifyBox box;
        box.p = v[0];
        box.r = r;
        box.l = minx - r;
        box.h = maxx + r;
        box.b = miny - r;
        box.t = maxy + r;
        if (box.l < -CHECK_EPS || box.b < -CHECK_EPS || box.h > prob.L + CHECK_EPS || box.t > prob.W + CHECK_EPS) {
            return false;
        }
        box.edges.reserve(v.size());
        for (size_t i = 0; i < v.size(); ++i) {
            const Pt& p = v[i];
            const Pt& q = v[(i + 1) % v.size()];
            box.edges.push_back({p, q, std::min(p.x, q.x), std::max(p.x, q.x), std::min(p.y, q.y), std::max(p.y, q.y)});
        }
        boxes.push_back(std::move(box));
    }

    if (static_cast<int>(counts.size()) != n) return false;
    for (const auto& kv : counts) {
        for (const auto& t : prob.types) {
            auto it = kv.second.find(t.id);
            if (it == kv.second.end() || it->second != t.quantity) return false;
        }
    }

    std::sort(boxes.begin(), boxes.end(), [](const auto& a, const auto& b) { return a.l < b.l; });
    for (size_t i = 0; i < boxes.size(); ++i) {
        const auto& a = boxes[i];
        for (size_t j = i + 1; j < boxes.size() && boxes[j].l < a.h + 1.0; ++j) {
            const auto& b = boxes[j];
            if (a.t + 1.0 > b.b && b.t + 1.0 > a.b && detail::boxConflict(a, b)) return false;
        }
    }
    return true;
}

inline bool verifyJsonSolution(const Problem& prob, const Json& solution, int& outN) {
    const Json* jPlacements = solution.find("placements");
    if (!jPlacements || !jPlacements->isArray()) return false;
    std::set<int> setIds;
    std::unordered_map<std::string, const PieceType*> byId;
    for (const auto& t : prob.types) byId[t.id] = &t;

    std::vector<PlacementOut> pls;
    pls.reserve(jPlacements->arr.size());
    for (const auto& ja : jPlacements->arr) {
        if (!ja.isObject()) return false;
        const Json* jsid = ja.find("set_id");
        const Json* jpid = ja.find("piece_id");
        if (!jsid || !jsid->isInteger() || !jpid || !jpid->isString()) return false;
        int sid = jsid->asInt();
        setIds.insert(sid);
        auto it = byId.find(jpid->sval);
        if (it == byId.end()) return false;
        const PieceType* t = it->second;

        const Json* jc = ja.find("center");
        const Json* jv = ja.find("vertices");
        PlacementOut p;
        p.setId = sid;
        p.typeIdx = t->typeIdx;
        p.pieceId = t->id;
        p.isCircle = t->isCircle;
        if (t->isCircle) {
            if (jv && !jv->isNull()) return false;
            if (!jc || !jc->isArray() || jc->arr.size() != 2 || !jc->arr[0].isNumber() || !jc->arr[1].isNumber()) return false;
            p.center = {jc->arr[0].nval, jc->arr[1].nval};
        } else {
            if (jc && !jc->isNull()) return false;
            if (!jv || !jv->isArray()) return false;
            p.vertices.reserve(jv->arr.size());
            for (const auto& q : jv->arr) {
                if (!q.isArray() || q.arr.size() != 2 || !q.arr[0].isNumber() || !q.arr[1].isNumber()) return false;
                p.vertices.push_back({q.arr[0].nval, q.arr[1].nval});
            }
        }
        pls.push_back(std::move(p));
    }
    outN = static_cast<int>(setIds.size());
    return verifyPlacements(prob, pls, outN);
}

} // namespace flab
