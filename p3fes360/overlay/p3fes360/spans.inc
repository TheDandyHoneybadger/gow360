// The states the game draws nearly everything with, a run of pixels at a time instead of a pixel at a time. Part of
// gs_raster.cpp (prepare.py), after its class Raster; the results are the same bit for bit (tests/draws.cpp).
//
// Each step (depth, texture coordinates, colours, shading) goes over the whole run before the next one: on the Xenon a
// value that changes between the integer and the floating-point registers goes through memory, and reading it back at
// once stalls some 40 cycles. That order can only be seen where the frame, the depth and the texture share memory:
// rows_independent() says when they do not.
//
// Colours are worked on four at once, 16 bits each in a 64-bit register.

constexpr s32 kRun = 64;
constexpr u64 kLanes = 0x00FF00FF00FF00FFull;

P3FES_FORCEINLINE u64 spread(u32 c) noexcept { return (c | static_cast<u64>(c) << 24) & kLanes; }  // R B G A from bit 0 up
P3FES_FORCEINLINE u32 gather(u64 x) noexcept { return static_cast<u32>(x | x >> 24); }
// Lanes below 512, held at 255.
P3FES_FORCEINLINE u64 hold(u64 x) noexcept {
    const u64 over = x & 0x0100010001000100ull;
    return (x | (over - (over >> 8))) & kLanes;
}

enum class Blend { None, Mix, Add, Other };

struct Run {
    s32 n = 0;            // pixels to draw, at x[]
    s32 x[kRun];
    s32 u[kRun], v[kRun];
    u32 z[kRun];
    u32 colour[kRun];     // RGBA; [0] alone if one_colour
    u8 fog[kRun];
};

class Spans {
public:
    explicit Spans(Raster& r) : r_(r), ds_(r.ds_), t_(r.tex_) {
        const DrawState& ds = ds_;
        on_ = r.fb_.kind == 0 && (ds.fpsm == 0x00 || ds.fpsm == 0x01) && r.zb_.kind != 2 && !ds.pabe && ds.colclamp && ds.ztst != 0 &&
              ds.prim >= 3 && ds.prim <= 6;
        if (ds.tme && (ds.tex.tfx != 0 || (t_.static_psm != 0x13 && t_.static_psm != 0x14 && t_.static_psm != 0x00))) on_ = false;
        mask_ = ds.fbmsk | (r.fb24_ ? 0xFF000000u : 0u);
        depth_ = ds.ztst != 1;
        write_z_ = !ds.zmsk;
    }
    bool on() const noexcept { return on_; }

    void all(const GsVertex* v, u32 n) {
        if (!ds_.tme) return blended<0xFF, false>(v, n);
        switch (t_.static_psm) {
        case 0x13: return t_.linear ? blended<0x13, true>(v, n) : blended<0x13, false>(v, n);
        case 0x14: return t_.linear ? blended<0x14, true>(v, n) : blended<0x14, false>(v, n);
        default: return t_.linear ? blended<0x00, true>(v, n) : blended<0x00, false>(v, n);
        }
    }

private:
    template <u32 PSM, bool LINEAR>
    void blended(const GsVertex* v, u32 n) {
        if (!ds_.abe) return each_one<PSM, LINEAR, Blend::None>(v, n);
        const u32 equation = ds_.a | ds_.b << 2 | ds_.c << 4 | ds_.d << 6;
        if (equation == 0x44) return each_one<PSM, LINEAR, Blend::Mix>(v, n);
        if (equation == 0x48) return each_one<PSM, LINEAR, Blend::Add>(v, n);
        each_one<PSM, LINEAR, Blend::Other>(v, n);
    }
    template <u32 PSM, bool LINEAR, Blend B>
    void each_one(const GsVertex* v, u32 n) {
        for (u32 i = 0; i < n; ++i, v += 3) {
            if (ds_.prim == 6) sprite<PSM, LINEAR, B>(v[0], v[1]);
            else triangle<PSM, LINEAR, B>(v[0], v[1], v[2]);
        }
    }

    static u32 rgba_of(const GsVertex& v) noexcept { return v.r | static_cast<u32>(v.g) << 8 | static_cast<u32>(v.b) << 16 | static_cast<u32>(v.a) << 24; }
    // A coordinate in 1/16 texel for later: the conversion rounds towards zero, which is down from zero up.
    P3FES_FORCEINLINE static s32 texel16(float c, double scale) noexcept {
        const double x = static_cast<double>(c) * scale * 16.0;
        return x >= 0.0 ? static_cast<s32>(x) : floor_to_s32(x);
    }

