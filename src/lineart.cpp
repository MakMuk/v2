#include "lineart.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <queue>

namespace lineart {
namespace {

using Mask = std::vector<uint8_t>;
using Plane = std::vector<float>;
constexpr float PI = 3.14159265358979f;
constexpr int DX[8] = {1, 1, 0, -1, -1, -1, 0, 1};
constexpr int DY[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr int FILL_RADIUS = 3; // areas at least 2r+1 px wide count as solid fills

// ---------------------------------------------------------------- pixels -> mask

float onWhite(uint8_t v, uint8_t a) { return 255.f + (v - 255.f) * (a / 255.f); }
float luma(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }

/// Source pixel range covered by destination cell i.
std::pair<int, int> cell(int i, int src, int dst) {
    int a = static_cast<int>(static_cast<int64_t>(i) * src / dst);
    int b = static_cast<int>(static_cast<int64_t>(i + 1) * src / dst);
    return {a, std::max(a + 1, b)};
}

Plane blur(Plane const& in, int w, int h, float sigma) {
    int r = static_cast<int>(std::ceil(sigma * 3));
    std::vector<float> k(2 * r + 1);
    float sum = 0;
    for (int i = -r; i <= r; i++) sum += k[i + r] = std::exp(-i * i / (2 * sigma * sigma));
    for (auto& v : k) v /= sum;
    Plane tmp(in.size()), out(in.size());
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float acc = 0;
            for (int i = -r; i <= r; i++) acc += k[i + r] * in[y * w + std::clamp(x + i, 0, w - 1)];
            tmp[y * w + x] = acc;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float acc = 0;
            for (int i = -r; i <= r; i++) acc += k[i + r] * tmp[std::clamp(y + i, 0, h - 1) * w + x];
            out[y * w + x] = acc;
        }
    return out;
}

/// Keeps all `strong` pixels plus any `weak` pixels connected to them.
Mask hysteresis(Mask const& strong, Mask const& weak, int w, int h) {
    Mask out = strong;
    std::vector<int> stack;
    for (int i = 0; i < w * h; i++)
        if (strong[i]) stack.push_back(i);
    while (!stack.empty()) {
        int i = stack.back();
        stack.pop_back();
        for (int d = 0; d < 8; d++) {
            int x = i % w + DX[d], y = i / w + DY[d];
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            int j = y * w + x;
            if (!out[j] && weak[j]) out[j] = 1, stack.push_back(j);
        }
    }
    return out;
}

std::vector<std::vector<int>> components(Mask const& m, int w, int h) {
    std::vector<std::vector<int>> result;
    Mask seen(m.size(), 0);
    for (int s = 0; s < w * h; s++) {
        if (!m[s] || seen[s]) continue;
        std::vector<int> comp{s};
        seen[s] = 1;
        for (size_t k = 0; k < comp.size(); k++) {
            int i = comp[k];
            for (int d = 0; d < 8; d++) {
                int x = i % w + DX[d], y = i / w + DY[d];
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                int j = y * w + x;
                if (m[j] && !seen[j]) seen[j] = 1, comp.push_back(j);
            }
        }
        result.push_back(std::move(comp));
    }
    return result;
}

void removeSmall(Mask& m, int w, int h, int minSize) {
    for (auto const& c : components(m, w, h))
        if (static_cast<int>(c.size()) < minSize)
            for (int i : c) m[i] = 0;
}

/// Is this input already line art (mostly near-black and near-white, no colour)?
bool looksLikeInk(uint8_t const* px, int n) {
    int extreme = 0;
    for (int i = 0; i < n; i++, px += 4) {
        float r = onWhite(px[0], px[3]), g = onWhite(px[1], px[3]), b = onWhite(px[2], px[3]);
        float y = luma(r, g, b);
        float chroma = std::max({r, g, b}) - std::min({r, g, b});
        if (y < 70 || (y > 195 && chroma < 50)) extreme++;
    }
    return extreme > n * 0.88f;
}

struct InkModel { int threshold; bool invert; };

InkModel inkModel(uint8_t const* px, int w, int h) {
    int n = w * h;
    auto first = px;
    double hist[256] = {}, total = 0;
    for (int i = 0; i < n; i++, px += 4) {
        float y = luma(onWhite(px[0], px[3]), onWhite(px[1], px[3]), onWhite(px[2], px[3]));
        hist[std::clamp(static_cast<int>(y), 0, 255)]++;
    }
    for (int i = 0; i < 256; i++) total += i * hist[i];
    // Otsu's threshold
    double wb = 0, sb = 0, best = -1;
    int thr = 128;
    for (int t = 0; t < 255; t++) {
        wb += hist[t];
        sb += t * hist[t];
        double wf = n - wb;
        if (wb == 0 || wf == 0) continue;
        double diff = sb / wb - (total - sb) / wf;
        if (wb * wf * diff * diff > best) best = wb * wf * diff * diff, thr = t + 1;
    }
    thr = std::clamp(thr, 70, 190);
    double dark = 0;
    for (int i = 0; i < thr; i++) dark += hist[i];
    // white-on-black art: mostly dark, including the frame around the edge
    int edge = 0, edgeDark = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x += (y == 0 || y == h - 1) ? 1 : std::max(1, w - 1)) {
            auto p = first + (static_cast<size_t>(y) * w + x) * 4;
            edge++;
            edgeDark += luma(onWhite(p[0], p[3]), onWhite(p[1], p[3]), onWhite(p[2], p[3])) < thr;
        }
    return {thr, dark > n * 0.55 && dark < n * 0.995 && edgeDark > edge * 0.6};
}

/// Threshold at full resolution, then shrink without losing hairlines.
Mask inkMask(uint8_t const* px, int sw, int sh, int w, int h, InkModel model) {
    Plane cov(w * h, 0.f);
    for (int y = 0; y < h; y++) {
        auto [y0, y1] = cell(y, sh, h);
        for (int x = 0; x < w; x++) {
            auto [x0, x1] = cell(x, sw, w);
            int hit = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++) {
                    auto p = px + (static_cast<size_t>(j) * sw + i) * 4;
                    float l = luma(onWhite(p[0], p[3]), onWhite(p[1], p[3]), onWhite(p[2], p[3]));
                    hit += (l < model.threshold) != model.invert;
                }
            cov[y * w + x] = static_cast<float>(hit) / ((x1 - x0) * (y1 - y0));
        }
    }
    // Solid cells, plus the crest of any hairline that only partly covers its cells.
    Mask out(w * h, 0);
    auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? 0.f : cov[y * w + x]; };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float c = at(x, y);
            bool crest = (c >= at(x - 1, y) && c > at(x + 1, y)) || (c >= at(x, y - 1) && c > at(x, y + 1));
            out[y * w + x] = c >= 0.5f || (c >= 0.18f && crest);
        }
    return out;
}

