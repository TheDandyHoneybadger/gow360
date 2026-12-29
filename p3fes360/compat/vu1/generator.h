// Part of the class that writes a VU1 program as C++ (prepare.py puts it into the decomp's generator): which blocks a
// function goes on through, which registers matter where, and what is written when a block is left.

// ---- loops ----
// By the label a function starts at: the pairs whose labels it goes on through, and the branches it follows to their targets.
struct Plan {
    std::set<u32> follow, take;
};
std::map<u32, Plan> plans;
static constexpr u32 kMaxLoop = 192;  // pairs
static constexpr u32 kShort = 8;      // a block so short is repeated rather than gone to

// The shortest way from each label back to itself. The shortest loops get theirs first; all together may be three times
// the program's size.
void plan_loops() {
    struct Way {
        u32 pairs, top;
        Plan plan;
    };
    std::vector<Way> ways;
    std::set<u32> tops;
    for (u32 k = 0; k < p.n; ++k)
        if (!traps(p.d[k]) && is_br(p.d[k]) && !is_jump_register(p.d[k].lower.op) && delay_ok(k))
            if (const u32 to = branch_target(p.d[k].lower, k * 8u) >> 3; to <= k) tops.insert(to);
    for (const u32 top : tops) {
        std::vector<u32> far(p.n, ~0u), from(p.n, 0);
        std::vector<bool> taken(p.n);
        std::priority_queue<std::pair<u32, u32>, std::vector<std::pair<u32, u32>>, std::greater<>> next;
        u32 last = ~0u, best = kMaxLoop + 1;
        const auto reach = [&](u32 at, u32 to, u32 pairs, bool by_branch) {
            if (to == top) {
                if (pairs < best) best = pairs, last = at;
            } else if (to < p.n && pairs < far[to]) {
                far[to] = pairs, from[to] = at, taken[to] = by_branch;
                next.push({pairs, to});
            }
        };
        far[top] = 0;
        next.push({0, top});
        while (!next.empty()) {
            const auto [pairs, k] = next.top();
            next.pop();
            if (pairs != far[k] || pairs >= best) continue;
            const DecodedPair& d = p.d[k];
            if (traps(d) || d.e) continue;
            if (!is_br(d)) {
                reach(k, k + 1, pairs + 1, false);
                continue;
            }
            if (!delay_ok(k) || is_jump_register(d.lower.op) || d.lower.op == LowerOp::BAL) continue;
            reach(k, branch_target(d.lower, k * 8u) >> 3, pairs + 2, true);
            if (!is_unconditional(d.lower.op)) reach(k, k + 2, pairs + 2, false);
        }
        if (last == ~0u) continue;
        Way way{best, top, {}};
        for (u32 k = last; k != top; k = from[k]) {
            way.plan.follow.insert(k);
            if (taken[k] && !is_unconditional(p.d[from[k]].lower.op)) way.plan.take.insert(from[k]);
        }
        ways.push_back(std::move(way));
    }
    std::stable_sort(ways.begin(), ways.end(), [](const Way& a, const Way& b) { return a.pairs < b.pairs; });
    u32 all = 0;
    for (Way& way : ways) {
        if (all + way.pairs > 3 * p.n) break;
        all += way.pairs;
        for (const u32 k : way.plan.take)
            if (k + 2 < p.n) labels.insert(k + 2);  // where the function goes if the branch is not taken
        plans[way.top] = std::move(way.plan);
    }
    close_labels();
}

std::set<u32> inside;    // the labels passed by the function being written
std::vector<u32> trace;  // the nodes of its pairs
u32 length = 1;          // how many the dry run wrote
bool go_on(u32 k) {
    if (k >= p.n || !label(k) || inside.count(k)) return false;
    const auto plan = plans.find(cur);
    const bool planned = plan != plans.end() && plan->second.follow.count(k);
    if (!planned && (seglen(k) > kShort || trace.size() > kMaxLoop)) return false;
    inside.insert(k);
    return true;
}
bool takes(u32 branch, u32 target) {
    const auto plan = plans.find(cur);
    return plan != plans.end() && plan->second.take.count(branch) && target != cur && label(branch + 2) && go_on(target);
}

// ---- what a later pair can read ----
// By lane: VF00 to VF31 and ACC, x first. Then the integer registers, the clip flags, the last result that set flags, and
// the previous pair's integer write, which a branch looks past.
static constexpr u32 kAcc = 32, kVi = 33 * 4, kClip = kVi + 16, kMac = kClip + 1, kWas = kClip + 2;
using Live = std::bitset<kWas + 1>;
std::vector<Live> live_in, live_out;

