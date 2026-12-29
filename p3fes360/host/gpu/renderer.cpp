#include "renderer.h"

#include "p3fes/gs/gs_output.h"
#include "p3fes360/compose.h"
#include "vec.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace p3fes360::gpu {

using namespace p3fes::gs;
using detail::DrawState;

namespace {

constexpr float kTexel = 255.0f / 128.0f, kEps = 1.0f / 1024;
constexpr const char* kOddNames[] = {"blend", "PABE", "part of a channel masked", "target read as another format", "below its target", "points or lines", "no room", "local copy or read"};

u32 float_bits(float f) {
    u32 u;
    std::memcpy(&u, &f, 4);
    return u;
}

bool half(u32 psm) { return (psm & 0xF) == 2 || (psm & 0xF) == 0xA; }
bool indexed(u32 psm) { return psm == 0x13 || psm == 0x14 || psm == 0x1B || psm == 0x24 || psm == 0x2C; }
bool eight_bit(u32 psm) { return psm == 0x13 || psm == 0x1B; }

// How a format lays its pixels out: the size of a page and of a 256-byte block in pixels.
struct Layout {
    u32 pw, ph, bw, bh;
};
Layout layout(u32 psm) {
    if (half(psm)) return {64, 64, 16, 8};
    if (psm == 0x13) return {128, 64, 16, 16};
    if (psm == 0x14) return {128, 128, 32, 16};
    return {64, 32, 8, 8};
}
u32 pages_across(const Layout& l, u32 bw) { return l.pw == 128 ? bw >> 1 : bw; }

// Offsets in a page of the pixels of row y: bytes, or half bytes for PSMT4.
const u16* row_offsets(u32 psm, u32 y) {
    const SwizzleTables& t = swizzle_tables();
    switch (psm) {
    case 0x13: return t.t8[y & 63].data();
    case 0x14: return t.t4[y & 127].data();
    case 0x02: return t.ct16[y & 63].data();
    case 0x0A: return t.ct16s[y & 63].data();
    case 0x32: return t.z16[y & 63].data();
    case 0x3A: return t.z16s[y & 63].data();
    case 0x30: case 0x31: return t.z32[y & 31].data();
    default: return t.ct32[y & 31].data();
    }
}

struct Hash {
    u64 h = 0x9E3779B97F4A7C15ull;
    void add(u64 v) {
        h = (h ^ v) * 0x9FB21C651E98DF25ull;
        h ^= h >> 29;
    }
    void add(const u8* p, u32 bytes) {
        for (u32 i = 0; i < bytes; i += 8) {
            u64 v;
            std::memcpy(&v, p + i, 8);
            add(v);
        }
    }
};

} // namespace

Renderer::Renderer(GsCore& core, Device& device, std::function<void(const std::string&)> log, bool beside, u32 texture_bytes, u32 scale)
    : core_(core), dev_(device), log_(std::move(log)), texture_limit_(texture_bytes),
      scale_(scale), band_(scale > 1 ? 128 : kDisplayH), display_tile_(kTiles - tiles_of(kDisplayW, band_)) {
    core_.set_draw_observer(this);
    core_.set_software_raster(beside);
    core_.leave_cluts(true);  // on_clut_load reads them itself, and fewer
}

Renderer::~Renderer() {
    core_.set_draw_observer(nullptr);
    core_.set_software_raster(true);
    core_.leave_cluts(false);
}

void Renderer::odd(Odd what, const DrawState& ds) {
    ++n_.odd[what];
    if (said_[what] >= 4 || !log_) return;  // a few of each kind, to know what the game wants
    ++said_[what];
    char line[256];
    std::snprintf(line, sizeof line, "%s: prim %u FBP %u FBW %u FPSM %X FBMSK %08X ZBP %u ZTST %u ABCD %u%u%u%u FIX %u ATE %u/%u/%u/%u TBP %u TBW %u TPSM %X %ux%u",
                  kOddNames[what], unsigned(ds.prim), unsigned(ds.fbp / 32), unsigned(ds.fbw), unsigned(ds.fpsm), unsigned(ds.fbmsk), unsigned(ds.zbp / 32), unsigned(ds.ztst),
                  unsigned(ds.a), unsigned(ds.b), unsigned(ds.c), unsigned(ds.d), unsigned(ds.fix), ds.ate, unsigned(ds.atst), unsigned(ds.aref), unsigned(ds.afail),
                  unsigned(ds.tex.level[0].tbp), unsigned(ds.tex.level[0].tbw), unsigned(ds.tex.psm), 1u << ds.tex.level[0].tw, 1u << ds.tex.level[0].th);
    log_(line);
}

// ---- the game's memory: palettes and textures ----------------------------------------------------------------------

void Renderer::on_clut_load(u64 tex0, u64 texclut) {
    recheck_ = true;
    if (clut_waits_) {
        if (clut_tex0_ == tex0 && clut_reg_ == texclut) return;
        // Eight-bit palettes replace all entries: one not read by a draw yet need not be loaded.
        const bool all = eight_bit(tex0 >> 20 & 0x3F) && ((tex0 >> 51 & 0xF) <= 1 || (clut_tex0_ >> 51 & 0xF) > 1);
        if (!all) settle_clut();
    }
    clut_waits_ = true;
    clut_tex0_ = tex0;
    clut_reg_ = texclut;
}

void Renderer::settle_clut() {
    if (!clut_waits_) return;
    clut_waits_ = false;
    const u32 psm = clut_tex0_ >> 20 & 0x3F, cbp = clut_tex0_ >> 37 & 0x3FFF, cpsm = clut_tex0_ >> 51 & 0xF, csa = clut_tex0_ >> 56 & 0x1F;
    const bool csm2 = (clut_tex0_ >> 55 & 1) != 0, eight = eight_bit(psm), full = cpsm <= 1;
    const u32 n = eight ? 256 : 16;
    Clut& c = cluts_[{cbp | u64{cpsm} << 16 | u64{csm2} << 20 | u64{eight} << 21, csm2 ? clut_reg_ : 0, 0, 0}];
    const u32 newest = std::max(page_[cbp / 32], page_[(cbp + 3) / 32 % 512]);
    if (!c.generation || c.generation < newest || csm2) {
        c.generation = uploads_;
        for (u32 i = 0; i < n; ++i) {
            u32 x = i & 7, y = i >> 3, bw = 1;
            if (csm2) {
                x = static_cast<u32>(clut_reg_ >> 6 & 0x3F) * 16 + i;
                y = clut_reg_ >> 12 & 0x3FF;
                bw = clut_reg_ & 0x3F;
            } else if (eight) {
                const u32 j = (i & ~0x18u) | (i & 8) << 1 | (i & 16) >> 1;
                x = j & 15;
                y = j >> 4;
            }
            const u32 v = core_.mem().read(cpsm, cbp, bw, x, y);
            c.entries[i] = static_cast<u16>(v);
            c.entries[i + 256] = full ? static_cast<u16>(v >> 16) : 0;
        }
        Hash h;
        h.add(reinterpret_cast<const u8*>(c.entries.data()), n * 2);
        h.add(reinterpret_cast<const u8*>(c.entries.data() + 256), n * 2);
        c.hash = h.h;
    }
    if (eight) {
        std::copy_n(c.entries.begin(), full ? 512 : 256, clut_.begin());
        last_csa_ = -2;
    } else {
        for (u32 i = 0; i < 16; ++i) {
            const u32 at = full ? (csa & 15) * 16 + i : (csa * 16 + i) & 511;
            clut_[at] = c.entries[i];
            if (full) clut_[at + 256] = c.entries[i + 256];
        }
        last_csa_ = static_cast<s32>(csa);
    }
    last_hash_ = c.hash;
}