/// Extended difference-of-Gaussians: marks the *dark side* of each edge, so outlines
/// come out as single lines, and keeps genuinely dark regions as solid fills.
Mask outlineMask(uint8_t const* px, int sw, int sh, int w, int h, float sensitivity, float fill) {
    Plane ch[4];
    for (auto& p : ch) p.assign(w * h, 0.f);
    for (int y = 0; y < h; y++) {
        auto [y0, y1] = cell(y, sh, h);
        for (int x = 0; x < w; x++) {
            auto [x0, x1] = cell(x, sw, w);
            float r = 0, g = 0, b = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++) {
                    auto p = px + (static_cast<size_t>(j) * sw + i) * 4;
                    r += onWhite(p[0], p[3]), g += onWhite(p[1], p[3]), b += onWhite(p[2], p[3]);
                }
            float inv = 1.f / ((x1 - x0) * (y1 - y0));
            int k = y * w + x;
            ch[0][k] = r * inv, ch[1][k] = g * inv, ch[2][k] = b * inv;
            ch[3][k] = luma(r, g, b) * inv;
        }
    }
    Plane soft[4], diff[4];
    for (int c = 0; c < 4; c++) {
        soft[c] = blur(ch[c], w, h, 0.7f);
        diff[c] = blur(ch[c], w, h, 1.8f);
        for (int i = 0; i < w * h; i++) diff[c][i] = soft[c][i] - diff[c][i];
    }
    float edge = 18.f - 13.f * std::clamp(sensitivity, 0.f, 1.f);
    float black = 130.f * std::clamp(fill, 0.f, 1.f);
    Mask strong(w * h), weak(w * h);
    for (int i = 0; i < w * h; i++) {
        // Let the strongest channel pick ONE side of the edge, otherwise colour
        // boundaries (yellow on blue, say) get outlined twice.
        float response = diff[3][i], strongest = std::abs(response) * 1.5f;
        for (int c = 0; c < 3; c++)
            if (std::abs(diff[c][i]) > strongest) strongest = std::abs(diff[c][i]), response = diff[c][i] * 0.7f;
        strong[i] = response < -edge || soft[3][i] < black;
        weak[i] = response < -edge * 0.5f;
    }
    return hysteresis(strong, weak, w, h);
}

// ---------------------------------------------------------------- mask -> shapes

template <class F>
void forEachPixel(Shape const& s, int w, int h, F&& f) {
    float c = std::cos(s.angle * PI / 180), n = std::sin(s.angle * PI / 180);
    float ex = (std::abs(c) * s.w + std::abs(n) * s.h) / 2;
    float ey = (std::abs(n) * s.w + std::abs(c) * s.h) / 2;
    int x0 = std::max(0, static_cast<int>(s.cx - ex)), x1 = std::min(w - 1, static_cast<int>(s.cx + ex));
    int y0 = std::max(0, static_cast<int>(s.cy - ey)), y1 = std::min(h - 1, static_cast<int>(s.cy + ey));
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float dx = x + 0.5f - s.cx, dy = y + 0.5f - s.cy;
            float u = (dx * c + dy * n) / (s.w / 2), v = (-dx * n + dy * c) / (s.h / 2);
            if (s.round ? u * u + v * v <= 1.001f : std::abs(u) <= 1.001f && std::abs(v) <= 1.001f)
                f(y * w + x);
        }
}

/// Square-window erosion (erode=true) or dilation.
Mask morph(Mask const& in, int w, int h, int r, bool erode) {
    Mask tmp(in.size()), out(in.size());
    auto pass = [&](Mask const& src, Mask& dst, int stepX, int stepY) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint8_t v = erode ? 1 : 0;
                for (int k = -r; k <= r; k++) {
                    int i = x + k * stepX, j = y + k * stepY;
                    uint8_t s = (i < 0 || j < 0 || i >= w || j >= h) ? 0 : src[j * w + i];
                    v = erode ? (v & s) : (v | s);
                }
                dst[y * w + x] = v;
            }
    };
    pass(in, tmp, 1, 0);
    pass(tmp, out, 0, 1);
    return out;
}

/// Fits an ellipse to a blob from its image moments; true if the blob really is one.
bool fitEllipse(std::vector<int> const& comp, Mask const& mask, int w, int h, Shape& out) {
    double mx = 0, my = 0, xx = 0, yy = 0, xy = 0, n = comp.size();
    for (int i : comp) mx += i % w + 0.5, my += i / w + 0.5;
    mx /= n, my /= n;
    for (int i : comp) {
        double dx = i % w + 0.5 - mx, dy = i / w + 0.5 - my;
        xx += dx * dx / n, yy += dy * dy / n, xy += dx * dy / n;
    }
    double mean = (xx + yy) / 2, spread = std::hypot((xx - yy) / 2, xy);
    float a = 2 * std::sqrt(mean + spread), b = 2 * std::sqrt(std::max(0.0, mean - spread));
    float angle = spread > mean * 0.03 ? 0.5 * std::atan2(2 * xy, xx - yy) * 180 / PI : 0;
    for (float grow = 1.f; grow >= 0; grow -= 0.25f) { // thick regions are a bit shrunken
        Shape s{static_cast<float>(mx), static_cast<float>(my), 2 * (a + grow), 2 * (b + grow), angle, true};
        int inside = 0, total = 0;
        forEachPixel(s, w, h, [&](int i) { total++, inside += mask[i]; });
        if (inside < total * 0.96f || total > n * 1.35f) continue;
        Mask area(mask.size(), 0);
        Shape loose = s;
        loose.w += 1, loose.h += 1;
        forEachPixel(loose, w, h, [&](int i) { area[i] = 1; });
        int held = 0;
        for (int i : comp) held += area[i];
        if (held < n * 0.97f) return false;
        out = s;
        return true;
    }
    return false;
}

