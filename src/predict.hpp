#pragma once
#include "entropy.hpp"
namespace ap {
constexpr int AW = 3520, AH = 2344, STRIDE = AW + 8, PAD = 3 * STRIDE + 4;
constexpr int CT = 4 * 8 * 4, NF = 20, GAIN = 2048;
constexpr unsigned ECTX = 4 * 5 * 32;
using Cell = int16_t;
struct Buffer {
    std::vector<Cell> data;
    explicit Buffer(int value = 0) : data(STRIDE * (AH + 6), Cell(value)) {}
    Cell *row(int y) { return data.data() + PAD + y * STRIDE; }
    const Cell *row(int y) const { return data.data() + PAD + y * STRIDE; }
};
inline void check_pad(const Frame &f) {
    for (int y = 0; y < H; y++) {
        auto a = f.at(y < AH ? AW : 0, y);
        const auto end = f.at(W, y);
        while (a < end)
            need(*a++ == 0, "nonzero border: refusing to discard data");
    }
}
struct Plane {
    Buffer p{512}, g{512}, dir, err;
    void init(int ch, const Frame &f, bool enc) {
        for (int y = 0; y < AH; y++) {
            auto q = p.row(y);
            auto z = g.row(y);
            auto d = dir.row(y);
            for (int x = 0; x < AW; x++) {
                auto s = f.at(x, y);
                if (enc)
                    q[x] = Cell(s[ch]);
                if (ch == 1)
                    continue;
                int l = x > 0 ? -4 : 0, r = x < AW - 1 ? 4 : 0;
                int u = y > 0 ? -W * 4 : 0, b = y < AH - 1 ? W * 4 : 0;
                int v1, v2;
                if (ch == 2) {
                    v1 = s[1] + s[1 + l + b];
                    v2 = s[1 + l] + s[1 + b];
                } else if (ch == 0) {
                    v1 = s[1] + s[1 + l];
                    v2 = s[2] + s[2 + u];
                } else {
                    v1 = s[2] + s[2 + r];
                    v2 = s[1] + s[1 + b];
                }
                z[x] = Cell((v1 + v2 + 2) >> 2);
                d[x] = Cell((v1 - v2) >> 1);
            }
        }
    }
    void commit(int ch, Frame &f) const {
        for (int y = 0; y < AH; y++) {
            auto q = p.row(y);
            for (int x = 0; x < AW; x++)
                f.at(x, y)[ch] = u16(q[x]);
        }
    }
};
inline int avg(int a, int b) {
    return (a + b + 1) >> 1;
}
inline unsigned lumclass(int a) {
    return (a > 640) + (a > 1200) + (a > 3584);
}
inline int med(int a, int b, int c) {
    return std::clamp(c, std::min(a, b), std::max(a, b));
}
struct Obs {
    std::array<int, NF> t;
    int center, activity;
    unsigned group, bright;
    inline Obs(const Cell *s, const Cell *g, const Cell *dir) {
        constexpr int U = -STRIDE;
        int l = s[-1], n = s[U], nw = s[U - 1], ne = s[U + 1], ll = s[-2], nn = s[2 * U];
        int nnw = s[2 * U - 1], nne = s[2 * U + 1], nww = s[U - 2], nee = s[U + 2];
        int gl = g[-1], gn = g[U], gnw = g[U - 1], gne = g[U + 1], vc = g[0];
        int h = std::abs(l - ll) + std::abs(n - nw) + std::abs(ne - n) + std::abs(vc - gl);
        int v = std::abs(n - nn) + std::abs(l - nw) + std::abs(ne - nne) + std::abs(vc - gn);
        int d = std::abs(n - l) + std::abs(ne - nn);
        int c = avg(l, n);
        center = c;
        bright = lumclass(c);
        activity = h + v + d;
        unsigned level = std::min(7u, unsigned(std::bit_width(unsigned(activity + 32)) - 6));
        int orient = (h * 5 < v * 3) ? 1 : (v * 5 < h * 3) ? 2 : (d * 7 < h + v) ? 3 : 0;
        group = (bright * 8 + level) * 4 + unsigned(orient);
        t = {l - n,
             nw - c,
             ne - c,
             ll - c,
             nn - c,
             nnw - c,
             nne - c,
             nww - c,
             nee - c,
             med(l, n, l + n - nw) - c,
             med(l, n, ne) - c,
             vc - gl,
             vc - gn,
             vc - gnw,
             vc - gne,
             dir[0],
             vc - avg(g[1], g[-1]),
             vc - avg(g[-U], g[U]),
             (c - 512) >> 3,
             64};
    }
};
using Model = std::array<Cell, NF>;
using Bank = std::array<Model, CT>;
struct Fit {
    // Normal equations are used only to choose coefficients; the stored predictor
    // and all decoding arithmetic use fixed-width integers.
    double a[NF][NF + 1]{};
    int count = 0;
    void add(const Obs &feat, int target) {
        std::array<double, NF + 1> vals;
        for (int j = 0; j < NF; j++)
            vals[j] = feat.t[j];
        vals[NF] = target - feat.center;
        double weight = 1.0 / (64.0 + feat.activity + std::abs(vals[NF]) * 1.2);
        for (int i = 0; i < NF; i++) {
            double w = weight * vals[i];
            for (int j = i; j <= NF; j++)
                a[i][j] += w * vals[j];
        }
        ++count;
    }
    Model solve() {
        Model result{};
        if (count < 32)
            return result;
        double reg = 0;
        for (int i = 0; i < NF - 2; i++)
            reg += a[i][i];
        reg = (reg / NF) * (0.002 + 2. / count) + count * .001;
        for (int i = 0; i < NF; i++) {
            for (int k = 0; k < i; k++)
                a[i][k] = a[k][i];
            a[i][i] += reg;
        }
        for (int i = 0; i < NF; i++) {
            double inv = 1. / a[i][i];
            for (int j = i + 1; j <= NF; j++)
                a[i][j] *= inv;
            for (int r = i + 1; r < NF; r++) {
                double m = a[r][i];
                for (int j = i + 1; j <= NF; j++)
                    a[r][j] -= m * a[i][j];
            }
        }
        for (int i = NF - 1; i >= 0; i--) {
            double v = a[i][NF];
            for (int j = i + 1; j < NF; j++)
                v -= a[i][j] * a[j][NF];
            a[i][NF] = v;
            need(std::isfinite(v), "singular fit");
            result[i] = Cell(std::lround(std::clamp(v, -5., 5.) * GAIN));
        }
        return result;
    }
};
inline Bank fit(const Plane &p) {
    std::vector<Fit> stats(CT);
    for (int y = 0; y < AH; y++) {
        auto q = p.p.row(y);
        auto g = p.g.row(y);
        auto d = p.dir.row(y);
        for (int x = (y * 3) % 5; x < AW; x += 5) {
            Obs o(q + x, g + x, d + x);
            stats[o.group].add(o, q[x]);
        }
    }
    Bank b{};
    for (int i = 0; i < CT; i++)
        b[i] = stats[i].solve();
    return b;
}
inline int estimate(const Obs &o, const Bank &b) {
    const auto &m = b[o.group];
    int64_t s = GAIN >> 1;
    for (int i = 0; i < NF; i++)
        s += int64_t(m[i]) * o.t[i];
    return int(std::clamp<int64_t>(o.center + (s >> 11), 0, 16383));
}
inline unsigned entropy_context(int ch, const Obs &f, const Cell *errors, int pred) {
    int act = 8 * errors[-1] + 8 * errors[-STRIDE] + 4 * errors[-STRIDE + 1] +
              4 * errors[-STRIDE - 1] + 3 * errors[-2] + 3 * errors[-2 * STRIDE] + errors[-3] +
              errors[-3 * STRIDE] +
              2 * (errors[-2 * STRIDE - 1] + errors[-2 * STRIDE + 1] + errors[-STRIDE - 2] +
                   errors[-STRIDE + 2]) +
              (f.activity >> 1);
    unsigned t = unsigned(act) + 24;
    int msb = std::bit_width(t) - 1;
    unsigned b = std::min(31u, 2 * unsigned(msb - 4) + ((t >> (msb - 1)) & 1));
    return (5 * ch + lumclass(pred) + (pred > 11000)) * 32 + b;
}
constexpr int ORDER[4] = {1, 2, 0, 3};
template <bool encoding, class Coder>
inline void traverse(Plane &p, int ch, const Bank &b, Coder &coder) {
    for (int y = 0; y < AH; y++) {
        auto s = p.p.row(y);
        auto g = p.g.row(y);
        auto dir = p.dir.row(y);
        auto e = p.err.row(y);
        for (int x = 0; x < AW; x++) {
            Obs o(s + x, g + x, dir + x);
            int prediction = estimate(o, b);
            unsigned ctx = entropy_context(ch, o, e + x, prediction);
            if constexpr (encoding) {
                coder.write(ctx, fold(s[x], prediction));
            } else {
                s[x] = Cell(unfold(int(coder.read(ctx)), prediction));
            }
            e[x] = Cell(std::abs(s[x] - prediction));
        }
    }
}
inline Bytes encode_pixels(const Frame &f) {
    check_pad(f);
    Bytes out, model;
    EntropyOut ans(ECTX);
    for (int ch : ORDER) {
        Plane x;
        x.init(ch, f, true);
        Bank b = fit(x);
        for (auto &m : b)
            for (Cell v : m)
                put16(model, u16(v));
        traverse<true>(x, ch, b, ans);
    }
    chunk(out, zpack(model));
    ans.finish(out);
    return out;
}
inline void decode_pixels(View stream, Frame &f) {
    Cursor s{stream};
    Bytes m = zunpack(unchunk(s), 4 * CT * NF * 2);
    Cursor coeff{m};
    EntropyIn ans(s, ECTX);
    for (int ch : ORDER) {
        Plane x;
        x.init(ch, f, false);
        Bank b{};
        for (auto &c : b)
            for (Cell &v : c)
                v = Cell(coeff.take16());
        traverse<false>(x, ch, b, ans);
        x.commit(ch, f);
    }
    coeff.done();
    ans.finish();
    s.done();
}
} // namespace ap