u64 Renderer::clut_hash(const Texels& t) {
    settle_clut();
    if (!eight_bit(t.psm) && last_csa_ == static_cast<s32>(t.csa)) return last_hash_;
    if (eight_bit(t.psm) && last_csa_ == -2) return last_hash_;
    Hash h;
    if (eight_bit(t.psm)) h.add(reinterpret_cast<const u8*>(clut_.data()), 1024);
    else {
        h.add(reinterpret_cast<const u8*>(clut_.data() + (t.cpsm <= 1 ? t.csa & 15 : t.csa) * 16), 32);
        h.add(t.cpsm <= 1 ? reinterpret_cast<const u8*>(clut_.data() + 256 + (t.csa & 15) * 16) : reinterpret_cast<const u8*>(&h.h), t.cpsm <= 1 ? 32 : 8);
    }
    return h.h;
}

// What a target holds is known once its draws have gone: if any wait that may be on these pages, now.
void Renderer::settle_drawn(u32 first, u32 last) {
    if (!count_) return;
    const Target& t = *plan_.target;
    if (last >= t.base && first < t.base + t.bw * ((t.h() + t.page_rows() - 1) / t.page_rows())) flush();
}

void Renderer::on_transfer_span(u32 psm, u32 bp, u32 bw, u32 x, u32 y, u32 n) {
    settle_clut();  // the one before this upload
    recheck_ = true;
    ++uploads_;
    const Layout l = layout(psm);
    const u32 row = bp / 32 + y / l.ph * pages_across(l, bw);
    u32 first = row + x / l.pw, last = row + (x + n - 1) / l.pw;
    if (bp % 32) {
        // A palette goes to the last blocks of its picture's pages. The page after those can be a shadow's, which is not
        // to be lost for it: so block by block.
        const u16* const at = row_offsets(psm, y);
        u32 least = ~0u, most = 0;
        for (u32 i = x & ~(l.bw - 1); i < x + n; i += l.bw) {
            const u32 in = at[i & (l.pw - 1)], page = row + i / l.pw + (bp % 32 + (psm == 0x14 ? in >> 9 : in >> 8)) / 32;
            least = std::min(least, page), most = std::max(most, page);
        }
        first = least, last = most;
    }
    for (u32 p = first; p <= last; ++p) page_[p % 512] = uploads_;
    settle_drawn(first, last);
    for (Target& t : targets_) {
        if (!t.owned || last < t.base || first >= t.base + t.pages()) continue;
        const u32 from = bp / 32 - t.base;
        if (half(psm) != half(t.psm) || (half(psm) ? psm != t.psm : psm > 1) || bw != t.bw || bp % 32 || bp / 32 < t.base) {
            lose(t);
            continue;
        }
        const s32 dx = static_cast<s32>(from % bw * 64), dy = static_cast<s32>(from / bw * t.page_rows());
        const s32 x0 = static_cast<s32>(x) + dx, y0 = static_cast<s32>(y) + dy, x1 = x0 + static_cast<s32>(n), y1 = y0 + 1;
        if (t.x1 <= t.x0) t.x0 = x0, t.y0 = y0, t.x1 = x1, t.y1 = y1;
        else t.x0 = std::min(t.x0, x0), t.y0 = std::min(t.y0, y0), t.x1 = std::max(t.x1, x1), t.y1 = std::max(t.y1, y1);
    }
}

void Renderer::on_local_copy(u64, u64, u64) {
    settle_clut();
    recheck_ = true;
    odd(kLocal, ds_);
    page_.fill(++uploads_);
}

void Renderer::on_local_read(u64, u64, u64) { odd(kLocal, ds_); }

u32 Renderer::newest(const Texels& t) const {
    const Layout l = layout(t.psm);
    const u32 x0 = t.x.lo / l.pw, x1 = ((t.x.masked ? t.x.lo | t.x.mask : t.x.lo + t.x.n - 1)) / l.pw;
    const u32 y0 = t.y.lo / l.ph, y1 = ((t.y.masked ? t.y.lo | t.y.mask : t.y.lo + t.y.n - 1)) / l.ph;
    u32 g = 0;
    for (u32 y = y0; y <= y1; ++y)
        for (u32 x = x0; x <= x1 + (t.bp % 32 ? 1 : 0); ++x) g = std::max(g, page_[(t.bp / 32 + y * pages_across(l, t.bw) + x) % 512]);
    return g;
}

u64 Renderer::hash_content(const Texels& t) const {
    const Layout l = layout(t.psm);
    const u8* m = core_.mem().data();
    const u32 x0 = t.x.lo / l.bw, x1 = (t.x.masked ? t.x.lo | t.x.mask : t.x.lo + t.x.n - 1) / l.bw;
    const u32 y0 = t.y.lo / l.bh, y1 = (t.y.masked ? t.y.lo | t.y.mask : t.y.lo + t.y.n - 1) / l.bh;
    Hash h;
    for (u32 y = y0; y <= y1; ++y) {
        const u16* at = row_offsets(t.psm, y * l.bh);
        for (u32 x = x0; x <= x1; ++x) {
            const u32 px = x * l.bw, page = y * l.bh / l.ph * pages_across(l, t.bw) + px / l.pw;
            u32 in = at[px % l.pw];
            if (t.psm == 0x14) in >>= 1;
            h.add(m + ((t.bp * 256 + page * 8192 + (in & ~255u)) & kVramMask), 256);
        }
    }
    return h.h;
}