/// One object for blobs that are really a single tilted bar, box, circle or oval.
void coverBoxes(Mask const& mask, Mask const& thick, Mask& covered, int w, int h, bool circles,
                std::vector<Shape>& out) {
    for (auto const& comp : components(thick, w, h)) {
        if (comp.size() < 30) continue;
        Shape best{};
        float bestArea = 1e30f;
        for (int deg = 0; deg < 90; deg += 3) {
            float c = std::cos(deg * PI / 180), n = std::sin(deg * PI / 180);
            float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
            for (int i : comp) {
                float x = i % w + 0.5f, y = i / w + 0.5f;
                float u = x * c + y * n, v = -x * n + y * c;
                u0 = std::min(u0, u), u1 = std::max(u1, u);
                v0 = std::min(v0, v), v1 = std::max(v1, v);
            }
            float bw = u1 - u0 + 1, bh = v1 - v0 + 1;
            if (bw * bh < bestArea) {
                bestArea = bw * bh;
                float mu = (u0 + u1) / 2, mv = (v0 + v1) / 2;
                best = {mu * c - mv * n, mu * n + mv * c, bw, bh, static_cast<float>(deg)};
            }
        }
        int inside = 0, total = 0;
        forEachPixel(best, w, h, [&](int i) { total++, inside += mask[i]; });
        bool boxy = comp.size() >= bestArea * 0.9f && inside >= total * 0.95f;
        if (!boxy && !(circles && fitEllipse(comp, mask, w, h, best))) continue;
        out.push_back(best);
        forEachPixel(best, w, h, [&](int i) { covered[i] = 1; });
    }
}

/// Greedy set cover with maximal rectangles. Every object is the same colour, so
/// rectangles may overlap freely, which needs far fewer objects than tiling.
void coverRects(Mask const& mask, Mask const& thick, Mask& covered, int w, int h, int minGain,
                std::vector<Shape>& out) {
    struct Rect {
        int gain, x0, y0, x1, y1;
        bool operator<(Rect const& o) const { return gain < o.gain; }
    };
    std::vector<int> sat((w + 1) * (h + 1), 0), rowSum((w + 1) * h, 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int i = y * w + x, s = (y + 1) * (w + 1) + x + 1;
            int target = thick[i] && !covered[i];
            sat[s] = target + sat[s - 1] + sat[s - w - 1] - sat[s - w - 2];
            rowSum[y * (w + 1) + x + 1] = rowSum[y * (w + 1) + x] + mask[i];
        }
    if (sat.back() < minGain) return;

    std::priority_queue<Rect> queue;
    std::vector<int> height(w, 0);
    std::vector<std::pair<int, int>> stack; // (start x, height)
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) height[x] = mask[y * w + x] ? height[x] + 1 : 0;
        stack.clear();
        for (int x = 0; x <= w; x++) {
            int cur = x < w ? height[x] : 0, start = x;
            while (!stack.empty() && stack.back().second > cur) {
                auto [sx, sh] = stack.back();
                stack.pop_back();
                start = sx;
                int x1 = x - 1, y0 = y - sh + 1;
                bool growsDown = y + 1 < h &&
                    rowSum[(y + 1) * (w + 1) + x1 + 1] - rowSum[(y + 1) * (w + 1) + sx] == x1 - sx + 1;
                if (growsDown) continue; // not maximal
                int gain = sat[(y + 1) * (w + 1) + x1 + 1] - sat[y0 * (w + 1) + x1 + 1] -
                           sat[(y + 1) * (w + 1) + sx] + sat[y0 * (w + 1) + sx];
                if (gain >= minGain) queue.push({gain, sx, y0, x1, y});
            }
            if (cur > 0 && (stack.empty() || stack.back().second < cur)) stack.push_back({start, cur});
        }
    }

    while (!queue.empty()) {
        Rect r = queue.top();
        queue.pop();
        int gain = 0;
        for (int y = r.y0; y <= r.y1; y++)
            for (int x = r.x0; x <= r.x1; x++) gain += thick[y * w + x] && !covered[y * w + x];
        if (gain < minGain) continue;
        if (!queue.empty() && gain < queue.top().gain) { // stale: try again later
            r.gain = gain;
            queue.push(r);
            continue;
        }
        float rw = r.x1 - r.x0 + 1.f, rh = r.y1 - r.y0 + 1.f;
        out.push_back({r.x0 + rw / 2, r.y0 + rh / 2, rw, rh, 0});
        for (int y = r.y0; y <= r.y1; y++)
            for (int x = r.x0; x <= r.x1; x++) covered[y * w + x] = 1;
    }
}

/// Zhang-Suen thinning: reduces strokes to 1px centre lines.
Mask skeletonize(Mask m, int w, int h) {
    auto at = [&](int x, int y) -> int {
        return x >= 0 && y >= 0 && x < w && y < h && m[y * w + x];
    };
    std::vector<int> kill;
    for (bool changed = true; changed;) {
        changed = false;
        for (int step = 0; step < 2; step++) {
            kill.clear();
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    if (!m[y * w + x]) continue;
                    int p2 = at(x, y - 1), p3 = at(x + 1, y - 1), p4 = at(x + 1, y), p5 = at(x + 1, y + 1);
                    int p6 = at(x, y + 1), p7 = at(x - 1, y + 1), p8 = at(x - 1, y), p9 = at(x - 1, y - 1);
                    int b = p2 + p3 + p4 + p5 + p6 + p7 + p8 + p9;
                    if (b < 2 || b > 6) continue;
                    int a = (!p2 && p3) + (!p3 && p4) + (!p4 && p5) + (!p5 && p6) +
                            (!p6 && p7) + (!p7 && p8) + (!p8 && p9) + (!p9 && p2);
                    if (a != 1) continue;
                    if (step == 0 ? (p2 && p4 && p6) || (p4 && p6 && p8)
                                  : (p2 && p4 && p8) || (p2 && p6 && p8))
                        continue;
                    kill.push_back(y * w + x);
                }
            for (int i : kill) m[i] = 0;
            changed |= !kill.empty();
        }
    }
    return m;
}

/// Turns the skeleton's pixel graph into polylines (lists of pixel indices).
std::vector<std::vector<int>> tracePaths(Mask const& s, int w, int h) {
    auto has = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && s[y * w + x]; };
    auto link = [&](int i, int d) -> int {
        int x = i % w, y = i / w, nx = x + DX[d], ny = y + DY[d];
        if (!has(nx, ny)) return -1;
        // skip diagonals that an L-shaped path already connects (avoids tiny triangles)
        if ((d & 1) && (has(nx, y) || has(x, ny))) return -1;
        return ny * w + nx;
    };
    std::vector<uint8_t> used(s.size(), 0), degree(s.size(), 0);
    for (int i = 0; i < w * h; i++)
        if (s[i])
            for (int d = 0; d < 8; d++) degree[i] += link(i, d) >= 0;

    std::vector<std::vector<int>> paths;
    auto walk = [&](int start, int d) {
        std::vector<int> path{start};
        int cur = start;
        while (true) {
            int next = link(cur, d);
            used[cur] |= 1 << d;
            used[next] |= 1 << ((d + 4) % 8);
            path.push_back(next);
            cur = next;
            if (degree[cur] != 2) break;
            int nd = -1;
            for (int k = 0; k < 8 && nd < 0; k++)
                if (link(cur, k) >= 0 && !(used[cur] & (1 << k))) nd = k;
            if (nd < 0) break;
            d = nd;
        }
        paths.push_back(std::move(path));
    };
    for (int pass = 0; pass < 2; pass++) // first from ends/junctions, then pure loops
        for (int i = 0; i < w * h; i++) {
            if (!s[i] || (pass == 0 && degree[i] == 2)) continue;
            if (degree[i] == 0) paths.push_back({i});
            for (int d = 0; d < 8; d++)
                if (link(i, d) >= 0 && !(used[i] & (1 << d))) walk(i, d);
        }
    return paths;
}