    // Where a row of the frame, the depth or a texture begins; a pixel's address is `at`.
    struct Row {
        u32 base;
        const u16* tbl;
    };
    template <u32 PSM>
    P3FES_FORCEINLINE Row texture_row(s32 y) const noexcept {
        const u32 uy = static_cast<u32>(wrap(y, t_.wv)) & 2047u;
        if constexpr (PSM == 0x13) return {t_.base + (uy >> 6) * t_.bw * kPageBytes, t_.tbl + (uy & 63u) * 128u};
        else if constexpr (PSM == 0x14) return {t_.base + (uy >> 7) * t_.bw * kPageBytes, t_.tbl + (uy & 127u) * 128u};
        else return {t_.base + (uy >> 5) * t_.bw * kPageBytes, t_.tbl + (uy & 31u) * 64u};
    }
    template <u32 PSM>
    P3FES_FORCEINLINE u32 texel(const Row& row, u32 ux) const noexcept {
        if constexpr (PSM == 0x13) {
            return t_.pal[t_.vram[(row.base + (ux >> 7) * kPageBytes + row.tbl[ux & 127u]) & kVramMask]];
        } else if constexpr (PSM == 0x14) {
            const u32 n = ((row.base + (ux >> 7) * kPageBytes) * 2u + row.tbl[ux & 127u]) & (kVramBytes * 2u - 1u);
            return t_.pal[(t_.vram[n >> 1] >> ((n & 1u) * 4u)) & 0xFu];
        } else {
            return t_.mem->read_u32(row.base + (ux >> 6) * kPageBytes + row.tbl[ux & 63u]);
        }
    }

