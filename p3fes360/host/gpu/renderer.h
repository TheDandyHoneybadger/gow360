// The GS's drawing on a GPU: takes what the GS core would rasterise (IGsDrawObserver, with software rasterisation
// off), and gives it to a Device as batches of triangles. Not exact, as the software GS is: see README.md.
//
// Where a pixel lives. Local memory keeps what the game uploads; what it draws stays in the GPU's eDRAM, a surface
// ("target") for each buffer, for as long as there is room. A texture whose place holds a target's drawing is read
// from the target, an upload over a target is drawn onto it, and everything else is decoded from local memory.
// Everything here runs on the thread that runs the GS core.
#pragma once
#include "device.h"
#include "vec.h"

#include "gs_raster.h"
#include "meshes.h"
#include "p3fes/gs/gs_core.h"
#include "p3fes/gs/gs_priv.h"

#include <array>
#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace p3fes360::gpu {

class Renderer final : public p3fes::gs::IGsDrawObserver {
public:
    // `beside`: the software GS goes on drawing too, to compare. `texture_bytes`: how much memory textures may take
    // before those not used lately go.
    // `scale`: the pixels each way the game's 640-wide pictures get for one of the GS's, 1 or 2.
    Renderer(p3fes::gs::GsCore& core, Device& device, std::function<void(const std::string&)> log, bool beside = false, u32 texture_bytes = 48u << 20, u32 scale = 1);
    ~Renderer() override;

    // A mesh that never was a packet (compat/meshes.h), with the GS as its registers are now.
    void draw(const Mesh& m);
    void on_draw(const p3fes::gs::GsRegs& regs, const p3fes::gs::GsVertex* v, u32 count, u64, u64) override;
    void on_clut_load(u64 tex0, u64 texclut) override;
    void on_transfer_span(u32 psm, u32 bp, u32 bw, u32 x, u32 y, u32 n) override;
    void on_local_copy(u64 bitbltbuf, u64 trxpos, u64 trxreg) override;
    void on_local_read(u64 bitbltbuf, u64 trxpos, u64 trxreg) override;

    // Shows what the display circuits read; `wide` over the whole screen instead of 4:3.
    void present(const p3fes::gs::DisplayRegs& regs, bool wide);
    // What it did since the last call.
    std::string report();
    // Everything gathered goes to the device.
    void flush();
    // The surface with the buffer at page `fbp`, brought up to date; w = 0 when there is none.
    Surface surface(u32 fbp);

private:
    struct Target {
        u32 base = 0, bw = 0, psm = 0;  // the first page, and FRAME's width
        Surface at;
        u32 tiles = 0;
        Image copy;
        bool in = false, saved = false;    // it has its tiles of eDRAM; if not, `copy` is all there is of it
        bool owned = false, stale = true;  // what is drawn there counts; drawn on since `copy`
        bool over = false;                 // ... though only by draws that asked what alpha was there
        u32 looks = 0;                     // copies this picture for such draws
        u32 rows = 0;                      // drawn on so far
        s32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // uploaded to local memory since: to be drawn onto it
        u64 drawn = 0, touched = 0;  // when it was last drawn on, and last asked for
        u32 w() const { return at.w / at.scale; }  // in the GS's pixels
        u32 h() const { return at.h / at.scale; }
        u32 page_rows() const { return psm == 2 || psm == 10 ? 64 : 32; }
        u32 pages() const { return bw * ((rows + page_rows() - 1) / page_rows()); }
        bool holds(u32 page) const { return owned && page >= base && page < base + pages(); }
    };
    struct Depth {
        u32 base = 0, w = 0, tile = 0, tiles = 0;  // for targets w pixels wide
        u64 touched = 0;
    };
    // One direction of a texture: texel i is the buffer's lo + i, or (i & mask) | lo.
    struct Axis {
        u32 lo = 0, n = 0, mask = 0;
        bool masked = false;
    };
    struct Texels {
        u32 psm = 0, bp = 0, bw = 0, cpsm = 0, csa = 0, ta0 = 0, ta1 = 0;
        bool aem = false;
        Axis x, y;
    };
    struct Key {
        u64 a = 0, b = 0, c = 0, d = 0;
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const {
            u64 h = (k.a ^ k.b * 0x9E3779B97F4A7C15ull ^ k.c ^ k.d * 0xC2B2AE3D27D4EB4Full) * 0x9FB21C651E98DF25ull;
            return static_cast<std::size_t>(h ^ h >> 32);
        }
    };
    struct Texture {
        Image image;
        u32 bytes = 0, used = 0;  // the picture it was last used in
        u32 least = 0, most = 255;  // of its alpha
    };
    struct Content {
        u64 hash = 0;
        u32 generation = 0;
    };
    struct Clut {
        u64 hash = 0;
        u32 generation = 0;
        std::array<u16, 512> entries{};
    };
    struct Plan {
        State pass[2];
        u32 passes = 0;  // 0: nothing to draw
        Target* target = nullptr;
        bool operator==(const Plan&) const = default;
        bool solid() const;  // of what it draws the nearest stays, in whatever order
    };
    // Triangles that wait to be drawn together.
    struct Batch {
        Plan plan;
        bool solid = false;
        vec::F4 low, high;  // what they reach: x and y in the GS's pixels, and z
        std::vector<u16> corners;
    };
    static constexpr u32 kOpen = 16;
    enum Odd : unsigned { kBlend, kPabe, kMask, kReadAs, kClip, kPoints, kNoRoom, kLocal, kOdds };

