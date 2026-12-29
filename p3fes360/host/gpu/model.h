// The GPU of device.h in plain C++, a pixel at a time: slow, and only as exact as the maths the shaders do. What it
// draws tells whether the renderer asks for the right things; what a real GPU makes of them is another matter.
#pragma once
#include "device.h"

#include <map>
#include <vector>

namespace p3fes360::gpu {

class Model final : public Device {
public:
    Model();
    bool new_image(Image& out, u32 w, u32 h) override;
    void filled(const Image&) override {}
    bool new_copy(Image& out, u32 w, u32 h) override { return new_image(out, (w + 31) & ~31u, h); }
    void drop(const Image& i) override { images_.erase(i.id); }
    void settle() override {}
    Room room() override;
    void written(u32 vertices, u32 indices) override;
    void draw(const State& s, u32 first, u32 count) override;
    void copy_out(const Surface& from, const Image& to) override;
    void show(const Surface& from, u32 y, bool last) override;

    // A pixel of a surface as 0xAABBGGRR, the alpha doubled as the renderer keeps it.
    u32 pixel(const Surface& s, u32 x, u32 y) const { return color_[place(s.color, s.w, x, y)]; }
    // The last picture shown, 0xAABBGGRR.
    std::vector<u32> shown;
    u64 draws = 0, triangles = 0, copies = 0, pictures = 0, vertices = 0;
    u64 pixels = 0, asked = 0;  // that went through the shader; of those, under one that may refuse them
    std::size_t images() const { return images_.size(); }

private:
    struct Stored {
        Image image;
        std::vector<u32> texels;
    };
    static u32 place(u32 tile, u32 w, u32 x, u32 y) {
        return (tile + y / 16 * ((w + 79) / 80) + x / 80) % kTiles * 1280 + y % 16 * 80 + x % 80;
    }
    void triangle(const State& s, const Stored* t, const Stored* under, const u32* const corners[3]);

    std::vector<u32> color_, vertices_;
    std::vector<u16> indices_;
    u32 written_ = 0;
    std::vector<float> depth_;
    std::map<u32, Stored> images_;
    u32 next_ = 1;
};

} // namespace p3fes360::gpu