struct Pt { float x, y; };
struct Seg { Pt a, b; float width; };

float length(Seg const& s) { return std::hypot(s.b.x - s.a.x, s.b.y - s.a.y); }

float distToSegment(Pt p, Pt a, Pt b) {
    float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    float t = l > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l, 0.f, 1.f) : 0;
    return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

/// Ramer-Douglas-Peucker: fewest segments that stay within `tol` of the path.
void simplify(std::vector<Pt> const& p, float tol, float width, std::vector<Seg>& out) {
    if (p.size() == 1) {
        out.push_back({p[0], p[0], width});
        return;
    }
    std::vector<std::pair<size_t, size_t>> todo{{0, p.size() - 1}};
    while (!todo.empty()) {
        auto [i, j] = todo.back();
        todo.pop_back();
        float worst = 0;
        size_t at = i;
        for (size_t k = i + 1; k < j; k++) {
            float d = distToSegment(p[k], p[i], p[j]);
            if (d > worst) worst = d, at = k;
        }
        if (worst > tol) todo.push_back({i, at}), todo.push_back({at, j});
        else out.push_back({p[i], p[j], width});
    }
}

/// Joins segments that continue each other in a straight line (split by junctions).
void mergeCollinear(std::vector<Seg>& segs) {
    std::stable_sort(segs.begin(), segs.end(),
                     [](Seg const& a, Seg const& b) { return length(a) > length(b); });
    for (size_t i = 0; i < segs.size(); i++) {
        for (bool grew = true; grew;) {
            grew = false;
            float len = length(segs[i]);
            if (len < 2) break;
            float ux = (segs[i].b.x - segs[i].a.x) / len, uy = (segs[i].b.y - segs[i].a.y) / len;
            Pt o = segs[i].a;
            for (size_t j = i + 1; j < segs.size(); j++) {
                Seg const& t = segs[j];
                if (std::abs(t.width - segs[i].width) > 1) continue;
                auto off = [&](Pt p) { return std::abs((p.x - o.x) * uy - (p.y - o.y) * ux); };
                if (off(t.a) > 0.75f || off(t.b) > 0.75f) continue;
                float t0 = (t.a.x - o.x) * ux + (t.a.y - o.y) * uy;
                float t1 = (t.b.x - o.x) * ux + (t.b.y - o.y) * uy;
                if (t0 > t1) std::swap(t0, t1);
                if (std::max(0.f, t0) - std::min(len, t1) > 1.5f) continue;
                float lo = std::min(0.f, t0), hi = std::max(len, t1);
                segs[i].a = {o.x + ux * lo, o.y + uy * lo};
                segs[i].b = {o.x + ux * hi, o.y + uy * hi};
                segs.erase(segs.begin() + j);
                grew = true;
                break;
            }
        }
    }
}

/// Thinning rounds corners off; push nearly-touching ends out to the true corner.
void sharpenCorners(std::vector<Seg>& segs) {
    for (size_t i = 0; i < segs.size(); i++)
        for (size_t j = i + 1; j < segs.size(); j++) {
            Seg &s = segs[i], &t = segs[j];
            float ls = length(s), lt = length(t);
            if (ls < 4 || lt < 4) continue;
            float ux = s.b.x - s.a.x, uy = s.b.y - s.a.y, vx = t.b.x - t.a.x, vy = t.b.y - t.a.y;
            float cross = ux * vy - uy * vx;
            if (std::abs(cross) < 0.7f * ls * lt) continue; // under ~45 degrees
            float k = ((t.a.x - s.a.x) * vy - (t.a.y - s.a.y) * vx) / cross;
            Pt hit{s.a.x + k * ux, s.a.y + k * uy};
            auto atCorner = [&](Pt p) { return std::hypot(p.x - hit.x, p.y - hit.y) < 2.5f; };
            Pt* p = atCorner(s.a) ? &s.a : atCorner(s.b) ? &s.b : nullptr;
            Pt* q = atCorner(t.a) ? &t.a : atCorner(t.b) ? &t.b : nullptr;
            if (p && q) *p = *q = hit;
        }
}