static Live lanes(u32 reg, u32 dest) {  // dest as in an instruction: x is 8
    Live r;
    for (u32 l = 0; l < 4; ++l)
        if (dest & (8u >> l)) r.set(reg * 4 + l);
    return r;
}
static Live lane_of(u32 reg, u32 l) { return lanes(reg, 8u >> (l & 3u)); }
static Live vi_bit(u32 n) {
    Live r;
    r.set(kVi + (n & 15u));
    return r;
}
static bool sees_past(const DecodedPair& d) {  // the previous pair's integer write
    return is_br(d) && !is_unconditional(d.lower.op) && !is_jump_register(d.lower.op);
}

Live before(u32 nd, const Live& after) const {
    const DecodedPair& d = p.d[nd / 3];
    const UpperInsn& u = d.upper;
    const UpperDesc x = describe(u.op);
    Live gen, kill;
    switch (x.kind) {
    case Kind::None: break;
    case Kind::Clip:
        gen |= lanes(u.fs, 14u) | lane_of(u.ft, 3);
        gen.set(kClip);
        break;
    case Kind::Opmula: case Kind::Opmsub:
        gen |= lanes(u.fs, 14u) | lanes(u.ft, 14u);
        if (x.kind == Kind::Opmsub) gen |= lanes(kAcc, 14u);
        kill |= lanes(x.kind == Kind::Opmula ? kAcc : u.fd, 14u);
        break;
    default: {
        const bool to_ft = x.kind == Kind::Itof || x.kind == Kind::Ftoi || x.kind == Kind::Abs;
        gen |= lanes(u.fs, u.dest);
        if (!to_ft && x.src == Src::Vec) gen |= lanes(u.ft, u.dest);
        if (!to_ft && x.src == Src::Bc) gen |= lane_of(u.ft, u.bc);
        if (x.kind == Kind::Madd || x.kind == Kind::Msub) gen |= lanes(kAcc, u.dest);
        kill |= lanes(x.to_acc ? kAcc : to_ft ? u.ft : u.fd, u.dest);
    }
    }
    if (x.flags) kill.set(kMac);
    if (!d.i) {
        const LowerInsn& l = d.lower;
        using L = LowerOp;
        switch (l.op) {
        case L::IADD: case L::ISUB: case L::IAND: case L::IOR: case L::IBEQ: case L::IBNE: case L::ISW: case L::ISWR:
            gen |= vi_bit(l.is) | vi_bit(l.it);
            break;
        case L::IADDI: case L::IADDIU: case L::ISUBIU: case L::JR: case L::IBLTZ: case L::IBGTZ: case L::IBLEZ: case L::IBGEZ:
        case L::ILW: case L::ILWR: case L::FMAND: case L::XGKICK:
            gen |= vi_bit(l.is);
            break;
        case L::MOVE: gen |= lanes(l.is, l.dest), kill |= lanes(l.it, l.dest); break;
        case L::MR32: gen |= lanes(l.is, ((l.dest >> 1) | (l.dest << 3)) & 15u), kill |= lanes(l.it, l.dest); break;
        case L::LQ: case L::LQI: case L::LQD: gen |= vi_bit(l.is), kill |= lanes(l.it, l.dest); break;
        case L::SQ: case L::SQI: case L::SQD: gen |= vi_bit(l.it) | lanes(l.is, l.dest); break;
        case L::MTIR: case L::ERCPR: gen |= lane_of(l.is, l.fsf); break;
        case L::MFIR: gen |= vi_bit(l.is), kill |= lanes(l.it, l.dest); break;
        case L::MFP: kill |= lanes(l.it, l.dest); break;
        case L::DIV: case L::RSQRT: gen |= lane_of(l.is, l.fsf) | lane_of(l.it, l.ftf); break;
        case L::FCSET: kill.set(kClip); break;
        case L::NOP: case L::WAITQ: case L::B: case L::BAL: case L::XTOP: case L::XITOP: case L::FCAND: case L::FCOR: case L::FCGET: break;
        default: gen.set(); break;  // nothing the generator writes comes here
        }
    }
    if (const u32 r = vi_write(d).reg) {
        kill |= vi_bit(r);
        if (after[kWas]) gen |= vi_bit(r);
    }
    kill.set(kWas);
    if (sees_past(d)) gen.set(kWas);
    // FCSET comes before CLIP in a pair: the flags CLIP shifts are then not the earlier ones, which costs a store at most
    return gen | (after & ~kill);
}