void Renderer::decode(const Texels& t, const Image& out) {
    const Layout l = layout(t.psm);
    const u8* m = core_.mem().data();
    const auto expand = [&t](u32 c) {
        const u32 a = c & 0x8000 ? t.ta1 : t.aem && !(c & 0x7FFF) ? 0 : t.ta0;
        return (c & 31) << 27 | (c >> 5 & 31) << 19 | (c >> 10 & 31) << 11 | a;
    };
    u32 palette[256];
    if (indexed(t.psm)) {
        const bool eight = eight_bit(t.psm);
        for (u32 i = 0; i < (eight ? 256u : 16u); ++i) {
            if (t.cpsm <= 1) {
                const u32 at = eight ? i : (t.csa & 15) * 16 + i;
                palette[i] = __builtin_bswap32(clut_[at] | u32{clut_[at + 256]} << 16);
            } else {
                palette[i] = expand(clut_[eight ? i : (t.csa * 16 + i) & 511]);
            }
        }
    }
    u16 column[1024];
    for (u32 i = 0; i < t.x.n; ++i) column[i] = static_cast<u16>(t.x.masked ? (i & t.x.mask) | t.x.lo : t.x.lo + i);
    for (u32 y = 0; y < t.y.n; ++y) {
        const u32 from = t.y.masked ? (y & t.y.mask) | t.y.lo : t.y.lo + y;
        const u16* at = row_offsets(t.psm, from);
        const u32 base = t.bp * 256 + from / l.ph * pages_across(l, t.bw) * 8192;
        volatile u32* to = out.texels + std::size_t{y} * out.pitch;
        const auto each = [&](auto&& texel) {
            for (u32 i = 0; i < t.x.n; ++i) {
                const u32 x = column[i];
                to[i] = texel(base + x / l.pw * 8192, at[x % l.pw]);
            }
        };
        const auto word = [m](u32 a) {  // little-endian
            const u8* p = m + (a & kVramMask);
            return p[0] | u32{p[1]} << 8 | u32{p[2]} << 16 | u32{p[3]} << 24;
        };
        switch (t.psm) {
        case 0x13: each([&](u32 page, u32 in) { return palette[m[(page + in) & kVramMask]]; }); break;
        case 0x14: each([&](u32 page, u32 in) { return palette[m[(page + (in >> 1)) & kVramMask] >> (in & 1) * 4 & 15]; }); break;
        case 0x1B: each([&](u32 page, u32 in) { return palette[m[(page + in + 3) & kVramMask]]; }); break;
        case 0x24: each([&](u32 page, u32 in) { return palette[m[(page + in + 3) & kVramMask] & 15]; }); break;
        case 0x2C: each([&](u32 page, u32 in) { return palette[m[(page + in + 3) & kVramMask] >> 4]; }); break;
        case 0x02: case 0x0A: case 0x32: case 0x3A: each([&](u32 page, u32 in) { return expand(m[(page + in) & kVramMask] | u32{m[(page + in + 1) & kVramMask]} << 8); }); break;
        case 0x01: case 0x31:
            each([&](u32 page, u32 in) {
                const u32 c = word(page + in) & 0xFFFFFF;
                return __builtin_bswap32(c) | (t.aem && !c ? 0 : t.ta0);
            });
            break;
        default: each([&](u32 page, u32 in) { return __builtin_bswap32(word(page + in)); }); break;
        }
    }
    dev_.filled(out);
    ++n_.decoded;
    n_.texels += t.x.n * t.y.n;
}

// Textures no picture since `older_than` used go.
void Renderer::forget(u32 older_than) {
    flush();
    for (auto i = textures_.begin(); i != textures_.end();) {
        if (i->second.used >= older_than) {
            ++i;
            continue;
        }
        texture_bytes_ -= i->second.bytes;
        dev_.drop(i->second.image);
        i = textures_.erase(i);
    }
}

bool Renderer::make_image(Image& out, u32 w, u32 h) {
    if (dev_.new_image(out, w, h)) return true;
    forget(picture_);
    dev_.settle();
    return dev_.new_image(out, w, h);
}

const Renderer::Texture* Renderer::find(const Texels& t) {
    const bool uses_texa = half(t.psm) || (t.psm & 0xF) == 1 || (indexed(t.psm) && t.cpsm > 1);
    Key k;
    k.a = t.psm | u64{t.bp} << 6 | u64{t.bw} << 20 | u64{t.x.n} << 26 | u64{t.y.n} << 37 | u64{t.x.masked} << 48 | u64{t.y.masked} << 49;
    k.d = t.x.lo | u64{t.x.mask} << 11 | u64{t.y.lo} << 22 | u64{t.y.mask} << 33;
    Content& c = contents_[k];
    if (c.generation != uploads_) {
        if (!c.generation || newest(t) > c.generation) c.hash = hash_content(t);
        c.generation = uploads_;
    }
    k.c = c.hash;
    // The same texels under another address are the same texture.
    k.a &= ~(u64{0x3FFF} << 6);
    if (indexed(t.psm)) k.b = clut_hash(t), k.d |= u64{t.cpsm} << 44;
    if (uses_texa) k.b = k.b * 31 + (t.ta0 | u64{t.ta1} << 8 | u64{t.aem} << 16);
    k.a |= u64{t.bp % 32} << 6;  // in blocks as they lie in a page
    const auto found = textures_.find(k);
    if (found != textures_.end()) {
        found->second.used = picture_;
        return &found->second;
    }
    Texture made;
    if (!make_image(made.image, t.x.n, t.y.n)) return nullptr;
    made.bytes = made.image.pitch * t.y.n * 4;
    made.used = picture_;
    texture_bytes_ += made.bytes;
    decode(t, made.image);
    return &textures_.emplace(k, made).first->second;
}

// ---- eDRAM ---------------------------------------------------------------------------------------------------------

// Writes what is in a target's tiles to its copy, and gives them up.
void Renderer::evict(Target& t) {
    if (!t.in) return;
    flush();  // what waits may draw on it, or read the copy
    if (t.owned && t.stale) {
        if (t.copy.id || dev_.new_copy(t.copy, t.at.w, t.at.h)) {
            dev_.copy_out(t.at, t.copy);
            t.stale = t.over = false;
            ++n_.copies;
        } else {
            ++n_.lost;
        }
    }
    t.in = false;
    t.saved = t.owned && !t.stale;
}

// A free run of tiles, the first or the last; whoever was drawn on longest ago makes room.
u32 Renderer::tiles(u32 n, bool high) {
    if (n > display_tile_) return kTiles;
    for (;;) {
        u32 at = high ? display_tile_ - n : 0;
        const auto past = [&](u32 first, u32 size) {
            if (at >= first + size || first >= at + n) return false;
            at = high ? first - n : first + size;  // past the end either way when there is no room
            return true;
        };
        for (bool moved = true; moved;) {
            moved = false;
            for (const Target& t : targets_)
                if (t.in && at <= display_tile_ - n) moved |= past(t.at.color, t.tiles);
            for (const Depth& d : depths_)
                if (at <= display_tile_ - n) moved |= past(d.tile, d.tiles);
        }
        if (at <= display_tile_ - n) return at;
        Target* oldest = nullptr;
        for (Target& t : targets_)
            if (t.in && &t != hold_ && (!oldest || t.touched < oldest->touched)) oldest = &t;
        if (oldest) {
            evict(*oldest);
        } else if (!depths_.empty()) {
            flush();
            depths_.erase(std::min_element(depths_.begin(), depths_.end(), [](const Depth& a, const Depth& b) { return a.tiles != b.tiles ? a.tiles < b.tiles : a.touched < b.touched; }));  // the frame's last
            ++n_.lost;
        } else {
            return kTiles;
        }
    }
}

// Has a target in eDRAM, with what it held when it last was.
bool Renderer::resident(Target& t) {
    if (t.in) return true;
    const u32 at = tiles(t.tiles);
    if (at >= kTiles) return false;
    t.at.color = static_cast<u16>(at);
    t.in = true;
    if (!t.saved) return true;
    t.saved = false;
    State s;
    s.to = t.at;
    s.image = t.copy.id;
    s.w = t.at.w, s.h = t.at.h;
    s.k.alpha_scale = s.k.alpha_texel = 1;
    s.k.alpha_vertex = 0;
    const float w = static_cast<float>(t.w()), h = static_cast<float>(t.h()), whole[] = {0, 0, w, h};
    // A sample sits on a whole coordinate, a texel's middle half a texel on.
    const float du = 0.5f / t.at.w, dv = 0.5f / t.at.h, uv[] = {du, dv, 1 + du, 1 + dv};
    quad(s, whole, uv, 0xFFFFFFFF);
    ++n_.back;
    return true;
}