/// Vectorises `mask`, ignoring whatever `covered` says is already drawn.
std::vector<Shape> vectorize(Mask const& mask, Mask covered, int w, int h, Settings const& cfg,
                             int minNew, float maxStroke) {
    std::vector<Shape> out;
    int n = w * h;

    // 1. solid areas
    Mask thick = morph(morph(mask, w, h, FILL_RADIUS, true), w, h, FILL_RADIUS, false);
    Mask boxTarget = thick;
    for (int i = 0; i < n; i++) boxTarget[i] = thick[i] && !covered[i];
    coverBoxes(mask, boxTarget, covered, w, h, cfg.circles, out);
    coverRects(mask, thick, covered, w, h, 4, out);

    // 2. distance to background (chamfer 3-4), used for stroke widths
    std::vector<int> dist(n, 0);
    for (int i = 0; i < n; i++) dist[i] = mask[i] ? 1 << 20 : 0;
    auto relax = [&](int x, int y, int dir) {
        int& d = dist[y * w + x];
        auto get = [&](int i, int j) { return i < 0 || j < 0 || i >= w || j >= h ? 0 : dist[j * w + i]; };
        d = std::min({d, get(x - dir, y) + 3, get(x, y - dir) + 3,
                      get(x - dir, y - dir) + 4, get(x + dir, y - dir) + 4});
    };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) relax(x, y, 1);
    for (int y = h - 1; y >= 0; y--)
        for (int x = w - 1; x >= 0; x--) relax(x, y, -1);

    // 3. strokes: centre lines of everything the fills did not already draw
    auto paths = tracePaths(skeletonize(mask, w, h), w, h);
    std::vector<uint8_t> ends(n, 0); // how many paths meet at each end pixel
    for (auto const& path : paths) ends[path.front()]++, ends[path.back()]++;
    std::vector<Seg> segs;
    for (auto const& path : paths) {
        // short whiskers left over by thinning at corners and junctions
        int a = ends[path.front()], b = ends[path.back()];
        if (path.size() <= 4 && ((a == 1 && b >= 3) || (b == 1 && a >= 3))) continue;
        size_t i = 0;
        while (i < path.size()) {
            if (covered[path[i]]) { i++; continue; }
            size_t j = i;
            while (j < path.size() && !covered[path[j]]) j++;
            size_t from = i > 0 ? i - 1 : i, to = j < path.size() ? j + 1 : j;
            std::vector<float> widths;
            for (size_t k = i; k < j; k++) widths.push_back(2 * dist[path[k]] / 3.f - 1);
            std::nth_element(widths.begin(), widths.begin() + widths.size() / 2, widths.end());
            float width = std::clamp(widths[widths.size() / 2], 1.f, maxStroke);
            std::vector<Pt> pts;
            for (size_t k = from; k < to; k++)
                pts.push_back({path[k] % w + 0.5f, path[k] / w + 0.5f});
            auto smooth = pts; // irons out the pixel staircase before fitting
            for (size_t k = 1; k + 1 < pts.size(); k++)
                smooth[k] = {(pts[k - 1].x + 2 * pts[k].x + pts[k + 1].x) / 4,
                             (pts[k - 1].y + 2 * pts[k].y + pts[k + 1].y) / 4};
            simplify(smooth, cfg.tolerance, width, segs);
            i = j;
        }
    }
    mergeCollinear(segs);
    sharpenCorners(segs);

    // 4. emit, longest first, skipping anything that would add (almost) nothing
    std::stable_sort(segs.begin(), segs.end(),
                     [](Seg const& a, Seg const& b) { return length(a) > length(b); });
    for (auto const& s : segs) {
        float len = length(s);
        Shape sh{(s.a.x + s.b.x) / 2, (s.a.y + s.b.y) / 2, len + s.width, s.width,
                 len > 0 ? std::atan2(s.b.y - s.a.y, s.b.x - s.a.x) * 180 / PI : 0};
        // a line pointing "backwards" is the same rectangle
        if (sh.angle > 90) sh.angle -= 180;
        if (sh.angle <= -90) sh.angle += 180;
        int fresh = 0;
        forEachPixel(sh, w, h, [&](int i) { fresh += mask[i] && !covered[i]; });
        if (fresh < minNew) continue;
        forEachPixel(sh, w, h, [&](int i) { covered[i] = 1; });
        sh.h *= cfg.lineWidth;
        out.push_back(sh);
    }
    return out;
}

// ---------------------------------------------------------------- colour fill

using Rgb = std::array<uint8_t, 3>;
constexpr int CLEAR = -1;   // transparent: never paint
constexpr int UNKNOWN = -2; // under a line: take the neighbouring colour

int distance2(Rgb a, Rgb b) {
    int r = a[0] - b[0], g = a[1] - b[1], bl = a[2] - b[2];
    return r * r + g * g + bl * bl;
}

/// The picture's main flat colours, most common first.
std::vector<Rgb> buildPalette(Image const& img, std::vector<int> const& sources, int maxColors,
                              bool keepClear) {
    struct Bin { double n = 0, r = 0, g = 0, b = 0; };
    std::vector<Bin> bins(32 * 32 * 32);
    size_t pixels = static_cast<size_t>(img.width) * img.height;
    size_t step = std::max<size_t>(1, pixels / 150000) | 1;
    double total = 0;
    for (int src : sources)
        for (size_t i = 0; i < pixels; i += step) {
            auto p = img.frame(src) + i * 4;
            if (keepClear && p[3] < 128) continue;
            float r = onWhite(p[0], p[3]), g = onWhite(p[1], p[3]), b = onWhite(p[2], p[3]);
            auto& bin = bins[(int(r) >> 3) << 10 | (int(g) >> 3) << 5 | (int(b) >> 3)];
            bin.n++, bin.r += r, bin.g += g, bin.b += b, total++;
        }
    std::vector<Bin> used;
    for (auto const& b : bins)
        if (b.n > 0) used.push_back(b);
    std::stable_sort(used.begin(), used.end(), [](Bin const& a, Bin const& b) { return a.n > b.n; });

    auto mean = [](Bin const& b) {
        return Rgb{uint8_t(std::lround(b.r / b.n)), uint8_t(std::lround(b.g / b.n)), uint8_t(std::lround(b.b / b.n))};
    };
    // Judge a colour by everything near it: shading spreads one colour over many bins.
    if (used.size() > 1500) used.resize(1500);
    std::vector<double> near32(used.size(), 0);
    for (size_t i = 0; i < used.size(); i++)
        for (auto const& o : used)
            if (distance2(mean(used[i]), mean(o)) <= 32 * 32) near32[i] += o.n;
    std::vector<Rgb> out;
    while (static_cast<int>(out.size()) < maxColors) {
        double bestScore = 0;
        Rgb pick{};
        for (size_t i = 0; i < used.size(); i++) {
            if (near32[i] < total * 0.005) continue;
            Rgb c = mean(used[i]);
            int apart = 20000; // cap, so rare but wild colours don't beat common ones
            for (auto o : out) apart = std::min(apart, distance2(c, o));
            if (apart >= 48 * 48 && near32[i] * apart > bestScore) bestScore = near32[i] * apart, pick = c;
        }
        if (bestScore == 0) break;
        out.push_back(pick);
    }
    // refine, ignoring far-off blends so that truly flat colours stay exact
    for (int pass = 0; pass < 3; pass++) {
        std::vector<Bin> sum(out.size());
        for (auto const& b : used) {
            Rgb c = mean(b);
            int best = -1, bestD = 24 * 24;
            for (size_t k = 0; k < out.size(); k++)
                if (distance2(c, out[k]) <= bestD) bestD = distance2(c, out[k]), best = int(k);
            if (best >= 0) sum[best].n += b.n, sum[best].r += b.r, sum[best].g += b.g, sum[best].b += b.b;
        }
        for (size_t k = 0; k < out.size(); k++)
            if (sum[k].n > 0) out[k] = mean(sum[k]);
    }
    return out;
}