    // Shades and writes the run's pixels. ONE_ROW: they have the same v.
    template <u32 PSM, bool LINEAR, Blend B, bool ONE_ROW>
    void shade(const Run& run, s32 y, bool one_colour) {
        constexpr bool kTexture = PSM != 0xFF;
        GsMemory& mem = r_.mem_;
        const Plane fb = r_.fb_, zb = r_.zb_;
        const Row out{fb.base + (static_cast<u32>(y) >> 5) * fb.bw * kPageBytes, fb.tbl + (static_cast<u32>(y) & 31u) * 64u};
        const Wrap wu = t_.wu;
        const bool tcc = ds_.tex.tcc, fogged = ds_.fge, tested = ds_.ate, date = ds_.date, fba = ds_.fba;
        const u32 mask = mask_;
        const u64 fog_colour = spread(ds_.fogcol);
        u32 c = run.colour[0];
        // Every channel times 0x80 is the texture itself.
        const bool plain = kTexture && one_colour && c == 0x80808080u && tcc;
        Row r0{}, r1{};
        s32 fy = 0;
        const auto rows = [&](s32 v) {
            if constexpr (LINEAR) {
                r0 = texture_row<PSM>((v - 8) >> 4);
                r1 = texture_row<PSM>(((v - 8) >> 4) + 1);
                fy = (v - 8) & 15;
            } else {
                r0 = texture_row<PSM>(v >> 4);
            }
        };
        if constexpr (kTexture && ONE_ROW) rows(run.v[0]);
        u64 drawn = 0;
        for (s32 i = 0; i < run.n; ++i) {
            if (!one_colour) c = run.colour[i];
            u64 src;
            if constexpr (kTexture) {
                if constexpr (!ONE_ROW) rows(run.v[i]);
                u64 tex;
                if constexpr (LINEAR) {
                    const s32 uu = run.u[i] - 8;
                    const u32 fx = static_cast<u32>(uu & 15), y1 = static_cast<u32>(fy);
                    const u32 x0 = static_cast<u32>(wrap(uu >> 4, wu)) & 2047u, x1 = static_cast<u32>(wrap((uu >> 4) + 1, wu)) & 2047u;
                    tex = ((spread(texel<PSM>(r0, x0)) * ((16u - fx) * (16u - y1)) + spread(texel<PSM>(r0, x1)) * (fx * (16u - y1)) +
                            spread(texel<PSM>(r1, x0)) * ((16u - fx) * y1) + spread(texel<PSM>(r1, x1)) * (fx * y1)) >> 8) & kLanes;
                } else {
                    tex = spread(texel<PSM>(r0, static_cast<u32>(wrap(run.u[i] >> 4, wu)) & 2047u));
                }
                if (plain) {
                    src = tex;
                } else {
                    const u32 g = c & 0xFFu;
                    if ((c & 0xFFFFFFu) == g * 0x010101u) {
                        src = (tex & 0xFFFFFFFFFFFFull) * g;
                    } else {
                        src = (tex & 0xFFu) * g | (tex & 0xFF0000u) * ((c >> 16) & 0xFFu) | (tex & 0xFF00000000ull) * ((c >> 8) & 0xFFu);
                    }
                    src |= tcc ? (tex >> 48 << 48) * (c >> 24) : static_cast<u64>(c >> 24) << 55;
                    src = hold(src >> 7 & 0x01FF01FF01FF01FFull);
                }
            } else {
                src = spread(c);
            }
            const u32 a = static_cast<u32>(src >> 48);
            if (fogged) {
                const u32 f = run.fog[i];
                src = ((src & 0xFFFFFFFFFFFFull) * f + fog_colour * (255u - f)) >> 8 & kLanes;
            }

            u32 keep = mask;  // the bits of the frame that stay
            bool write_z = write_z_, write_fb = true;
            if (tested && !alpha_passes(a)) {
                if (ds_.afail == 0) continue;
                if (ds_.afail == 1) write_z = false;
                else if (ds_.afail == 2) write_fb = false;
                else write_z = false, keep |= 0xFF000000u;
            }
            const u32 x = static_cast<u32>(run.x[i]);
            const u32 at = out.base + (x >> 6) * kPageBytes + out.tbl[x & 63u];
            u32 old = 0;
            if (B != Blend::None || date || keep) old = mem.read_u32(at);
            if (date && ((r_.fb24_ ? 1u : old >> 31) != static_cast<u32>(ds_.datm))) continue;
            ++drawn;
            if (write_fb) {
                u64 rgb = src;
                if constexpr (B == Blend::Mix) {
                    const u64 dst = spread(old);
                    if (a <= 0x80) {
                        rgb = (src * a + dst * (0x80u - a)) >> 7 & kLanes;
                    } else {
                        // (Cs - Cd) * As / 128 + Cd by channel: outside 0..255 either way.
                        rgb = 0;
                        for (u32 sh = 0; sh < 48; sh += 16) {
                            const s32 cs = static_cast<s32>(src >> sh & 0xFFu), cd = static_cast<s32>(dst >> sh & 0xFFu);
                            rgb |= static_cast<u64>(static_cast<u32>(clamp255((((cs - cd) * static_cast<s32>(a)) >> 7) + cd))) << sh;
                        }
                    }
                } else if constexpr (B == Blend::Add) {
                    rgb = hold(hold((src & 0xFFFFFFFFFFFFull) * a >> 7 & 0x01FF01FF01FF01FFull) + (spread(old) & 0xFFFFFFFFFFFFull));
                } else if constexpr (B == Blend::Other) {
                    const u32 ad = r_.fb24_ ? 0x80u : old >> 24;
                    const s32 by = static_cast<s32>(ds_.c == 0 ? a : ds_.c == 1 ? ad : ds_.fix);
                    const u64 dst = spread(old), of[4] = {src, dst, 0, 0};
                    const u64 pa = of[ds_.a], pb = of[ds_.b], pd = of[ds_.d];
                    rgb = 0;
                    for (u32 sh = 0; sh < 48; sh += 16) {
                        const s32 d = static_cast<s32>(pa >> sh & 0xFFu) - static_cast<s32>(pb >> sh & 0xFFu);
                        rgb |= static_cast<u64>(static_cast<u32>(clamp255(((d * by) >> 7) + static_cast<s32>(pd >> sh & 0xFFu)))) << sh;
                    }
                }
                u32 value = (gather(rgb) & 0xFFFFFFu) | a << 24 | (fba ? 0x80000000u : 0u);
                if (keep) value = (value & ~keep) | (old & keep);
                mem.write_u32(at, value);
            }
            if (write_z) zb.write<false>(mem, x, static_cast<u32>(y), run.z[i]);
        }
        r_.pixels_ += drawn;
    }
    P3FES_FORCEINLINE bool alpha_passes(u32 a) const noexcept {
        switch (ds_.atst) {
        case 0: return false;
        case 1: return true;
        case 2: return a < ds_.aref;
        case 3: return a <= ds_.aref;
        case 4: return a == ds_.aref;
        case 5: return a >= ds_.aref;
        case 6: return a > ds_.aref;
        default: return a != ds_.aref;
        }
    }
    P3FES_FORCEINLINE bool deep_enough(u32 z, s32 x, s32 y) const noexcept {
        const u32 old = r_.zb_.read<false>(r_.mem_, static_cast<u32>(x), static_cast<u32>(y)) & r_.zmax_;
        return ds_.ztst == 2 ? z >= old : z > old;
    }