void Renderer::lose(Target& t) {
    if (t.owned) ++n_.lost;
    if (&t == plan_.target) flush();
    t.owned = false;
    t.saved = false;
    t.rows = 0;
    t.x0 = t.x1 = 0;
}

Renderer::Target* Renderer::target(u32 base, u32 bw, u32 psm, u32 rows) {
    if (!half(psm)) psm = 0;
    for (Target& t : targets_)
        if (t.base == base && t.bw == bw && t.psm == psm) {
            t.touched = ++serial_;
            if (!t.owned) {  // what is in local memory now counts
                t.owned = true;
                t.x0 = t.y0 = 0;
                t.x1 = static_cast<s32>(t.w());
                t.y1 = static_cast<s32>(t.h());
            }
            return &t;
        }
    Target t;
    t.base = base;
    t.bw = bw;
    t.psm = psm;
    const u32 w = std::clamp(bw, 1u, 16u) * 64, usual = bw >= 10 ? 448 : half(psm) ? 256 : bw * 64;
    // To clear a picture the game opens the scissor to all of the GS's space, which says nothing of how high it is.
    const u32 h = rows > 512 ? usual : std::max(usual, std::min((rows + 31) & ~31u, w > 640 ? 448u : 512u));
    // Only the game's whole pictures are drawn finer, where one fits with its depth.
    u32 scale = w == 640 ? scale_ : 1;
    if (2 * tiles_of(w * scale, h * scale) > display_tile_) scale = 1;
    t.tiles = tiles_of(w * scale, h * scale);
    t.at.w = static_cast<u16>(w * scale);
    t.at.h = static_cast<u16>(h * scale);
    t.at.scale = static_cast<u16>(scale);
    t.owned = true;
    t.touched = ++serial_;
    t.x1 = static_cast<s32>(w);
    t.y1 = static_cast<s32>(h);
    targets_.push_back(t);
    return &targets_.back();
}

u32 Renderer::depth(u32 base, const Target& t) {
    for (Depth& d : depths_)
        if (d.base == base && d.w == t.at.w) {
            if (d.tiles >= t.tiles) {
                d.touched = ++serial_;
                return d.tile;
            }
            flush();
            d = depths_.back();
            depths_.pop_back();
            break;
        }
    Depth d;
    d.base = base;
    d.w = t.at.w;
    d.tiles = t.tiles;
    d.tile = tiles(d.tiles, true);  // from the other end, so that the targets have one run of the rest
    d.touched = ++serial_;
    if (d.tile >= kTiles) return kTiles;
    depths_.push_back(d);
    // The GS's memory starts as zeros, the farthest depth there is.
    State s;
    s.to = {t.at.w, static_cast<u16>(d.tiles / tiles_of(t.at.w, 16) * 16), 0, static_cast<u16>(d.tile)};
    s.depth_test = s.depth_write = true;
    s.mask = 0;
    s.w = s.to.w;
    s.h = s.to.h;
    const float at[] = {0, 0, static_cast<float>(s.w), static_cast<float>(s.h)}, uv[4] = {};
    quad(s, at, uv, 0);
    return d.tile;
}

// Four corners now, out of any batch.
void Renderer::quad(const State& s, const float at[4], const float uv[4], u32 colour, float z, float fog) {
    flush();
    if (room_ < 6) {
        memory_ = dev_.vertices(room_);
        first_ = 0;
    }
    volatile u32* to = memory_ + first_ * kVertexWords;
    for (const unsigned c : {0u, 1u, 2u, 2u, 1u, 3u}) {
        const float v[] = {at[c & 1 ? 2 : 0], at[c & 2 ? 3 : 1], z, fog, 0, uv[c & 1 ? 2 : 0], uv[c & 2 ? 3 : 1], 1};
        for (unsigned i = 0; i < 8; ++i) *to++ = i == 4 ? colour : float_bits(v[i]);
    }
    dev_.draw(s, first_, 6);
    first_ += 6;
    room_ -= 6;
}

// What was uploaded over a target is drawn onto it.
void Renderer::restore(Target& t) {
    if (t.x1 <= t.x0) return;
    const s32 w = static_cast<s32>(t.w()), h = static_cast<s32>(t.h());
    const s32 x0 = std::clamp<s32>(t.x0, 0, w), x1 = std::clamp<s32>(t.x1, 0, w), y0 = std::clamp<s32>(t.y0, 0, h), y1 = std::clamp<s32>(t.y1, 0, h);
    t.x0 = t.x1 = 0;
    if (x1 <= x0 || y1 <= y0) return;
    if (!resident(t)) {
        odd(kNoRoom, ds_);
        return;
    }
    flush();
    Texels e;
    e.psm = t.psm;
    e.bp = t.base * 32;
    e.bw = t.bw;
    e.ta1 = 0x80;
    e.x = {static_cast<u32>(x0), static_cast<u32>(x1 - x0), 0, false};
    e.y = {static_cast<u32>(y0), static_cast<u32>(y1 - y0), 0, false};
    Image i;
    if (!make_image(i, e.x.n, e.y.n)) {
        odd(kNoRoom, ds_);
        return;
    }
    decode(e, i);
    State s;
    s.to = t.at;
    s.image = i.id;
    const s32 scale = t.at.scale;
    s.x = static_cast<u16>(x0 * scale), s.y = static_cast<u16>(y0 * scale), s.w = static_cast<u16>((x1 - x0) * scale), s.h = static_cast<u16>((y1 - y0) * scale);
    s.k.alpha_scale = kTexel;
    s.k.alpha_texel = 1;
    s.k.alpha_vertex = 0;
    const float du = 0.5f / static_cast<float>(e.x.n * t.at.scale), dv = 0.5f / static_cast<float>(e.y.n * t.at.scale);
    const float at[] = {static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1)}, uv[] = {du, dv, 1 + du, 1 + dv};
    quad(s, at, uv, 0xFFFFFFFF);
    dev_.drop(i);
    t.stale = true;
    ++n_.restored;
}

const Image& Renderer::copy_of(Target& t) {
    restore(t);
    if (!t.copy.id && !dev_.new_copy(t.copy, t.at.w, t.at.h)) return t.copy;
    if (t.stale || (&t == plan_.target && count_)) {
        flush();
        if (!t.in) return t.copy;  // never drawn on
        dev_.copy_out(t.at, t.copy);
        t.stale = t.over = false;
        ++n_.copies;
    }
    return t.copy;
}

// The copy a draw asks what alpha there is of. Should many follow one another over a whole picture, the later ones no
// longer see what the ones before them wrote.
const Image& Renderer::alpha_of(Target& t) {
    if (&t == plan_.target) flush();
    if (t.copy.id && t.w() >= 640 && t.looks >= (t.over ? 8u : 24u)) return t.copy;
    ++t.looks;
    return copy_of(t);
}

Surface Renderer::surface(u32 fbp) {
    flush();
    Target* best = nullptr;
    for (Target& t : targets_)
        if (t.owned && t.base == fbp && t.drawn && (!best || t.drawn > best->drawn)) best = &t;
    if (!best || !resident(*best)) return {};
    restore(*best);
    recheck_ = true;  // where what is planned draws may have moved
    return best->at;
}