/// Palette index of every cell. Line pixels inherit the colour next to them.
std::vector<int> labelFrame(Image const& img, int src, int w, int h, std::vector<Rgb> const& palette,
                            Mask const& lines, bool keepClear) {
    std::vector<int> label(w * h, UNKNOWN), votes(palette.size()), dim(palette.size());
    for (int y = 0; y < h; y++) {
        auto [y0, y1] = cell(y, img.height, h);
        for (int x = 0; x < w; x++) {
            auto [x0, x1] = cell(x, img.width, w);
            int sx = std::max(1, (x1 - x0) / 6), sy = std::max(1, (y1 - y0) / 6);
            std::fill(votes.begin(), votes.end(), 0);
            std::fill(dim.begin(), dim.end(), 0);
            int samples = 0, clear = 0, bright = 0;
            float sum[3] = {};
            for (int j = y0; j < y1; j += sy)
                for (int i = x0; i < x1; i += sx) {
                    auto p = img.frame(src) + (static_cast<size_t>(j) * img.width + i) * 4;
                    samples++;
                    if (keepClear && p[3] < 128) { clear++; continue; }
                    float r = onWhite(p[0], p[3]), g = onWhite(p[1], p[3]), b = onWhite(p[2], p[3]);
                    Rgb c{uint8_t(r), uint8_t(g), uint8_t(b)};
                    sum[0] += r, sum[1] += g, sum[2] += b;
                    int best = -1, bestD = 90 * 90; // ignore odd blend colours
                    for (size_t k = 0; k < palette.size(); k++)
                        if (distance2(c, palette[k]) < bestD) bestD = distance2(c, palette[k]), best = int(k);
                    if (best < 0) continue;
                    if (luma(r, g, b) < 60) dim[best]++;
                    else votes[best]++, bright++;
                }
            if (clear * 2 > samples) { label[y * w + x] = CLEAR; continue; }
            if (lines[y * w + x]) continue;
            // dark pixels are usually outline, so they only win if nothing else is there
            auto const& tally = bright * 4 >= samples ? votes : dim;
            auto best = std::max_element(tally.begin(), tally.end());
            if (best != tally.end() && *best > 0) {
                label[y * w + x] = int(best - tally.begin());
            } else if (int seen = samples - clear; seen > 0) { // nothing close: nearest to the average
                Rgb c{uint8_t(sum[0] / seen), uint8_t(sum[1] / seen), uint8_t(sum[2] / seen)};
                auto nearest = std::min_element(palette.begin(), palette.end(), [&](Rgb p, Rgb q) {
                    return distance2(c, p) < distance2(c, q);
                });
                label[y * w + x] = int(nearest - palette.begin());
            }
        }
    }
    return label;
}

/// 4-connected runs of one colour.
std::vector<std::vector<int>> regions(std::vector<int> const& label, int w, int h) {
    std::vector<std::vector<int>> result;
    Mask seen(label.size(), 0);
    for (int s = 0; s < w * h; s++) {
        if (seen[s] || label[s] < 0) continue;
        std::vector<int> comp{s};
        seen[s] = 1;
        for (size_t k = 0; k < comp.size(); k++) {
            int i = comp[k];
            for (int d = 0; d < 8; d += 2) {
                int x = i % w + DX[d], y = i / w + DY[d];
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                int j = y * w + x;
                if (!seen[j] && label[j] == label[s]) seen[j] = 1, comp.push_back(j);
            }
        }
        result.push_back(std::move(comp));
    }
    return result;
}

/// Drops specks, then grows the remaining colours into the gaps.
void tidyLabels(std::vector<int>& label, int w, int h) {
    int minRegion = std::max(6, w * h / 2000);
    for (auto const& r : regions(label, w, h))
        if (static_cast<int>(r.size()) < minRegion)
            for (int i : r) label[i] = UNKNOWN;
    std::vector<int> queue;
    for (int i = 0; i < w * h; i++)
        if (label[i] >= 0) queue.push_back(i);
    for (size_t k = 0; k < queue.size(); k++) {
        int i = queue[k];
        for (int d = 0; d < 8; d += 2) {
            int x = i % w + DX[d], y = i / w + DY[d];
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            int j = y * w + x;
            if (label[j] == UNKNOWN) label[j] = label[i], queue.push_back(j);
        }
    }
}

/// What the player currently sees, and how high the top object is in each cell.
struct Canvas {
    std::vector<int> color, depth;
};

/// Painter's algorithm: big areas go down first and may run underneath anything
/// drawn later (smaller areas and lines), so they need very few rectangles.
void paintFills(std::vector<int> const& label, Mask const& lines, Canvas& canvas, int w, int h,
                std::vector<Shape>& out) {
    struct Region { std::vector<int> cells; int x0, y0, x1, y1; };
    std::vector<Region> list;
    for (auto& cells : regions(label, w, h)) {
        Region r{std::move(cells), w, h, 0, 0};
        for (int i : r.cells) {
            r.x0 = std::min(r.x0, i % w), r.x1 = std::max(r.x1, i % w);
            r.y0 = std::min(r.y0, i / w), r.y1 = std::max(r.y1, i / w);
        }
        list.push_back(std::move(r));
    }
    auto box = [](Region const& r) { return (r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1); };
    std::stable_sort(list.begin(), list.end(),
                     [&](Region const& a, Region const& b) { return box(a) > box(b); });
    std::vector<int> rank(w * h, -1);
    for (size_t n = 0; n < list.size(); n++)
        for (int i : list[n].cells) rank[i] = static_cast<int>(n);

    for (size_t n = 0; n < list.size(); n++) {
        auto const& r = list[n];
        int colour = label[r.cells[0]];
        int bw = r.x1 - r.x0 + 1, bh = r.y1 - r.y0 + 1;
        Mask allowed(bw * bh, 0), target(bw * bh, 0), covered(bw * bh, 0);
        int wanted = 0;
        for (int i : r.cells)
            if (!lines[i] && canvas.color[i] != colour)
                target[(i / w - r.y0) * bw + i % w - r.x0] = 1, wanted++;
        if (wanted < 2) continue;
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++) {
                int i = (y + r.y0) * w + x + r.x0;
                allowed[y * bw + x] = lines[i] || canvas.color[i] == colour || rank[i] >= static_cast<int>(n);
            }
        std::vector<Shape> rects;
        coverRects(allowed, target, covered, bw, bh, 2, rects);
        for (auto s : rects) {
            s.cx += r.x0, s.cy += r.y0;
            s.color = colour;
            int depth = 1; // must stack above every different colour it overlaps
            forEachPixel(s, w, h, [&](int i) {
                depth = std::max(depth, canvas.depth[i] + (canvas.depth[i] && canvas.color[i] != colour));
            });
            s.order = depth;
            forEachPixel(s, w, h, [&](int i) { canvas.color[i] = colour, canvas.depth[i] = depth; });
            out.push_back(s);
        }
    }
}

