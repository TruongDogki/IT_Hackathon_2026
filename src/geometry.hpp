#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace hfpr {

constexpr double PI = 3.14159265358979323846;
constexpr double CHECK_EPS = 1e-7;       // Matches FabricLab-V4-Plus/src/geometry.js (stricter than BTC 1e-6)
constexpr double EXACT_GAP = 1.0015;     // Safe clearance >= 1.0 mm
constexpr double EDGE_PAD = 0.0005;      // Safe fabric boundary margin

struct Pt {
    double x = 0.0;
    double y = 0.0;
};

struct Edge {
    Pt a, b;
    double minX, maxX, minY, maxY;
};

struct Poly {
    std::vector<Pt> v;
    std::vector<Edge> edges;
    double minX = 0, maxX = 0, minY = 0, maxY = 0;
    double area = 0.0;
    double perim = 0.0;

    void build() {
        minX = minY = 1e18;
        maxX = maxY = -1e18;
        edges.clear();
        edges.reserve(v.size());
        double a2 = 0.0;
        double pm = 0.0;
        size_t n = v.size();
        for (size_t i = 0; i < n; ++i) {
            const Pt& p = v[i];
            const Pt& q = v[(i + 1) % n];
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
            edges.push_back({p, q, std::min(p.x, q.x), std::max(p.x, q.x), std::min(p.y, q.y), std::max(p.y, q.y)});
            a2 += p.x * q.y - q.x * p.y;
            pm += std::hypot(q.x - p.x, q.y - p.y);
        }
        area = std::fabs(a2) * 0.5;
        perim = pm;
    }
};

struct PieceType {
    int typeIdx = 0;
    std::string id;
    int quantity = 0;
    bool isCircle = false;
    double radius = 0.0;
    std::vector<Pt> origVerts;
    double area = 0.0;
    double perim = 0.0;
    double effArea = 0.0; // Area + 0.5 * g * perim + pi * g^2 / 4
    double maxDim = 0.0;
    double origW = 0.0, origH = 0.0;
};

struct Problem {
    int L = 6000;
    int W = 1500;
    std::vector<PieceType> pieces;
    double setArea = 0.0;
    double setEffArea = 0.0;
    int totalQty = 0;
    int upperBound = 0;
    int effUpperBound = 0;
};

struct PlacementOut {
    int setId = 1;
    int typeIdx = 0;
    double angle = 0.0;
    double tx = 0.0, ty = 0.0; // For polygon: Q_i = T + Rot(angle) * P_i. For circle: center = (tx, ty)
};

// ======================== JSON Parser ========================

struct JsonParser {
    const std::string& s;
    size_t i = 0;

    void skip() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
    }
    bool match(char c) {
        skip();
        if (i < s.size() && s[i] == c) { ++i; return true; }
        return false;
    }
    void expect(char c) {
        skip();
        if (i >= s.size() || s[i] != c) {
            std::cerr << "JSON parse error: expected '" << c << "' at pos " << i << "\n";
            std::exit(1);
        }
        ++i;
    }
    std::string parseString() {
        expect('"');
        std::string out;
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) { ++i; out.push_back(s[i++]); }
            else out.push_back(s[i++]);
        }
        expect('"');
        return out;
    }
    double parseNumber() {
        skip();
        size_t start = i;
        if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
        while (i < s.size() && (std::isdigit((unsigned char)s[i]) || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '-' || s[i] == '+')) {
            if ((s[i] == '-' || s[i] == '+') && i > start && s[i - 1] != 'e' && s[i - 1] != 'E') break;
            ++i;
        }
        return std::stod(s.substr(start, i - start));
    }
};