// ---- the GS's state as the GPU's -----------------------------------------------------------------------------------

bool Renderer::texture(const DrawState& ds, State& s, Constants& k) {
    const detail::TexState& t = ds.tex;
    const u32 tw = std::min(t.level[0].tw, 10u), th = std::min(t.level[0].th, 10u), bp = t.level[0].tbp, bw = t.level[0].tbw;
    const u32 modes[2] = {t.wms, t.wmt}, low[2] = {t.minu, t.minv}, high[2] = {t.maxu, t.maxv}, size[2] = {1u << tw, 1u << th};
    s.linear = t.mmag_linear;
    k.alpha_scale = kTexel;
    k.modulate = t.tfx == 1 ? 0 : 1;
    k.highlight = t.tfx >= 2 ? 1 : 0;
    k.alpha_both = t.tcc && t.tfx == 0 ? 1 : 0;
    k.alpha_texel = t.tcc && t.tfx != 0 ? 1 : 0;
    k.alpha_vertex = !t.tcc || t.tfx == 2 ? 1 : 0;

    // A place something was drawn at, the last if several.
    settle_drawn(bp / 32, bp / 32);
    Target* from = nullptr;
    for (Target& c : targets_)
        if (c.drawn && c.holds(bp / 32) && (!from || c.drawn > from->drawn)) from = &c;
    if (from && ((half(t.psm) ? t.psm != from->psm : t.psm > 1 || from->psm) || bw != from->bw || bp % 32)) {
        odd(kReadAs, ds);
        from = nullptr;
    }
    if (from) {
        const Image& i = copy_of(*from);
        if (!i.id) {
            odd(kNoRoom, ds);
            return false;
        }
        const u32 off = bp / 32 - from->base, dims[2] = {from->w(), from->h()}, start[2] = {off % bw * 64, off / bw * from->page_rows()};
        bool wrap[2] = {};
        for (int a = 0; a < 2; ++a) {
            const float d = static_cast<float>(dims[a]);
            k.uv_scale[a] = static_cast<float>(size[a]) / d;
            k.uv_offset[a] = (static_cast<float>(start[a]) + (s.linear ? 0 : 1 / 64.0f)) / d;
            u32 lo = 0, hi = size[a] - 1;
            if (modes[a] == 2) lo = low[a], hi = high[a];
            hi = std::min(hi, dims[a] - 1 - std::min(start[a], dims[a] - 1));
            lo = std::min(lo, hi);
            wrap[a] = modes[a] == 0 && !start[a] && size[a] == dims[a];
            if (wrap[a]) continue;
            const float half = 0.5f / from->at.scale;
            k.uv_low[a] = (static_cast<float>(start[a] + lo) + half) / d;
            k.uv_high[a] = (static_cast<float>(start[a] + hi) + 1 - half) / d;
        }
        s.image = i.id;
        s.wrap_u = wrap[0];
        s.wrap_v = wrap[1];
        // A target keeps alpha in 128ths.
        k.alpha_scale = 1;
        if (t.psm == 1) k.alpha_scale = 0, k.alpha_offset = static_cast<float>(t.ta0) / 128;
        if (half(t.psm)) k.alpha_scale = (static_cast<float>(t.ta1) - static_cast<float>(t.ta0)) / 128, k.alpha_offset = static_cast<float>(t.ta0) / 128;
        return true;
    }

    Texels e;
    e.psm = t.psm;
    e.bp = bp;
    e.bw = bw;
    e.cpsm = t.cpsm;
    e.csa = t.csa;
    e.ta0 = t.ta0;
    e.ta1 = t.ta1;
    e.aem = t.aem;
    Axis* axes[2] = {&e.x, &e.y};
    bool* wraps[2] = {&s.wrap_u, &s.wrap_v};
    for (int a = 0; a < 2; ++a) {
        *axes[a] = {0, size[a], 0, false};
        *wraps[a] = modes[a] == 0 || modes[a] == 3;
        if (modes[a] == 2) {
            const u32 hi = std::min(high[a], 1023u), lo = std::min(low[a], hi);
            *axes[a] = {lo, hi - lo + 1, 0, false};
        } else if (modes[a] == 3) {
            *axes[a] = {high[a], size[a], low[a], true};
        }
        const float n = static_cast<float>(axes[a]->n);
        k.uv_scale[a] = static_cast<float>(size[a]) / n;
        // Where a sample falls on the edge of two texels, as in every picture drawn at its own size, the GS takes the
        // second; a GPU's rounding would take either.
        k.uv_offset[a] = (s.linear ? 0 : 1 / 64.0f) / n - (modes[a] == 2 ? static_cast<float>(axes[a]->lo) / n : 0);
    }
    const Texture* found = find(e);
    if (!found) {
        odd(kNoRoom, ds);
        return false;
    }
    s.image = found->image.id;
    return true;
}

// Cv = (A - B) * C + D, as source and destination factors. The source's share is multiplied in the shader, where it may
// go past 1; a destination's factor is 1 at the most.
void Renderer::blend(const DrawState& ds, State& s) {
    const int ks = (ds.a == 0) - (ds.b == 0), kd = (ds.a == 1) - (ds.b == 1), ls = ds.d == 0, ld = ds.d == 1;
    const bool as = ds.c == 0, ad = ds.c == 1 && (ds.fpsm & 0xF) != 1;
    const float f = as || ad ? 0 : ds.c == 1 ? 1 : static_cast<float>(ds.fix) / 128;  // 24-bit frames read alpha as 0x80
    bool minus_src = false, minus_dst = false, rough = false;
    s.src = Factor::One;
    if (ks == 0) {
        if (!ls) s.src = Factor::Zero;
    } else if (ad) {
        s.src = ks > 0 ? (ls ? Factor::One : Factor::DstAlpha) : ls ? Factor::InvDstAlpha : Factor::DstAlpha;
        rough |= ks > 0 && ls;
        minus_src = ks < 0 && !ls;
    } else {
        float x = as ? static_cast<float>(ks) : 0, y = static_cast<float>(ls) + (as ? 0 : static_cast<float>(ks) * f);
        if (x + y < 0 || (ks < 0 && !ls)) minus_src = true, x = -x, y = -y;
        rough |= minus_src ? false : kd < 0 && !ld && x + y > 1;  // cut at 1 before the difference
        s.k.premultiply[0] = x;
        s.k.premultiply[1] = y;
    }
    if (kd == 0) {
        s.dst = ld ? Factor::One : Factor::Zero;
    } else {
        const bool inverse = kd < 0 && ld;
        s.dst = as ? (inverse ? Factor::InvSrcAlpha : Factor::SrcAlpha) : ad ? (inverse ? Factor::InvDstAlpha : Factor::DstAlpha) : inverse ? Factor::InvConst : Factor::Const;
        if (!as && !ad) {
            s.constant = std::min(f, 1.0f);
            rough |= f > 1;
        }
        if (kd > 0 && ld) s.dst = Factor::One, rough = true;
        minus_dst = kd < 0 && !ld;
    }
    if (minus_src && minus_dst) s.src = s.dst = Factor::Zero;
    else if (minus_src) s.op = Op::DstMinusSrc;
    else if (minus_dst) s.op = Op::SrcMinusDst;
    if (rough) odd(kBlend, ds);
}