void addFills(Image const& img, Settings const& cfg, Result& res, std::vector<int> const& sources,
              std::vector<int> const& weights, std::vector<Mask> const& ink) {
    int w = res.width, h = res.height, n = w * h;
    bool keepClear = !cfg.background;
    auto palette = buildPalette(img, sources, std::clamp(cfg.maxColors, 1, 32), keepClear);
    if (palette.empty()) return;

    auto raster = [&](std::vector<Shape> const& shapes, Mask mask) {
        for (auto const& s : shapes) forEachPixel(s, w, h, [&](int i) { mask[i] = 1; });
        return mask;
    };
    bool animated = !res.frames.empty();
    Mask fixedLines = raster(res.statics, Mask(n, 0));
    std::vector<Mask> lines;
    std::vector<std::vector<int>> labels;
    for (size_t f = 0; f < sources.size(); f++) {
        lines.push_back(animated ? raster(res.frames[f], fixedLines) : fixedLines);
        Mask hidden = lines[f]; // cells whose colour comes from their neighbours
        for (int i = 0; i < n; i++) hidden[i] |= ink[f][i];
        labels.push_back(labelFrame(img, sources[f], w, h, palette, hidden, keepClear));
        tidyLabels(labels[f], w, h);
    }

    // background image = the colour each cell shows for most of the loop
    std::vector<int> base(n, CLEAR), count(palette.size()), total(palette.size());
    for (int i = 0; i < n; i++) {
        std::fill(count.begin(), count.end(), 0);
        bool clear = false;
        for (size_t f = 0; f < labels.size(); f++) {
            if (labels[f][i] < 0) clear = true;
            else count[labels[f][i]] += weights[f], total[labels[f][i]] += weights[f];
        }
        if (!clear) base[i] = int(std::max_element(count.begin(), count.end()) - count.begin());
    }
    if (cfg.background) res.card = int(std::max_element(total.begin(), total.end()) - total.begin());

    Canvas canvas{std::vector<int>(n, res.card), std::vector<int>(n, 0)};
    std::vector<Shape> fills;
    paintFills(base, fixedLines, canvas, w, h, fills);
    res.statics.insert(res.statics.begin(), fills.begin(), fills.end());
    for (size_t f = 0; animated && f < labels.size(); f++) {
        Canvas copy = canvas;
        paintFills(labels[f], lines[f], copy, w, h, res.frames[f]);
    }

    // keep only the colours that ended up on screen
    std::vector<int> remap(palette.size(), -1);
    auto use = [&](int& colour) {
        if (colour < 0) return;
        if (remap[colour] < 0) remap[colour] = int(res.palette.size()), res.palette.push_back(palette[colour]);
        colour = remap[colour];
    };
    use(res.card);
    for (auto& s : res.statics) use(s.color);
    for (auto& f : res.frames)
        for (auto& s : f) use(s.color);
}

// ---------------------------------------------------------------- animation

Result convertAt(Image const& img, Settings const& cfg, int resolution, bool ink) {
    Result res;
    float scale = std::min(1.f, static_cast<float>(resolution) / std::max(img.width, img.height));
    int w = std::max(1, static_cast<int>(std::lround(img.width * scale)));
    int h = std::max(1, static_cast<int>(std::lround(img.height * scale)));
    res.width = w, res.height = h, res.inkMode = ink, res.background = cfg.background;

    // Which source frame is on screen at each (low frame rate) tick?
    std::vector<int> ticks{0};
    if (img.frameCount() > 1) {
        std::vector<double> end;
        double total = 0;
        for (int d : img.delaysMs) end.push_back(total += d < 20 ? 100 : d); // browser rule
        double tick = 1000.0 / std::max(1, cfg.fps);
        int count = std::max(2, static_cast<int>(std::lround(total / tick)));
        count = std::min(count, std::max(2, cfg.maxFrames));
        tick = total / count;
        res.tickSeconds = static_cast<float>(tick / 1000);
        ticks.clear();
        for (int k = 0; k < count; k++) {
            auto it = std::upper_bound(end.begin(), end.end(), (k + 0.5) * tick);
            ticks.push_back(std::min<int>(it - end.begin(), img.frameCount() - 1));
        }
    }

    InkModel model = ink ? inkModel(img.frame(0), img.width, img.height) : InkModel{};
    std::vector<Mask> unique;
    std::vector<int> idOfSource(img.frameCount(), -1), sources, weights;
    for (int src : ticks) {
        if (idOfSource[src] < 0) {
            Mask m = ink ? inkMask(img.frame(src), img.width, img.height, w, h, model)
                         : outlineMask(img.frame(src), img.width, img.height, w, h, cfg.sensitivity,
                                       cfg.colorFill ? std::min(cfg.fill, 0.3f) : cfg.fill);
            removeSmall(m, w, h, ink ? 3 : 7);
            int limit = std::max(2, w * h / 8000); // treat dithering noise as identical
            for (size_t u = 0; u < unique.size() && idOfSource[src] < 0; u++) {
                int diff = 0;
                for (int i = 0; i < w * h; i++) diff += unique[u][i] != m[i];
                if (diff <= limit) idOfSource[src] = static_cast<int>(u);
            }
            if (idOfSource[src] < 0) {
                idOfSource[src] = static_cast<int>(unique.size());
                unique.push_back(std::move(m));
                sources.push_back(src);
                weights.push_back(0);
            }
        }
        int id = idOfSource[src];
        weights[id]++;
        if (!res.steps.empty() && res.steps.back().frame == id) res.steps.back().ticks++;
        else res.steps.push_back({id, 1});
    }

    Mask none(w * h, 0);
    // edge detection smears lines a little, so keep detected outlines slim
    float stroke = ink ? 2.f * FILL_RADIUS + 2 : 2.f;
    if (unique.size() == 1) {
        res.steps.clear();
        res.statics = vectorize(unique[0], none, w, h, cfg, 2, stroke);
        if (cfg.colorFill) addFills(img, cfg, res, sources, weights, unique);
        return res;
    }

    // Anything present in every frame is drawn once and never moved.
    Mask shared = unique[0];
    for (auto const& m : unique)
        for (int i = 0; i < w * h; i++) shared[i] &= m[i];
    removeSmall(shared, w, h, 6);
    res.statics = vectorize(shared, none, w, h, cfg, 2, stroke);
    Mask drawn = none;
    for (auto const& s : res.statics) forEachPixel(s, w, h, [&](int i) { drawn[i] = 1; });
    for (auto const& m : unique) res.frames.push_back(vectorize(m, drawn, w, h, cfg, 3, stroke));
    if (cfg.colorFill) addFills(img, cfg, res, sources, weights, unique);
    return res;
}

} // namespace