void analyse_life() {
    const u32 nodes = static_cast<u32>(succs.size());
    live_in.assign(nodes, Live());
    live_out.assign(nodes, Live());
    for (bool changed = true; changed;) {
        changed = false;
        for (u32 nd = nodes; nd-- > 0;) {
            Live in, after;
            if (!valid(nd) || !executes(nd)) {
                in.set(), after.set();
            } else {
                const Succ& s = succs[nd];
                if (s.unknown || s.nodes.empty()) after.set();
                for (const u32 y : s.nodes) {
                    if (y < nodes) after |= live_in[y];
                    else after.set();
                }
                in = before(nd, after);
            }
            if (in != live_in[nd] || after != live_out[nd]) changed = true;
            live_in[nd] = in, live_out[nd] = after;
        }
    }
}
bool snapshot_at(u32 k) const { return live_in[node(k, kNormal)][kWas]; }
// Nothing reads the lanes of `target` that this pair's upper instruction leaves alone.
bool rest_dead(u32 nd, u32 target, u32 dest) const { return dest != 15u && (live_out[nd] & lanes(target, ~dest & 15u)).none(); }

// ---- results that need no look ----
// An infinity or what is no number stays one in every sum and product it goes into. A result whose lanes all go into such
// before the next look is seen there.
std::vector<bool> quiet_at;
bool covered() const { return trace.size() - 1 < quiet_at.size() && quiet_at[trace.size() - 1]; }
bool fallible(const DecodedPair& d) const {
    const UpperDesc x = describe(d.upper.op);
    if (!x.flags) return false;
    if (x.kind == Kind::Opmula || x.kind == Kind::Opmsub) return true;
    if (x.src != Src::Bc || d.upper.ft != 0) return true;  // else a product with, or a sum with, a constant: see pair_body
    return x.kind == Kind::Madd || x.kind == Kind::Msub || (x.kind == Kind::Add || x.kind == Kind::Sub ? d.upper.bc == 3 : false);
}
void find_covered() {
    quiet_at.assign(trace.size(), false);
    const auto kicks = [&](std::size_t i) { return !p.d[trace[i] / 3].i && p.d[trace[i] / 3].lower.op == LowerOp::XGKICK; };
    for (std::size_t i = 0; i < trace.size() && !(i && kicks(i - 1)); ++i) {
        const DecodedPair& d = p.d[trace[i] / 3];
        if (!fallible(d) || kicks(i)) continue;
        const UpperDesc x = describe(d.upper.op);
        const bool cross = x.kind == Kind::Opmula || x.kind == Kind::Opmsub;
        const u32 reg = x.to_acc || x.kind == Kind::Opmula ? kAcc : d.upper.fd;
        u32 left = cross ? 14u : d.upper.dest;
        if (reg == 0) continue;
        for (std::size_t j = i + 1; left && j < trace.size() && trace[j - 1] % 3 == kNormal; ++j) {
            const DecodedPair& e = p.d[trace[j] / 3];
            const UpperInsn& u = e.upper;
            const UpperDesc y = describe(u.op);
            if (fallible(e) && y.kind != Kind::Opmula && y.kind != Kind::Opmsub) {
                const bool constant = y.src == Src::Bc && u.ft == 0;
                if (u.fs == reg && !(constant && u.bc != 3)) left &= ~u32(u.dest);
                if (y.src == Src::Vec && u.ft == reg) left &= ~u32(u.dest);
                if (y.src == Src::Bc && u.ft == reg && u.dest) left &= ~(8u >> u.bc);
                if ((y.kind == Kind::Madd || y.kind == Kind::Msub) && reg == kAcc) left &= ~u32(u.dest);
            }
            if (!left || kicks(j)) break;
            // overwritten
            const Live rest = lanes(reg, left);
            if ((rest & written(trace[j])).any()) break;
        }
        quiet_at[i] = left == 0;
    }
}
Live written(u32 nd) const {
    const DecodedPair& d = p.d[nd / 3];
    const UpperInsn& u = d.upper;
    const UpperDesc x = describe(u.op);
    Live r;
    if (x.kind == Kind::Opmula) r |= lanes(kAcc, 14u);
    else if (x.kind == Kind::Opmsub) r |= lanes(u.fd, 14u);
    else if (x.kind != Kind::None && x.kind != Kind::Clip)
        r |= lanes(x.to_acc ? kAcc : x.kind == Kind::Itof || x.kind == Kind::Ftoi || x.kind == Kind::Abs ? u.ft : u.fd, u.dest);
    if (d.i) return r;
    switch (d.lower.op) {
    case LowerOp::MOVE: case LowerOp::MR32: case LowerOp::LQ: case LowerOp::LQI: case LowerOp::LQD: case LowerOp::MFIR: case LowerOp::MFP:
        return r | lanes(d.lower.it, d.lower.dest);
    default: return r;
    }
}