inline Problem loadProblem(const std::filesystem::path& path) {
    std::ifstream ifs(path);
    if (!ifs) {
        std::cerr << "Cannot open input file\n";
        std::exit(1);
    }
    std::stringstream buf;
    buf << ifs.rdbuf();
    std::string s = buf.str();
    // Strip UTF-8 BOM if present
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) {
        s.erase(0, 3);
    }

    JsonParser p{s, 0};
    Problem prob;
    p.expect('{');
    while (!p.match('}')) {
        std::string key = p.parseString();
        p.expect(':');
        if (key == "L") prob.L = (int)std::llround(p.parseNumber());
        else if (key == "W") prob.W = (int)std::llround(p.parseNumber());
        else if (key == "pieces") {
            p.expect('[');
            while (!p.match(']')) {
                PieceType pt;
                pt.typeIdx = (int)prob.pieces.size();
                p.expect('{');
                while (!p.match('}')) {
                    std::string pk = p.parseString();
                    p.expect(':');
                    if (pk == "id") pt.id = p.parseString();
                    else if (pk == "quantity") pt.quantity = (int)std::llround(p.parseNumber());
                    else if (pk == "radius") {
                        pt.isCircle = true;
                        pt.radius = p.parseNumber();
                    } else if (pk == "vertices") {
                        p.expect('[');
                        while (!p.match(']')) {
                            p.expect('[');
                            double x = p.parseNumber();
                            p.expect(',');
                            double y = p.parseNumber();
                            p.expect(']');
                            pt.origVerts.push_back({x, y});
                            p.match(',');
                        }
                    }
                    p.match(',');
                }
                if (pt.isCircle) {
                    pt.area = PI * pt.radius * pt.radius;
                    pt.perim = 2.0 * PI * pt.radius;
                    pt.origW = pt.origH = 2.0 * pt.radius;
                    pt.maxDim = 2.0 * pt.radius;
                } else {
                    Poly tmp;
                    tmp.v = pt.origVerts;
                    tmp.build();
                    pt.area = tmp.area;
                    pt.perim = tmp.perim;
                    pt.origW = tmp.maxX - tmp.minX;
                    pt.origH = tmp.maxY - tmp.minY;
                    pt.maxDim = std::max(pt.origW, pt.origH);
                }
                pt.effArea = pt.area + 0.5 * pt.perim + PI * 0.25;
                prob.setArea += pt.area * pt.quantity;
                prob.setEffArea += pt.effArea * pt.quantity;
                prob.totalQty += pt.quantity;
                prob.pieces.push_back(std::move(pt));
                p.match(',');
            }
        }
        p.match(',');
    }
    double fabricArea = (double)prob.L * prob.W;
    prob.upperBound = prob.setArea > 0 ? (int)std::floor(fabricArea / prob.setArea) : 0;
    prob.effUpperBound = prob.setEffArea > 0 ? (int)std::floor(fabricArea / prob.setEffArea) : 0;
    prob.upperBound = std::min(prob.upperBound, prob.totalQty > 0 ? 10000 / prob.totalQty : 0);
    prob.effUpperBound = std::min(prob.effUpperBound, prob.upperBound);
    return prob;
}

// ======================== Exact Vector Geometry ========================

inline double ptSegDist2(double px, double py, double ax, double ay, double bx, double by) {
    double dx = bx - ax, dy = by - ay;
    double l2 = dx * dx + dy * dy;
    if (l2 == 0.0) {
        double ex = px - ax, ey = py - ay;
        return ex * ex + ey * ey;
    }
    double t = ((px - ax) * dx + (py - ay) * dy) / l2;
    if (t < 0.0) t = 0.0;
    else if (t > 1.0) t = 1.0;
    double cx = ax + t * dx - px;
    double cy = ay + t * dy - py;
    return cx * cx + cy * cy;
}