Renderer::Plan Renderer::plan(const DrawState& ds) {
    Plan p;
    if (ds.prim < 3) {
        odd(kPoints, ds);
        return p;
    }
    if (ds.ztst == 0 || ds.scax1 < ds.scax0 || ds.scay1 < ds.scay0) return p;
    bool zwrite = !ds.zmsk;
    u32 mask = 0;
    for (u32 c = 0; c < 4; ++c) {
        const u32 m = ds.fbmsk >> (8 * c) & 0xFF, all = half(ds.fpsm) ? c == 3 ? 0x80 : 0xF8 : 0xFF;
        if ((m & all) != all) mask |= 1u << c;
        if ((m & all) != all && (m & all)) odd(kMask, ds);
    }
    if ((ds.fpsm & 0xF) == 1) mask &= 7;

    // What fails the alpha test may still write something: a second pass for it.
    enum { kNone, kPassing, kBoth } test = kNone;
    bool fails_z = false;
    u32 fails_mask = 0, atst = ds.ate ? ds.atst : 1;
    if ((atst == 5 && ds.aref == 0) || (atst == 3 && ds.aref == 255)) atst = 1;
    if (atst != 1) {
        fails_z = zwrite && ds.afail == 2;
        fails_mask = ds.afail == 1 ? mask : ds.afail == 3 ? mask & 7 : 0;
        if (atst == 0) zwrite = fails_z, mask = fails_mask;
        else if (fails_z != zwrite || fails_mask != mask) test = fails_z || fails_mask ? kBoth : kPassing;
    }
    if (!mask && !zwrite && test != kBoth) return p;

    const u32 rows = static_cast<u32>(ds.scay1) + 1;
    Target* t = target(ds.fbp / 32, std::max(ds.fbw, 1u), ds.fpsm, rows);
    if (!t) {
        odd(kNoRoom, ds);
        return p;
    }
    State s;
    // The texture first: what it is read from may need the room, and give it back.
    if (ds.tme && !texture(ds, s, s.k)) return p;
    struct Hold {
        const Target*& held;
        ~Hold() { held = nullptr; }
    } hold{hold_};
    hold_ = t;
    if (!resident(*t)) {
        odd(kNoRoom, ds);
        return p;
    }
    u16 z = 0;
    const bool ztest = ds.ztst >= 2;
    if (ztest || zwrite || fails_z) {
        const u32 at = depth(ds.zbp / 32, *t);
        if (at >= kTiles) {
            odd(kNoRoom, ds);
            return p;
        }
        z = static_cast<u16>(at);
        s.depth_test = true;
        s.depth_write = zwrite;
        s.compare = ds.ztst == 2 ? Compare::GreaterEqual : ds.ztst == 3 ? Compare::Greater : Compare::Always;
    }
    restore(*t);
    s.to = t->at;
    s.to.depth = z;
    if (ds.date && (ds.fpsm & 0xF) != 1) {  // drawn by the alpha there: 24-bit pixels have none, and pass
        const Image& there = alpha_of(*t);
        if (!there.id) {
            odd(kNoRoom, ds);
            return p;
        }
        s.under = there.id;
        s.k.under_sign = ds.datm ? 1 : -1;
        s.k.textured = ds.tme ? 1 : 0;
    }
    s.mask = static_cast<u8>(mask);
    const s32 w = static_cast<s32>(t->w()), h = static_cast<s32>(t->h()), scale = t->at.scale;
    const s32 x0 = std::min<s32>(ds.scax0, w - 1), y0 = std::min<s32>(ds.scay0, h - 1);
    s.x = static_cast<u16>(x0 * scale);
    s.y = static_cast<u16>(y0 * scale);
    s.w = static_cast<u16>((std::min<s32>(ds.scax1 + 1, w) - x0) * scale);
    s.h = static_cast<u16>((std::min<s32>(ds.scay1 + 1, h) - y0) * scale);
    if (ds.abe) blend(ds, s);
    if (ds.abe && ds.pabe) odd(kPabe, ds);
    if (ds.fge)
        for (int c = 0; c < 3; ++c) s.k.fog[c] = static_cast<float>(ds.fogcol >> (8 * c) & 255) / 255;
    // The alpha written is also what blends the destination: change it only where it does not.
    if (s.dst != Factor::SrcAlpha && s.dst != Factor::InvSrcAlpha) {
        if (ds.fba) s.k.out_alpha[0] = 0, s.k.out_alpha[1] = 1;
        else if (half(ds.fpsm)) s.k.out_alpha[0] = 128, s.k.out_alpha[1] = -127;  // one bit
    }
    if (test != kNone) {
        const float r = static_cast<float>(ds.aref) / 128, one = 1 / 128.0f;
        switch (atst) {
        case 2: s.k.test_high = r - kEps; break;
        case 3: s.k.test_high = r + one - kEps; break;
        case 4: case 7: s.k.test_low = r - kEps, s.k.test_high = r + one - kEps; break;
        case 5: s.k.test_low = r - kEps; break;
        default: s.k.test_low = r + one - kEps; break;
        }
        s.k.test_sign = atst == 7 ? -1 : 1;
    }
    p.target = t;
    p.passes = 1;
    p.pass[0] = s;
    if (test == kBoth) {
        p.passes = 2;
        s.k.test_sign = -s.k.test_sign;
        s.depth_write = fails_z;
        s.mask = static_cast<u8>(fails_mask);
        p.pass[1] = s;
        if (!mask && !zwrite) p.pass[0] = s, p.pass[1] = {}, p.passes = 1;
    }
    return p;
}

// ---- drawing -------------------------------------------------------------------------------------------------------

void Renderer::flush() {
    if (!count_) return;
    Target& t = *plan_.target;
    for (u32 i = 0; i < plan_.passes; ++i) dev_.draw(plan_.pass[i], first_, count_);
    n_.batches += plan_.passes;
    n_.triangles += count_ / 3 * plan_.passes;
    first_ += count_;
    room_ -= count_;
    count_ = 0;
    t.over = plan_.pass[0].under && (t.over || !t.stale);
    t.stale = true;
    t.drawn = ++serial_;
    t.rows = std::max(t.rows, static_cast<u32>(std::clamp<s32>((bottom_ + 15) >> 4, 1, clip_[3] >> 4)));
    if (const s32 h = static_cast<s32>(t.h()); (bottom_ + 15) >> 4 > h && ds_.scay1 >= h) odd(kClip, ds_);
    bottom_ = 0;
}

// The plan for what is drawn with the registers as they are.
void Renderer::settle(const GsRegs& regs) {
    if (generation_ != core_.state_generation() || recheck_) {
        generation_ = core_.state_generation();
        const DrawState ds = detail::decode_draw_state(regs);
        if (recheck_ || !(ds == ds_)) {
            recheck_ = false;
            const Plan p = plan(ds);
            if (!(p == plan_)) {
                flush();
                plan_ = p;
                if (p.passes) {
                    const State& s = p.pass[0];
                    const s32 per = 16 / s.to.scale;
                    clip_[0] = s.x * per, clip_[1] = s.y * per, clip_[2] = (s.x + s.w) * per, clip_[3] = (s.y + s.h) * per;
                }
            }
            ds_ = ds;
            const u32 z = ds.zpsm & 0xF;
            z_scale_ = z == 0 ? 1 / 4294967295.0f : z == 1 ? 1 / 16777215.0f : 1 / 65535.0f;
        }
    }
}