size_t Result::objectCount() const {
    size_t total = statics.size() + (background ? 1 : 0);
    for (auto const& f : frames) total += f.size();
    if (animated()) {
        total += 1; // starter
        for (size_t k = 0; k < steps.size(); k++) {
            int cur = steps[k].frame, prev = steps[(k + steps.size() - 1) % steps.size()].frame;
            total += 1;
            if (cur != prev) total += !frames[cur].empty() + !frames[prev].empty();
        }
    }
    return total;
}

int Result::groupsNeeded() const {
    return animated() ? static_cast<int>(frames.size() + steps.size()) : 0;
}

Result convert(Image const& image, Settings const& settings) {
    bool ink = settings.mode == Mode::Ink ||
               (settings.mode == Mode::Auto && looksLikeInk(image.frame(0), image.width * image.height));
    int resolution = std::clamp(settings.resolution, 32, 400);
    while (true) {
        Result r = convertAt(image, settings, resolution, ink);
        bool fits = r.objectCount() <= static_cast<size_t>(settings.maxObjects);
        if (fits || resolution <= 48) return r;
        resolution = std::max(48, resolution * 85 / 100);
    }
}

// ---------------------------------------------------------------- level string

namespace {

/// Locale-independent fixed-point formatting.
std::string num(float v) {
    long long m = std::llround(static_cast<double>(v) * 1000);
    std::string s = m < 0 ? "-" : "";
    m = std::llabs(m);
    s += std::to_string(m / 1000);
    if (m % 1000) {
        std::string frac = std::to_string(1000 + m % 1000).substr(1);
        while (frac.back() == '0') frac.pop_back();
        s += "." + frac;
    }
    return s;
}

} // namespace

std::string makeLevelString(Result const& r, Placement const& p) {
    std::string out;
    // Object 211: 30x30 solid colour square. Object 1764: 8x8 solid ball.
    // Z layer matters: GD can't order different sprites (squares vs balls) by
    // Z order alone, so card (B3), colour fills (B2) and lines (B1) each get one.
    auto solid = [&](bool round, float x, float y, float sw, float sh, float angle, int color,
                     int layer, int order, int group) {
        float base = round ? 8.f : 30.f;
        out += std::string(round ? "1,1764" : "1,211") + ",2," + num(x) + ",3," + num(y);
        if (angle != 0) out += ",6," + num(angle);
        out += ",21," + std::to_string(color) + ",24," + std::to_string(layer) + ",25," + std::to_string(order);
        if (group) out += ",57," + std::to_string(group);
        out += ",64,1,67,1,121,1,128," + num(sw / base) + ",129," + num(sh / base) + ";";
    };
    auto draw = [&](Shape const& s, float shiftX, float shiftY, int group) {
        bool fill = s.color >= 0;
        solid(s.round, p.left + s.cx * p.unit + shiftX, p.top - s.cy * p.unit + shiftY, s.w * p.unit,
              s.h * p.unit, s.angle, fill ? p.channels[s.color] : p.lineColor, fill ? 1 : 3,
              fill ? s.order : 2, group);
    };

    if (r.background) {
        float bw = (r.width + 4) * p.unit, bh = (r.height + 4) * p.unit;
        solid(false, p.left + r.width * p.unit / 2, p.top - r.height * p.unit / 2, bw, bh, 0,
              r.card >= 0 ? p.channels[r.card] : p.backColor, -1, 1, 0);
    }
    for (auto const& s : r.statics) draw(s, 0, 0, 0);

    bool animated = r.animated();
    if (!animated) return out;
    auto frameGroup = [&](int f) { return p.groups[f]; };
    auto stepGroup = [&](size_t k) { return p.groups[r.frames.size() + k]; };

    // Where each frame waits while off screen, relative to the display spot.
    // Whole blocks only, so moving back and forth never accumulates rounding.
    auto blocks = [](float units) { return std::ceil(units / 30) * 30; };
    float pitchX = blocks((r.width + 4) * p.unit) + 60, pitchY = blocks((r.height + 4) * p.unit) + 60;
    float lift = std::max(p.parkOffset, pitchY + 300);
    std::vector<std::pair<float, float>> waits(r.frames.size(), {0.f, lift});
    int first = r.steps[0].frame;
    if (p.spread) {
        // Animation order, left to right then top to bottom. The frame on screen
        // at the start takes the last slot, so the gap is at the end.
        std::vector<size_t> order;
        for (size_t k = 1; k <= r.frames.size(); k++) {
            size_t f = (first + k) % r.frames.size();
            if (!r.frames[f].empty()) order.push_back(f);
        }
        size_t columns = 5, rows = (order.size() + columns - 1) / columns;
        for (size_t slot = 0; slot < order.size(); slot++)
            waits[order[slot]] = {(slot % columns) * pitchX, lift + (rows - 1 - slot / columns) * pitchY};
    }

    for (size_t f = 0; f < r.frames.size(); f++) {
        bool shown = static_cast<int>(f) == first;
        for (auto const& s : r.frames[f])
            draw(s, shown ? 0 : waits[f].first, shown ? 0 : waits[f].second, frameGroup(static_cast<int>(f)));
    }

    // Loop: each step's spawn-triggered group swaps frames, then spawns the next step.
    auto move = [&](float x, float y, int target, float dx, float dy, int own) {
        out += "1,901,2," + num(x) + ",3," + num(y) + ",10,0,28," + num(dx) + ",29," + num(dy) +
               ",36,1,51," + std::to_string(target) + ",57," + std::to_string(own) + ",62,1,87,1,393,1;";
    };
    auto spawn = [&](float x, float y, int target, float delay, int own) {
        out += "1,1268,2," + num(x) + ",3," + num(y) + ",36,1,51," + std::to_string(target) +
               ",63," + num(delay);
        if (own) out += ",57," + std::to_string(own) + ",62,1,87,1";
        out += ";";
    };
    size_t count = r.steps.size();
    spawn(15, p.top + 45, stepGroup(1 % count), r.steps[0].ticks * r.tickSeconds, 0);
    for (size_t k = 0; k < count; k++) {
        float x = p.left + 15 + k * 30.f, y = p.top + 45;
        int cur = r.steps[k].frame, prev = r.steps[(k + count - 1) % count].frame;
        if (cur != prev) {
            if (!r.frames[cur].empty())
                move(x, y + 90, frameGroup(cur), -waits[cur].first, -waits[cur].second, stepGroup(k));
            if (!r.frames[prev].empty())
                move(x, y + 60, frameGroup(prev), waits[prev].first, waits[prev].second, stepGroup(k));
        }
        spawn(x, y + 30, stepGroup((k + 1) % count), r.steps[k].ticks * r.tickSeconds, stepGroup(k));
    }
    return out;
}

} // namespace lineart