inline double cross2(const Pt& a, const Pt& b, const Pt& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

inline bool segStrictIntersect(const Pt& a, const Pt& b, const Pt& c, const Pt& d) {
    double c1 = cross2(a, b, c), c2 = cross2(a, b, d);
    double c3 = cross2(c, d, a), c4 = cross2(c, d, b);
    return ((c1 > 0 && c2 < 0) || (c1 < 0 && c2 > 0)) &&
           ((c3 > 0 && c4 < 0) || (c3 < 0 && c4 > 0));
}

inline bool pointInPoly(double px, double py, const Poly& poly) {
    if (px < poly.minX || px > poly.maxX || py < poly.minY || py > poly.maxY) return false;
    bool inside = false;
    const auto& v = poly.v;
    size_t n = v.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        double xi = v[i].x, yi = v[i].y;
        double xj = v[j].x, yj = v[j].y;
        if (((yi > py) != (yj > py)) &&
            (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
            inside = !inside;
        }
    }
    return inside;
}

struct ExactShape {
    bool isCircle = false;
    double cx = 0.0, cy = 0.0, r = 0.0;
    Poly poly;
    double minX = 0, maxX = 0, minY = 0, maxY = 0;

    static ExactShape fromPlacement(const PieceType& pt, double angle, double tx, double ty) {
        ExactShape es;
        if (pt.isCircle) {
            es.isCircle = true;
            es.cx = tx;
            es.cy = ty;
            es.r = pt.radius;
            es.minX = tx - pt.radius;
            es.maxX = tx + pt.radius;
            es.minY = ty - pt.radius;
            es.maxY = ty + pt.radius;
        } else {
            es.isCircle = false;
            double c = std::cos(angle), s = std::sin(angle);
            es.poly.v.reserve(pt.origVerts.size());
            for (const auto& q : pt.origVerts) {
                es.poly.v.push_back({q.x * c - q.y * s + tx, q.x * s + q.y * c + ty});
            }
            es.poly.build();
            es.minX = es.poly.minX;
            es.maxX = es.poly.maxX;
            es.minY = es.poly.minY;
            es.maxY = es.poly.maxY;
        }
        return es;
    }
};

// Returns true iff dist(A, B) < gap (i.e. conflict)
inline bool exactShapesConflict(const ExactShape& A, const ExactShape& B, double gap) {
    if (A.maxX + gap <= B.minX || B.maxX + gap <= A.minX ||
        A.maxY + gap <= B.minY || B.maxY + gap <= A.minY) {
        return false;
    }
    if (A.isCircle && B.isCircle) {
        double g = gap + A.r + B.r;
        double dx = A.cx - B.cx, dy = A.cy - B.cy;
        return dx * dx + dy * dy < g * g;
    }
    if (B.isCircle) return exactShapesConflict(B, A, gap);
    if (A.isCircle) {
        if (pointInPoly(A.cx, A.cy, B.poly)) return true;
        double g = gap + A.r;
        double g2 = g * g;
        for (const auto& e : B.poly.edges) {
            if (A.cx + g < e.minX || A.cx - g > e.maxX || A.cy + g < e.minY || A.cy - g > e.maxY) continue;
            if (ptSegDist2(A.cx, A.cy, e.a.x, e.a.y, e.b.x, e.b.y) < g2) return true;
        }
        return false;
    }
    // Polygon vs Polygon
    double g2 = gap * gap;
    for (const auto& ea : A.poly.edges) {
        if (ea.maxX + gap < B.minX || B.maxX + gap < ea.minX ||
            ea.maxY + gap < B.minY || B.maxY + gap < ea.minY) continue;
        for (const auto& eb : B.poly.edges) {
            if (ea.maxX + gap < eb.minX || eb.maxX + gap < ea.minX ||
                ea.maxY + gap < eb.minY || eb.maxY + gap < ea.minY) continue;
            if (segStrictIntersect(ea.a, ea.b, eb.a, eb.b)) return true;
            if (ptSegDist2(ea.a.x, ea.a.y, eb.a.x, eb.a.y, eb.b.x, eb.b.y) < g2) return true;
            if (ptSegDist2(ea.b.x, ea.b.y, eb.a.x, eb.a.y, eb.b.x, eb.b.y) < g2) return true;
            if (ptSegDist2(eb.a.x, eb.a.y, ea.a.x, ea.a.y, ea.b.x, ea.b.y) < g2) return true;
            if (ptSegDist2(eb.b.x, eb.b.y, ea.a.x, ea.a.y, ea.b.x, ea.b.y) < g2) return true;
        }
    }
    if (pointInPoly(A.poly.v[0].x, A.poly.v[0].y, B.poly)) return true;
    if (pointInPoly(B.poly.v[0].x, B.poly.v[0].y, A.poly)) return true;
    return false;
}

// Strict verifier matching BOTH FabricLab-V4-Plus/src/geometry.js AND official BTC spec
inline bool verifySolution(const Problem& prob, const std::vector<PlacementOut>& placements, int expectedN) {
    if (expectedN == 0) return placements.empty();
    std::vector<std::vector<int>> setCounts(expectedN + 1, std::vector<int>(prob.pieces.size(), 0));
    std::vector<ExactShape> shapes;
    shapes.reserve(placements.size());

    for (const auto& pl : placements) {
        if (pl.setId < 1 || pl.setId > expectedN) return false;
        if (pl.typeIdx < 0 || pl.typeIdx >= (int)prob.pieces.size()) return false;
        setCounts[pl.setId][pl.typeIdx]++;
        const auto& pt = prob.pieces[pl.typeIdx];
        ExactShape es = ExactShape::fromPlacement(pt, pl.angle, pl.tx, pl.ty);
        if (es.minX < -CHECK_EPS || es.minY < -CHECK_EPS ||
            es.maxX > prob.L + CHECK_EPS || es.maxY > prob.W + CHECK_EPS) {
            return false;
        }
        shapes.push_back(std::move(es));
    }

    for (int s = 1; s <= expectedN; ++s) {
        for (size_t t = 0; t < prob.pieces.size(); ++t) {
            if (setCounts[s][t] != prob.pieces[t].quantity) return false;
        }
    }

    // Sweep-line by minX
    std::vector<int> order(shapes.size());
    for (size_t i = 0; i < shapes.size(); ++i) order[i] = (int)i;
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return shapes[a].minX < shapes[b].minX;
    });

    double checkGap = 1.0 - CHECK_EPS;
    for (size_t i = 0; i < order.size(); ++i) {
        const auto& A = shapes[order[i]];
        for (size_t j = i + 1; j < order.size(); ++j) {
            const auto& B = shapes[order[j]];
            if (B.minX >= A.maxX + 1.0) break;
            if (A.maxY + 1.0 > B.minY && B.maxY + 1.0 > A.minY) {
                if (exactShapesConflict(A, B, checkGap)) return false;
            }
        }
    }
    return true;
}