void Renderer::draw(const Mesh& m) {
    using namespace vec;
    core_.flush_draws();
    core_.write_reg(reg::PRIM, m.prim);
    settle(core_.regs());
    if (!plan_.passes) return;
    // Each vertex as the GPU takes it, once.
    if (look_.size() < m.vertices * 2) look_.resize(m.vertices * 2);
    vec::F4* const look = look_.data();
    const u32 z = ds_.zpsm & 0xF;
    const U4 most = {~0u, ~0u, z == 0 ? ~0u : z == 1 ? 0xFFFFFF : 0xFFFF, ~0u};
    const F4 scale = {0.0625f, 0.0625f, z_scale_, ds_.fge ? 1 / 255.0f : 0};
    const F4 move = {static_cast<float>(-ds_.ofx) / 16, static_cast<float>(-ds_.ofy) / 16, 0, ds_.fge ? 0.0f : 1.0f};
    for (u32 i = 0; i < m.vertices; ++i) {
        const F4* v = reinterpret_cast<const F4*>(&m.v[i]);
        const U4 at = (U4)v[0], past = (U4)(at > most);
        look[i * 2] = __builtin_convertvector((at & ~past) | (most & past), F4) * scale + move;
        look[i * 2 + 1] = v[1];
    }
    const F4 low = {static_cast<float>(clip_[0]) / 16, static_cast<float>(clip_[1]) / 16, -1, -1};
    const F4 high = {static_cast<float>(clip_[2]) / 16, static_cast<float>(clip_[3]) / 16, 1e9f, 1e9f};
    const std::size_t corners = m.corners.size();
    for (std::size_t done = 0; done < corners;) {
        const u32 n = static_cast<u32>(std::min<std::size_t>(corners - done, 768));
        if (room_ < count_ + n) {
            flush();
            memory_ = dev_.vertices(room_);
            first_ = 0;
        }
        std::uint8_t* const start = reinterpret_cast<std::uint8_t*>(const_cast<u32*>(memory_ + (first_ + count_) * kVertexWords));
        std::uint8_t* to = start;
        F4 reach = {};
        for (const u16 *c = &m.corners[done], *end = c + n; c != end; c += 3) {
            const F4 *p0 = &look[c[0] * 2], *p1 = &look[c[1] * 2], *p2 = &look[c[2] * 2];
            const F4 hi = most_of(most_of(p0[0], p1[0]), p2[0]), lo = least_of(least_of(p0[0], p1[0]), p2[0]);
            if (any((U4)(hi < low) | (U4)(lo >= high))) continue;
            reach = most_of(reach, hi);
            store16(to, (U16)p0[0]);
            store16(to + 32, (U16)p1[0]);
            store16(to + 64, (U16)p2[0]);
            if (ds_.iip) {
                store16(to + 16, (U16)p0[1]);
                store16(to + 48, (U16)p1[1]);
            } else {  // the last one's colour
                store16(to + 16, (U16)__builtin_shufflevector(p2[1], p0[1], 0, 5, 6, 7));
                store16(to + 48, (U16)__builtin_shufflevector(p2[1], p1[1], 0, 5, 6, 7));
            }
            store16(to + 80, (U16)p2[1]);
            to += 96;
        }
        bottom_ = std::max(bottom_, static_cast<s32>(reach[1] * 16));
        count_ += static_cast<u32>(to - start) / (kVertexWords * 4);
        done += n;
    }
}

void Renderer::on_draw(const GsRegs& regs, const GsVertex* v, u32 count, u64, u64) {
    settle(regs);
    if (!plan_.passes || count < (ds_.prim == 6 ? 2u : 3u)) return;
    s32 x[3], y[3];
    for (u32 i = 0; i < count; ++i) x[i] = static_cast<s32>(v[i].x) - ds_.ofx, y[i] = static_cast<s32>(v[i].y) - ds_.ofy;
    const s32 x0 = std::min({x[0], x[1], x[count - 1]}), x1 = std::max({x[0], x[1], x[count - 1]});
    const s32 y0 = std::min({y[0], y[1], y[count - 1]}), y1 = std::max({y[0], y[1], y[count - 1]});
    if (x1 < clip_[0] || y1 < clip_[1] || x0 >= clip_[2] || y0 >= clip_[3]) return;
    if (room_ < count_ + 6) {
        flush();
        memory_ = dev_.vertices(room_);
        first_ = 0;
    }
    bottom_ = std::max(bottom_, y1);
    const u32 mask = (ds_.zpsm & 0xF) == 0 ? ~0u : (ds_.zpsm & 0xF) == 1 ? 0xFFFFFF : 0xFFFF;
    const float u_scale = 1 / (16.0f * static_cast<float>(1u << ds_.tex.level[0].tw)), v_scale = 1 / (16.0f * static_cast<float>(1u << ds_.tex.level[0].th));
    volatile u32* to = memory_ + (first_ + count_) * kVertexWords;
    const auto put = [&](s32 px, s32 py, const GsVertex& look, u32 s, u32 t, u32 q) {
        to[0] = float_bits(static_cast<float>(px) / 16);
        to[1] = float_bits(static_cast<float>(py) / 16);
        to[2] = float_bits(static_cast<float>(std::min(look.z, mask)) * z_scale_);
        to[3] = float_bits(ds_.fge ? static_cast<float>(look.f) / 255 : 1.0f);
        to[4] = look.r | u32{look.g} << 8 | u32{look.b} << 16 | u32{look.a} << 24;
        to[5] = s;
        to[6] = t;
        to[7] = q;
        to += kVertexWords;
    };
    if (ds_.prim == 6) {
        const u32 one = float_bits(1);
        const u32 s[2] = {ds_.fst ? float_bits(static_cast<float>(v[0].u) * u_scale) : v[0].s, ds_.fst ? float_bits(static_cast<float>(v[1].u) * u_scale) : v[1].s};
        const u32 t[2] = {ds_.fst ? float_bits(static_cast<float>(v[0].v) * v_scale) : v[0].t, ds_.fst ? float_bits(static_cast<float>(v[1].v) * v_scale) : v[1].t};
        const u32 q[2] = {ds_.fst ? one : v[0].q, ds_.fst ? one : v[1].q};
        for (const unsigned c : {0u, 1u, 2u, 2u, 1u, 3u}) put(x[c & 1], y[c >> 1], v[1], s[c & 1], t[c >> 1], q[c & 1]);
        count_ += 6;
        return;
    }
    for (u32 i = 0; i < 3; ++i) {
        const GsVertex& a = v[i];
        put(x[i], y[i], a, ds_.fst ? float_bits(static_cast<float>(a.u) * u_scale) : a.s, ds_.fst ? float_bits(static_cast<float>(a.v) * v_scale) : a.t, ds_.fst ? float_bits(1) : a.q);
        if (!ds_.iip) to[4 - static_cast<int>(kVertexWords)] = v[2].r | u32{v[2].g} << 8 | u32{v[2].b} << 16 | u32{v[2].a} << 24;
    }
    count_ += 3;
}