// ---- loading ----
u32 vf_have = 0, vi_have = 0;  // registers whose local holds their value here
std::string loads;             // what the pair being written still has to begin with
void need_vf(u32 n) {
    if ((vf_have >> n) & 1u) return;
    vf_have |= 1u << n;
    loads += "    f" + std::to_string(n) + " = ld(s.vf[" + std::to_string(n) + "]);\n";
}
void need_vi(u32 n) {
    if ((vi_have >> n) & 1u) return;
    vi_have |= 1u << n;
    loads += "    i" + std::to_string(n) + " = s.vi[" + std::to_string(n) + "];\n";
}
// Around a loop go the registers its next round reads, except those it never writes if there are too many. At its top the
// state holds every register, too.
bool loops_here = false;
u32 at_top_vf() const {
    if (!loops_here) return 0;
    u32 r = 0;
    for (u32 n = 1; n < 32; ++n)
        if ((live_in[node(cur, kNormal)] & lanes(n, 15u)).any()) r |= 1u << n;
    r &= full.vf_used;
    return std::popcount(full.vf_used) <= 22 ? r : r & full.vf_w;
}
u32 at_top_vi() const {
    if (!loops_here) return 0;
    u32 r = 0;
    for (u32 n = 1; n < 16; ++n)
        if (live_in[node(cur, kNormal)][kVi + n]) r |= 1u << n;
    return r & full.vi_used;
}

// ---- leaving ----
// Writes back what the function changed; with `live`, only what is read from there on. (A test that stops programs in the
// middle wants everything: `limited`.)
std::string sync(const Live* live = nullptr) const {
    const Fp& f = sofar;
    std::string kept, dead;
    const auto put = [&](bool wanted, const std::string& text) { (wanted ? kept : dead) += text; };
    if (f.q_used) kept += "c.qs = q; ";
    for (u32 n = 1; n < 32; ++n)
        if ((f.vf_w >> n) & 1u) put(!live || (*live & lanes(n, 15u)).any(), "st(s.vf[" + std::to_string(n) + "], f" + std::to_string(n) + "); ");
    if (f.acc_w) put(!live || (*live & lanes(kAcc, 15u)).any(), "st(s.acc, fa); ");
    for (u32 n = 1; n < 16; ++n)
        if ((f.vi_w >> n) & 1u) put(!live || (*live)[kVi + n], "s.vi[" + std::to_string(n) + "] = static_cast<u16>(i" + std::to_string(n) + "); ");
    if (f.cl_w) put(!live || (*live)[kClip], "s.clip = cl; ");
    if (f.mac_w) put(!live || (*live)[kMac], "c.mlv = mlv; c.mld = mld; c.wm = true; ");
    return kLook + kept + (dead.empty() ? "" : "if (limited(c)) { " + dead + "} ");
}
static constexpr const char* kSave = "c.t = t; c.pw = pw; c.pv = pv; c.pl = pl; c.steps = steps;";
std::string save_for(u32 k) const {
    return std::string("c.t = t; c.steps = steps; ") + (snapshot_at(k) ? "" : "if (limited(c)) ") + "{ c.pw = pw; c.pv = pv; c.pl = pl; }";
}
std::string goto_pair(u32 k) const {
    if (k >= p.n || !label(k)) return bail(k, hex((k * 8u + 8u) & kMicroMask) + "u", false);
    const std::string block = "blk_" + va8(p.code_va) + "_" + std::to_string(k);
    return "{ " + sync(&live_in[node(k, kNormal)]) + save_for(k) + " P3FES_VU1_GO(" + block + ", " + std::to_string(k) + "u); }";
}
std::string goto_or_loop(u32 k) {  // a branch to the function's own top stays in it
    if (k != cur) return goto_pair(k);
    loop = true;
    return "{ if (steps + " + std::to_string(length) + "u > c.limit) " + bail(cur, hex(cur * 8u + 8u) + "u", false) + " " +
           sync(&live_in[node(k, kNormal)]) + save_for(k) + " g.begin(s, c.i); goto top; }";
}