    template <u32 PSM, bool LINEAR, Blend B>
    void sprite(const GsVertex& v0, const GsVertex& v1) {
        s32 x0 = r_.wx(v0), x1 = r_.wx(v1), y0 = r_.wy(v0), y1 = r_.wy(v1);
        s32 px0 = 0, px1 = 0, py0 = 0, py1 = 0;
        const float q0 = u2f(v0.q), q1 = u2f(v1.q);
        const bool stq = PSM != 0xFF && !ds_.fst;
        // With one q a texel's column depends on x alone and its row on y alone.
        if (stq && !(q0 == q1)) {
            if constexpr (PSM != 0xFF) r_.sprite<StaticSampler<PSM, LINEAR>, false>(StaticSampler<PSM, LINEAR>{}, v0, v1);
            return;
        }
        const bool turn_x = x0 > x1, turn_y = y0 > y1;
        if (turn_x) std::swap(x0, x1);
        if (turn_y) std::swap(y0, y1);
        px0 = (x0 + 15) >> 4, px1 = ((x1 + 15) >> 4) - 1;
        py0 = (y0 + 15) >> 4, py1 = ((y1 + 15) >> 4) - 1;
        if (!r_.clip_box(px0, py0, px1, py1)) return;
        const double dx = x1 - x0, dy = y1 - y0;
        const float qq = q0 != 0.0f ? q0 : 1.0e-30f;
        if constexpr (PSM != 0xFF) {
            if (stq) {
                const float s0 = u2f(turn_x ? v1.s : v0.s), s1 = u2f(turn_x ? v0.s : v1.s);
                for (s32 x = px0; x <= px1; ++x)
                    column_[x] = texel16((s0 + (s1 - s0) * static_cast<float>(static_cast<double>(x * 16 - x0) / dx)) / qq, t_.scale_u);
            } else {
                const s32 u0 = static_cast<s32>(turn_x ? v1.u : v0.u), u1 = static_cast<s32>(turn_x ? v0.u : v1.u);
                IncDiv u;
                u.set_step(16 * static_cast<s64>(u1 - u0), x1 - x0);
                u.start(static_cast<s64>(px0 * 16 - x0) * (u1 - u0));
                for (s32 x = px0; x <= px1; ++x, u.next()) column_[x] = u0 + static_cast<s32>(u.q);
            }
        }
        Run run;
        const u32 z = std::min(v1.z, r_.zmax_);
        run.colour[0] = rgba_of(v1);
        std::fill(run.z, run.z + kRun, z);
        std::memset(run.fog, v1.f, kRun);
        for (s32 y = py0; y <= py1; ++y) {
            if (!r_.row_visible(y)) continue;
            if constexpr (PSM != 0xFF) {
                if (stq) {
                    const float t0 = u2f(turn_y ? v1.t : v0.t), t1 = u2f(turn_y ? v0.t : v1.t);
                    run.v[0] = texel16((t0 + (t1 - t0) * static_cast<float>(static_cast<double>(y * 16 - y0) / dy)) / qq, t_.scale_v);
                } else {
                    const s32 t0 = static_cast<s32>(turn_y ? v1.v : v0.v), t1 = static_cast<s32>(turn_y ? v0.v : v1.v);
                    run.v[0] = t0 + static_cast<s32>(floor_div(static_cast<s64>(y * 16 - y0) * (t1 - t0), y1 - y0));
                }
            }
            for (s32 x = px0; x <= px1;) {
                const s32 end = std::min(px1, x + kRun - 1);
                run.n = 0;
                for (; x <= end; ++x) {
                    if (depth_ && !deep_enough(z, x, y)) continue;
                    run.x[run.n] = x;
                    if constexpr (PSM != 0xFF) run.u[run.n] = column_[x];
                    ++run.n;
                }
                if (run.n) shade<PSM, LINEAR, B, true>(run, y, true);
            }
        }
    }

