// RenderWare's meshes without VU1: what its common programs compute ("g3": plain and skinned geometry, lit, projected,
// culled and clipped), four vertices at a time. A batch in VU1's memory becomes triangles for the GPU; the program, its
// GIF packet and the GS's vertex queue are passed over. What a batch holds and what the programs make of it is described
// in the decomp's docs/ANALYSIS/31_native_renderer.md; what is not covered here still runs on VU1.
#pragma once

#include "p3fes/gs/vif1.h"
#include "p3fes/vu1/vu1_interp.h"

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace p3fes360 {

using p3fes::s32;
using p3fes::u16;
using p3fes::u32;
using p3fes::u64;
using p3fes::u8;

// A vertex as the GS would take it from the packet: x and y in sixteenths, z and fog; the colour as 0xAABBGGRR; s, t, q.
struct alignas(16) MeshVertex {
    s32 place[4];
    u32 color;
    float s, t, q;
};

struct Mesh {
    static constexpr u32 kMost = 256;  // vertices of a batch
    u32 prim = 0;                      // for the GS's PRIM register
    bool fogged = false;               // the packet's vertices bring their own fog
    u32 vertices = 0;
    std::vector<MeshVertex> v = std::vector<MeshVertex>(kMost + 4);
    std::vector<u16> corners;  // three to a triangle
};

enum class MeshProgram : u8 { None, Plain, Skinned, SkinnedFlat };  // the last: a parallel projection (shadows)

struct MeshLayout {
    u32 code;          // the program's address in the game's file
    u32 start, end;    // bytes: where a batch starts, and where MSCNT goes on
    u32 buffer[2];     // where packets are put, by turns
    u16 goes_on[10];   // pairs: the output part for each kind of batch
};
const MeshLayout& mesh_layout(MeshProgram p);

struct MeshWork;  // room to work in
std::unique_ptr<MeshWork, void (*)(MeshWork*)> mesh_work();

// The part of the program before its first batch (MSCAL 0).
void mesh_begin(MeshProgram p, p3fes::vu1::VU1State& s);
// The batch at TOP. False: not one for here, and `out` holds nothing.
bool mesh_batch(MeshProgram p, const p3fes::vu1::VU1State& s, MeshWork& work, Mesh& out);
// The same in two steps, of which only the first needs VU1: the second can be done elsewhere, and can fail only where
// mesh_may_refuse. It uses the job up.
struct MeshJob;
bool mesh_fetch(MeshProgram p, const p3fes::vu1::VU1State& s, MeshJob& job);
bool mesh_may_refuse(const MeshJob& job);
bool mesh_finish(MeshJob& job, MeshWork& work, Mesh& out);
// What later runs of the program read of what this one left.
void mesh_end(MeshProgram p, p3fes::vu1::VU1State& s);

// Between VIF1 and VU1: draws the batches it can. `emit` runs its argument on the GS's thread, in the order of the drawing.
class Meshes final : public p3fes::gs::IVuRunHook {
public:
    using Draw = std::function<void(const Mesh&)>;
    using Emit = std::function<void(std::function<void()>)>;
    Meshes(Draw draw, Emit emit);
    ~Meshes() override;
    bool run(const p3fes::gs::VuRunInfo& r, p3fes::vu1::VU1Interpreter& vu) override;
    std::string report();  // since the last

private:
    MeshProgram resident(const p3fes::vu1::MicroMemory& m);
    std::unique_ptr<MeshJob> take();
    void give(MeshJob* job);

    Draw draw_;
    Emit emit_;
    decltype(mesh_work()) work_ = mesh_work();  // the GS's thread's, as is the next
    Mesh mesh_;
    u64 generation_ = 0;
    MeshProgram program_ = MeshProgram::None;
    std::mutex m_;
    std::condition_variable room_;
    static constexpr u32 kMostOut = 1024;  // some 5 KB each
    u32 out_ = 0;
    std::vector<std::unique_ptr<MeshJob>> free_;
    u32 drawn_ = 0, triangles_ = 0, left_ = 0;  // for the log, which may read them a moment old
};

} // namespace p3fes360