// ---- the screen ----------------------------------------------------------------------------------------------------

void Renderer::present(const DisplayRegs& r, bool wide) {
    flush();
    ++n_.pictures;
    const bool on1 = r.pmode & 1, on2 = r.pmode & 2;
    const unsigned c = on1 ? 0 : 1;
    const u64 d = r.display[c], f = r.dispfb[c];
    const u32 w = static_cast<u32>(((d >> 32 & 0xFFF) + 1) / ((d >> 23 & 0xF) + 1)), h = static_cast<u32>(((d >> 44 & 0x7FF) + 1) / ((d >> 27 & 3) + 1));
    const bool by_field = (r.smode2 & 3) == 3;
    float share = on1 && (r.pmode >> 5 & 1) ? static_cast<float>(r.pmode >> 8 & 0xFF) / 255 : 1;
    float line = static_cast<float>(f >> 43 & 0x7FF);
    if (on1 && on2 && !(r.pmode >> 7 & 1) && (r.dispfb[1] & 0x1FF) == (f & 0x1FF)) {  // the same picture, lines apart, blended
        line = line * share + static_cast<float>(r.dispfb[1] >> 43 & 0x7FF) * (1 - share);
        share = 1;
    }
    State s;
    float uv[4] = {}, from_w = 0, from_h = 0;
    Image made;
    Target* shown = nullptr;
    u32 fine = 1;  // how much finer than the GS's the picture is
    if ((on1 || on2) && w && h && w <= 1024 && h <= 1024) {
        for (Target& t : targets_)
            if (t.owned && t.drawn && t.base == (f & 0x1FF) && (!shown || t.drawn > shown->drawn)) shown = &t;
        if (shown) {
            const Image& i = copy_of(*shown);
            s.image = i.id;
            from_w = static_cast<float>(shown->w()), from_h = static_cast<float>(shown->h());
            fine = shown->at.scale;
            uv[0] = static_cast<float>(f >> 32 & 0x7FF);
            uv[1] = line;
            uv[2] = uv[0] + static_cast<float>(w);
            uv[3] = uv[1] + static_cast<float>(by_field ? h / 2 : h);
        } else {
            // Nothing was drawn there: the picture was uploaded.
            ++n_.local;
            Frame frame;
            if (!compose_quick(core_.mem(), r, frame)) frame = compose(core_.mem(), r);
            if (!frame.empty() && frame.width <= 1024 && frame.height <= 1024 && make_image(made, frame.width, frame.height)) {
                for (u32 y = 0; y < frame.height; ++y)
                    for (u32 x = 0; x < frame.width; ++x) made.texels[y * made.pitch + x] = __builtin_bswap32(frame.at(x, y));
                dev_.filled(made);
                s.image = made.id;
                from_w = static_cast<float>(frame.width), from_h = static_cast<float>(frame.height);
                uv[2] = from_w, uv[3] = from_h;
                share = 1;
            }
        }
    }
    const float across = wide ? kDisplayW : kDisplayH * 4 / 3, left = (kDisplayW - across) / 2;
    float tex[4] = {};
    if (s.image) {
        // Pixel samples sit on whole coordinates, so the picture is half a pixel on.
        const float du = 0.5f * (uv[2] - uv[0]) / across, dv = 0.5f * (uv[3] - uv[1]) / kDisplayH;
        for (int a = 0; a < 2; ++a) {
            const float size = a ? from_h : from_w;
            s.k.uv_low[a] = (uv[a] + 0.5f / static_cast<float>(fine)) / size;
            s.k.uv_high[a] = (uv[a + 2] - 0.5f / static_cast<float>(fine)) / size;
        }
        const float of[] = {(uv[0] + du) / from_w, (uv[1] + dv) / from_h, (uv[2] + du) / from_w, (uv[3] + dv) / from_h};
        std::copy_n(of, 4, tex);
        s.linear = true;
        for (int i = 0; i < 3; ++i) s.k.fog[i] = static_cast<float>(r.bgcolor >> (8 * i) & 255) / 255;
    }
    for (u32 y = 0; y < kDisplayH; y += band_) {
        const float top = -static_cast<float>(y);
        State back;
        back.to = {kDisplayW, static_cast<u16>(std::min(band_, kDisplayH - y)), static_cast<u16>(display_tile_), 0};
        back.w = back.to.w, back.h = back.to.h;
        const float whole[] = {0, 0, kDisplayW, kDisplayH}, none[4] = {}, at[] = {left, top, left + across, top + kDisplayH};
        quad(back, whole, none, 0xFF000000);
        if (s.image) {
            s.to = back.to, s.w = back.w, s.h = back.h;
            // A finer picture is the mean of four readings around each place: edges come out smooth, and what the GS
            // had in single pixels as it would without the finer ones.
            const u32 takes = fine > 1 ? 4 : 1;
            for (u32 i = 0; i < takes; ++i) {
                const float dx = takes > 1 ? (i & 1 ? 0.5f : -0.5f) / static_cast<float>(fine) / from_w : 0;
                const float dy = takes > 1 ? (i & 2 ? 0.5f : -0.5f) / static_cast<float>(fine) / from_h : 0;
                const float take[] = {tex[0] + dx, tex[1] + dy, tex[2] + dx, tex[3] + dy};
                s.dst = i ? Factor::InvConst : Factor::Zero;
                s.k.premultiply[0] = 0;
                s.k.premultiply[1] = s.constant = 1 / static_cast<float>(i + 1);
                quad(s, at, take, 0xFFFFFFFF, 0, share);
            }
        }
        dev_.show(back.to, y, y + band_ >= kDisplayH);
    }
    for (Target& t : targets_) t.looks = 0;
    if (made.id) dev_.drop(made);

    ++picture_;
    if (texture_bytes_ > texture_limit_) forget(picture_ > 60 ? picture_ - 60 : 0);
    if (texture_bytes_ > texture_limit_) forget(picture_ - 2);
    if (contents_.size() > 20000) contents_.clear();
    if (cluts_.size() > 4000) cluts_.clear();
    recheck_ = true;
}

std::string Renderer::report() {
    const u32 p = std::max(n_.pictures, 1u);
    char line[320];
    std::snprintf(line, sizeof line, "%u pictures (%u from local memory); in each %u batches, %u triangles, %u textures made (%u texels), %u copies, %u uploads drawn; %u drawn back; %u textures in %u KB, %u targets, %u lost",
                  unsigned(n_.pictures), unsigned(n_.local), unsigned(n_.batches / p), unsigned(n_.triangles / p), unsigned(n_.decoded / p), unsigned(n_.texels / p), unsigned(n_.copies / p),
                  unsigned(n_.restored / p), unsigned(n_.back / p), unsigned(textures_.size()), unsigned(texture_bytes_ / 1024), unsigned(targets_.size()), unsigned(n_.lost));
    std::string out = line;
    for (unsigned i = 0; i < kOdds; ++i)
        if (n_.odd[i]) out += std::string("; ") + kOddNames[i] + ": " + std::to_string(n_.odd[i]);
    n_ = {};
    return out;
}

} // namespace p3fes360::gpu