    template <u32 PSM, bool LINEAR, Blend B>
    void triangle(const GsVertex& a, const GsVertex& b, const GsVertex& last) {
        const GsVertex* p[3] = {&a, &b, &last};
        s32 X[3], Y[3];
        for (int i = 0; i < 3; ++i) X[i] = r_.wx(*p[i]), Y[i] = r_.wy(*p[i]);
        s64 area = static_cast<s64>(X[1] - X[0]) * (Y[2] - Y[0]) - static_cast<s64>(X[2] - X[0]) * (Y[1] - Y[0]);
        if (area == 0) return;
        if (area < 0) {
            std::swap(p[1], p[2]);
            std::swap(X[1], X[2]);
            std::swap(Y[1], Y[2]);
            area = -area;
        }
        s32 px0 = (std::min({X[0], X[1], X[2]}) + 15) >> 4, px1 = std::max({X[0], X[1], X[2]}) >> 4;
        s32 py0 = (std::min({Y[0], Y[1], Y[2]}) + 15) >> 4, py1 = std::max({Y[0], Y[1], Y[2]}) >> 4;
        if (!r_.clip_box(px0, py0, px1, py1)) return;
        // Edge i lies across from corner i: its value at (x, y), 0 on it and `area` at the corner, and its step per pixel.
        s64 step[3];
        bool owns[3];  // the top-left rule: the pixels right on it are this triangle's
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3, k = (i + 2) % 3;
            const s32 ex = X[k] - X[j], ey = Y[k] - Y[j];
            step[i] = -16 * static_cast<s64>(ey);
            owns[i] = ey < 0 || (ey == 0 && ex > 0);
        }
        const GsVertex &v0 = *p[0], &v1 = *p[1], &v2 = *p[2];
        const double inv = 1.0 / static_cast<double>(area);
        const u32 c0 = rgba_of(v0);
        const bool one_colour = !ds_.iip || (c0 == rgba_of(v1) && c0 == rgba_of(v2));
        const bool fogged = ds_.fge, need_z = depth_ || write_z_;
        const auto stepped = [&](IncDiv& d, s32 d1, s32 d2) { d.set_step(step[1] * d1 + step[2] * d2, area); };
        const s32 cd[4][2] = {{v1.r - v0.r, v2.r - v0.r}, {v1.g - v0.g, v2.g - v0.g}, {v1.b - v0.b, v2.b - v0.b}, {v1.a - v0.a, v2.a - v0.a}};
        IncDiv ic[4], ifog, iu, iv;
        if (!one_colour)
            for (int i = 0; i < 4; ++i) stepped(ic[i], cd[i][0], cd[i][1]);
        const s32 df1 = v1.f - v0.f, df2 = v2.f - v0.f;
        if (fogged) stepped(ifog, df1, df2);
        const s32 du1 = static_cast<s32>(v1.u - v0.u), du2 = static_cast<s32>(v2.u - v0.u), dv1 = static_cast<s32>(v1.v - v0.v), dv2 = static_cast<s32>(v2.v - v0.v);
        const bool fst = ds_.fst;
        if (PSM != 0xFF && fst) stepped(iu, du1, du2), stepped(iv, dv1, dv2);
        const double z0 = v0.z, dz1 = static_cast<double>(v1.z) - v0.z, dz2 = static_cast<double>(v2.z) - v0.z;
        const bool one_z = v0.z == v1.z && v0.z == v2.z;
        const float s0 = u2f(v0.s), t0 = u2f(v0.t), q0 = u2f(v0.q);
        const float ds1 = u2f(v1.s) - s0, ds2 = u2f(v2.s) - s0, dt1 = u2f(v1.t) - t0, dt2 = u2f(v2.t) - t0, dq1 = u2f(v1.q) - q0, dq2 = u2f(v2.q) - q0;
        const double step1 = static_cast<double>(step[1]), step2 = static_cast<double>(step[2]);
        const u32 zmax = r_.zmax_;
        const double ztop = static_cast<double>(zmax);
        Run run;
        run.colour[0] = ds_.iip ? c0 : rgba_of(last);
        if (one_z) std::fill(run.z, run.z + kRun, std::min(v0.z, zmax));