    void settle(const p3fes::gs::GsRegs& regs);
    // `opaque`: every vertex has an alpha of 128, the GS's one.
    bool take(bool opaque);
    Plan plan(const p3fes::gs::detail::DrawState& ds, bool opaque);
    bool texture(const p3fes::gs::detail::DrawState& ds, State& s, Constants& k, u32& least, u32& most);
    void blend(const p3fes::gs::detail::DrawState& ds, State& s, bool opaque);
    void make_room(u32 vertices, u32 corners);
    void add(vec::F4 low, vec::F4 high, const u16* corners, u32 n);
    Target* target(u32 base, u32 bw, u32 psm, u32 rows);
    u32 depth(u32 base, const Target& t);
    bool resident(Target& t);
    void evict(Target& t);
    u32 tiles(u32 n, bool high = false);
    void restore(Target& t);
    void lose(Target& t);
    void settle_drawn(u32 first, u32 last);
    const Image& copy_of(Target& t);
    const Image& alpha_of(Target& t);
    void quad(const State& s, const float at[4], const float uv[4], u32 colour, float z = 0, float fog = 1);

    void settle_clut();
    u64 clut_hash(const Texels& t);
    const Texture* find(const Texels& t);
    bool make_image(Image& out, u32 w, u32 h);
    std::pair<u32, u32> decode(const Texels& t, const Image& out);  // the least and most alpha there is
    u64 hash_content(const Texels& t) const;
    u32 newest(const Texels& t) const;
    void forget(u32 older_than);
    void odd(Odd what, const p3fes::gs::detail::DrawState& ds);

    p3fes::gs::GsCore& core_;
    Device& dev_;
    std::function<void(const std::string&)> log_;
    const u32 texture_limit_;
    const u32 scale_, band_, display_tile_;  // the picture for the screen is made `band_` rows at a time, in the tiles from there
    const Target* hold_ = nullptr;           // keeps its tiles, whoever needs some

    p3fes::gs::detail::DrawState ds_;
    u64 generation_ = 0;  // of the GS's registers, as ds_ has them
    bool recheck_ = true;
    Plan plan_;  // for ds_ and what is drawn with it now
    enum class For : u8 { Nothing, Any, Opaque } planned_ = For::Nothing;
    bool mixed_ = false;  // not all that was drawn with ds_ was opaque
    float z_scale_ = 1;
    s32 clip_[4] = {};  // of plan_, in sixteenths: x0, y0, x1, y1

    Device::Room room_;
    u32 vertices_ = 0, indices_ = 0;  // taken of it
    std::array<Batch, kOpen> open_;   // in the order they are to be drawn, all on one target
    u32 waiting_ = 0;                 // how many
    u32 corners_ = 0;                 // theirs
    s32 mine_ = -1;                   // the last of them that has plan_

    std::vector<vec::F4> look_;  // a mesh's vertices for the GPU
    std::vector<u16> place_, list_;  // where each lies in room_, and the corners of what is seen

    std::list<Target> targets_;
    std::vector<Depth> depths_;
    u64 serial_ = 0;

    std::array<u32, 512> page_{};  // when each page of local memory was last uploaded to
    u32 uploads_ = 1;
    std::unordered_map<Key, Content, KeyHash> contents_;
    std::unordered_map<Key, Texture, KeyHash> textures_;
    std::unordered_map<Key, Clut, KeyHash> cluts_;
    u32 texture_bytes_ = 0, picture_ = 1;

    bool clut_waits_ = false;
    u64 clut_tex0_ = 0, clut_reg_ = 0;
    std::array<u16, 512> clut_{};
    u64 last_hash_ = 0;
    s32 last_csa_ = -1;  // what last_hash_ is of: these sixteen entries, -2 all, -1 nothing

    struct Counts {
        u32 joined = 0, solid = 0, vertices = 0;
        u32 pictures = 0, batches = 0, triangles = 0, decoded = 0, texels = 0, copies = 0, restored = 0, lost = 0, local = 0, back = 0, odd[kOdds] = {};
    } n_;
    unsigned said_[kOdds] = {};
};

} // namespace p3fes360::gpu