inline void writeSolutionJson(const std::filesystem::path& outPath, const Problem& prob, const std::vector<PlacementOut>& placements) {
    std::vector<int> idx(placements.size());
    for (size_t i = 0; i < idx.size(); ++i) idx[i] = (int)i;
    std::sort(idx.begin(), idx.end(), [&](int a, int b) {
        if (placements[a].setId != placements[b].setId) return placements[a].setId < placements[b].setId;
        return placements[a].typeIdx < placements[b].typeIdx;
    });

    std::ofstream ofs(outPath);
    if (!ofs) {
        std::cerr << "Cannot write output file\n";
        std::exit(1);
    }
    ofs << std::fixed << std::setprecision(10);
    ofs << "{\"placements\":[\n";
    for (size_t k = 0; k < idx.size(); ++k) {
        const auto& pl = placements[idx[k]];
        const auto& pt = prob.pieces[pl.typeIdx];
        ofs << "{\"set_id\":" << pl.setId << ",\"piece_id\":\"" << pt.id << "\",";
        if (pt.isCircle) {
            ofs << "\"center\":[" << pl.tx << "," << pl.ty << "]}";
        } else {
            double c = std::cos(pl.angle), s = std::sin(pl.angle);
            ofs << "\"vertices\":[";
            for (size_t j = 0; j < pt.origVerts.size(); ++j) {
                if (j) ofs << ",";
                double qx = pt.origVerts[j].x * c - pt.origVerts[j].y * s + pl.tx;
                double qy = pt.origVerts[j].x * s + pt.origVerts[j].y * c + pl.ty;
                ofs << "[" << qx << "," << qy << "]";
            }
            ofs << "]}";
        }
        if (k + 1 < idx.size()) ofs << ",";
        ofs << "\n";
    }
    ofs << "]}\n";
}

inline void writeSolutionSvg(const std::filesystem::path& svgPath, const Problem& prob, const std::vector<PlacementOut>& placements) {
    static const char* palette[12] = {
        "#ef4444", "#14b8a6", "#f59e0b", "#3b82f6", "#8b5cf6", "#ec4899",
        "#22c55e", "#f97316", "#06b6d4", "#a855f7", "#eab308", "#84cc16"
    };
    std::ofstream ofs(svgPath);
    if (!ofs) return;
    ofs << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 " << prob.L << " " << prob.W
        << "' width='1200' height='300' style='background:#0f172a'>\n";
    ofs << "<rect x='0' y='0' width='" << prob.L << "' height='" << prob.W
        << "' fill='#1e293b' stroke='#94a3b8' stroke-width='4'/>\n";
    ofs << std::fixed << std::setprecision(2);
    for (const auto& pl : placements) {
        const auto& pt = prob.pieces[pl.typeIdx];
        const char* col = palette[pl.typeIdx % 12];
        if (pt.isCircle) {
            ofs << "<circle cx='" << pl.tx << "' cy='" << (prob.W - pl.ty) << "' r='" << pt.radius
                << "' fill='" << col << "' fill-opacity='0.82' stroke='#0f172a' stroke-width='1.2'/>\n";
        } else {
            double c = std::cos(pl.angle), s = std::sin(pl.angle);
            ofs << "<polygon points='";
            for (const auto& q : pt.origVerts) {
                double qx = q.x * c - q.y * s + pl.tx;
                double qy = q.x * s + q.y * c + pl.ty;
                ofs << qx << "," << (prob.W - qy) << " ";
            }
            ofs << "' fill='" << col << "' fill-opacity='0.82' stroke='#0f172a' stroke-width='1.2'/>\n";
        }
    }
    ofs << "</svg>\n";
}

} // namespace hfpr