        for (s32 y = py0; y <= py1; ++y) {
            if (!r_.row_visible(y)) continue;
            s64 w[3], ka = 0, kb = px1 - px0;
            for (int i = 0; i < 3; ++i) {
                const int j = (i + 1) % 3, k = (i + 2) % 3;
                w[i] = static_cast<s64>(X[k] - X[j]) * (y * 16 - Y[j]) - static_cast<s64>(Y[k] - Y[j]) * (px0 * 16 - X[j]);
                span_limit(w[i], step[i], owns[i], ka, kb);
            }
            if (ka > kb) continue;
            const s64 w1 = w[1] + ka * step[1], w2 = w[2] + ka * step[2];
            // Whole numbers far below 2^53: adding in floating point is exact.
            double e1 = static_cast<double>(w1), e2 = static_cast<double>(w2);
            if (!one_colour)
                for (int i = 0; i < 4; ++i) ic[i].start(w1 * cd[i][0] + w2 * cd[i][1]);
            if (fogged) ifog.start(w1 * df1 + w2 * df2);
            if (PSM != 0xFF && fst) iu.start(w1 * du1 + w2 * du2), iv.start(w1 * dv1 + w2 * dv2);
            for (s32 x = px0 + static_cast<s32>(ka), stop = px0 + static_cast<s32>(kb); x <= stop; x += kRun) {
                const s32 n = std::min(kRun, stop - x + 1);
                if (need_z && !one_z) {
                    double f1 = e1, f2 = e2;
                    for (s32 i = 0; i < n; ++i, f1 += step1, f2 += step2) {
                        const double zz = z0 + (f1 * dz1 + f2 * dz2) * inv;
                        run.z[i] = zz <= 0.0 ? 0u : zz >= ztop ? zmax : static_cast<u32>(static_cast<s64>(zz));
                    }
                }
                if constexpr (PSM != 0xFF) {
                    if (fst) {
                        for (s32 i = 0; i < n; ++i, iu.next(), iv.next()) {
                            run.u[i] = static_cast<s32>(v0.u) + static_cast<s32>(iu.q);
                            run.v[i] = static_cast<s32>(v0.v) + static_cast<s32>(iv.q);
                        }
                    } else {
                        double f1 = e1, f2 = e2;
                        for (s32 i = 0; i < n; ++i, f1 += step1, f2 += step2) {
                            const float l1 = static_cast<float>(f1 * inv), l2 = static_cast<float>(f2 * inv);
                            float q = q0 + dq1 * l1 + dq2 * l2;
                            if (q == 0.0f) q = 1.0e-30f;
                            run.u[i] = texel16((s0 + ds1 * l1 + ds2 * l2) / q, t_.scale_u);
                            run.v[i] = texel16((t0 + dt1 * l1 + dt2 * l2) / q, t_.scale_v);
                        }
                    }
                }
                e1 += step1 * n;
                e2 += step2 * n;
                if (!one_colour) {
                    for (s32 i = 0; i < n; ++i) {
                        run.colour[i] = c0 + static_cast<u32>(ic[0].q) + (static_cast<u32>(ic[1].q) << 8) + (static_cast<u32>(ic[2].q) << 16) +
                                        (static_cast<u32>(ic[3].q) << 24);
                        for (IncDiv& d : ic) d.next();
                    }
                }
                if (fogged)
                    for (s32 i = 0; i < n; ++i, ifog.next()) run.fog[i] = static_cast<u8>(v0.f + static_cast<s32>(ifog.q));

                run.n = n;
                for (s32 i = 0; i < n; ++i) run.x[i] = x + i;
                if (depth_) {  // only the pixels in front go on
                    s32 k = 0;
                    for (s32 i = 0; i < n; ++i) {
                        if (!deep_enough(run.z[i], x + i, y)) continue;
                        run.x[k] = x + i;
                        run.z[k] = run.z[i];
                        run.u[k] = run.u[i];
                        run.v[k] = run.v[i];
                        if (!one_colour) run.colour[k] = run.colour[i];
                        run.fog[k] = run.fog[i];
                        ++k;
                    }
                    run.n = k;
                }
                if (run.n) shade<PSM, LINEAR, B, false>(run, y, one_colour);
            }
        }
    }

    Raster& r_;
    const DrawState& ds_;
    const TexCtx& t_;
    bool on_ = false, depth_ = false, write_z_ = false;
    u32 mask_ = 0;
    s32 column_[2048];
};
