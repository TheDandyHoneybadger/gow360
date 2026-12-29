// What the GS renderer (renderer.h) asks of a GPU like the Xenos: 32-bit colour and 24-bit depth in 10 MiB of eDRAM,
// drawn into by blended triangles and copied out to memory to be read as textures. host/xenon/xenos.cpp is the
// console's; model.cpp one in plain C++, for the tests and the PC.
#pragma once
#include <cstdint>

namespace p3fes360::gpu {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using s32 = std::int32_t;
using u64 = std::uint64_t;

inline constexpr u32 kTiles = 2048;  // of eDRAM, 80 by 16 pixels each
constexpr u32 tiles_of(u32 w, u32 h) { return (w + 79) / 80 * ((h + 15) / 16); }
inline constexpr u32 kDisplayW = 1280, kDisplayH = 720;

// Where drawing goes: the tiles its colour and its depth start at. `scale` of its pixels, each way, are one of what
// is drawn: a vertex at x lies at x * scale.
struct Surface {
    u16 w = 0, h = 0, color = 0, depth = 0, scale = 1;
    bool operator==(const Surface&) const = default;
};

// A texture: words 0xRRGGBBAA, `pitch` of them from one row to the next. One that surfaces are copied into has the
// GPU's own layout and no `texels`.
struct Image {
    u32 id = 0;  // 0: none
    u32 w = 0, h = 0, pitch = 0;
    volatile u32* texels = nullptr;
};

enum class Factor : u8 { Zero, One, SrcAlpha, InvSrcAlpha, DstAlpha, InvDstAlpha, Const, InvConst };
enum class Op : u8 { Add, SrcMinusDst, DstMinusSrc };
enum class Compare : u8 { Always, GreaterEqual, Greater };

// The numbers the shaders take (shaders/gs.frag), four to a register.
struct Constants {
    float uv_scale[2] = {1, 1}, uv_offset[2] = {0, 0};
    float uv_low[2] = {-1e6f, -1e6f}, uv_high[2] = {1e6f, 1e6f};
    // Colour: the texel times the vertex's (modulate 1) or alone (0), plus `highlight` of the vertex's alpha. A
    // texel's alpha in 128ths is alpha_scale * a + alpha_offset.
    float modulate = 0, highlight = 0, alpha_scale = 0, alpha_offset = 0;
    float alpha_both = 0, alpha_texel = 0, alpha_vertex = 1;  // the pixel's alpha, in 128ths
    float under_sign = 1;  // with State::under: drawn where its alpha is 1 (1) or where it is less (-1)
    float fog[3] = {};
    float textured = 0;  // with State::under, whether there is a texture beside it
    float test_low = -1, test_high = 1000, test_sign = 1, pad2 = 0;  // drawn where (a - low) * (high - a) * sign >= 0
    float premultiply[2] = {0, 1};  // the colour times a * [0] + [1]
    float out_alpha[2] = {1, 0};    // the alpha written: a * [0] + [1]
    bool tests() const { return test_low != -1 || test_high != 1000 || test_sign != 1; }
    // The texel times the vertex's colour, wherever the texture is read and whatever comes of it.
    bool usual() const {
        return !tests() && modulate == 1 && highlight == 0 && alpha_texel == 0 && uv_low[0] == -1e6f && uv_low[1] == -1e6f && uv_high[0] == 1e6f && uv_high[1] == 1e6f;
    }
    bool operator==(const Constants&) const = default;
};
static_assert(sizeof(Constants) % 16 == 0);

struct State {
    Surface to;
    u32 image = 0;
    u32 under = 0;  // a copy of what is drawn on, whose alpha says where to draw; 0: everywhere
    bool mean = false;  // the image alone, the mean of four readings test_low across and test_high down around each place
    bool wrap_u = false, wrap_v = false, linear = false;
    bool depth_test = false, depth_write = false;
    Compare compare = Compare::Always;
    Factor src = Factor::One, dst = Factor::Zero;
    Op op = Op::Add;
    float constant = 0;
    u8 mask = 15;  // red 1, green 2, blue 4, alpha 8
    u16 x = 0, y = 0, w = 0, h = 0;  // the scissor
    Constants k;
    bool operator==(const State&) const = default;
};

// A vertex, as words: x, y, z and fog (floats), the colour 0xAABBGGRR, and s, t and q (floats). x and y times the
// surface's scale are its pixels, a pixel's sample at its whole coordinates; z runs from 0 to 1.
inline constexpr u32 kVertexWords = 8;

class Device {
public:
    virtual ~Device() = default;
    // Memory for a texture the caller fills through `texels`, then says so by filled(). False: there is no more.
    virtual bool new_image(Image& out, u32 w, u32 h) = 0;
    virtual void filled(const Image& i) = 0;
    // One for copy_out; its width a multiple of 32.
    virtual bool new_copy(Image& out, u32 w, u32 h) = 0;
    // Its memory comes back once the draws asked for so far are done.
    virtual void drop(const Image& i) = 0;
    // Waits for what was dropped to come back.
    virtual void settle() = 0;
    // Fresh memory for vertices and for the indices of triangles' corners among them; starts on 16 bytes.
    struct Room {
        volatile u32* vertices = nullptr;
        volatile u16* indices = nullptr;
        u32 vertex_room = 0, index_room = 0;  // at least 2048 and 6144
    };
    virtual Room room() = 0;
    // What the draws to come read is there: so many vertices and indices from the room's start on.
    virtual void written(u32 vertices, u32 indices) = 0;
    // A list of triangles, by `count` indices from the room's `first` on, a multiple of 8.
    virtual void draw(const State& s, u32 first, u32 count) = 0;
    // That is all for now: for who measures when the GPU is out of work.
    virtual void rest() {}
    // The surface's colour into an image of its size from new_copy.
    virtual void copy_out(const Surface& from, const Image& to) = 0;
    // The surface, kDisplayW wide, is rows `y` on of the next picture on the screen; `last`: which is whole now. The
    // rows come in order, 32 or a multiple at a time but for the last.
    virtual void show(const Surface& from, u32 y, bool last) = 0;
};

} // namespace p3fes360::gpu
