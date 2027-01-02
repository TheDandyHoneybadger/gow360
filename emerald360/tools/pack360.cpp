// pack360: converts superdream's expanded Emerald graphics pack (little-endian, 20-byte Metal vertices, PNG) into
// what the Xbox 360 draws: big-endian vertices and 16-bit indices, meshes reduced to what 720p shows, DXT textures.
//   pack360 <expanded pack folder> <output folder> [map ids in decimal...]
// The formats are in ../FORMATO.md. Everything read here is the pack's data; nothing of the cartridge goes in or out.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "meshoptimizer.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#define STB_DXT_IMPLEMENTATION
#include "stb_dxt.h"
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "stb_image_resize2.h"

namespace fs = std::filesystem;
using std::string;
using std::vector;

// ---- a small JSON reader ----------------------------------------------------------------------------------------

struct Json {
	enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
	double number = 0;
	string text;
	vector<Json> items;
	vector<std::pair<string, Json>> fields;
	const Json &operator[](const char *key) const
	{
		static const Json none;
		for (const auto &f : fields)
			if (f.first == key)
				return f.second;
		return none;
	}
	bool has(const char *key) const { return (*this)[key].kind != Null; }
	int integer(int fallback = 0) const { return kind == Number || kind == Bool ? (int)number : fallback; }
	float real(float fallback = 0) const { return kind == Number ? (float)number : fallback; }
};

struct JsonReader {
	const char *p, *end;
	[[noreturn]] void bad() { throw std::runtime_error("bad JSON"); }
	void space()
	{
		while (p < end && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r'))
			p++;
	}
	string quoted()
	{
		string s;
		for (p++; p < end && *p != '"'; p++) {
			if (*p != '\\') {
				s += *p;
				continue;
			}
			if (++p >= end)
				bad();
			if (*p == 'u') {
				if (end - p < 5)
					bad();
				p += 4, s += '?';
			} else
				s += *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
		}
		if (p >= end)
			bad();
		p++;
		return s;
	}
	Json value()
	{
		space();
		if (p >= end)
			bad();
		Json j;
		if (*p == '{' || *p == '[') {
			const char close = *p == '{' ? '}' : ']';
			j.kind = *p == '{' ? Json::Object : Json::Array;
			p++;
			for (space(); p < end && *p != close; space()) {
				if (*p == ',') {
					p++;
					continue;
				}
				if (close == '}') {
					if (*p != '"')
						bad();
					string key = quoted();
					space();
					if (p >= end || *p++ != ':')
						bad();
					Json v = value();
					j.fields.emplace_back(std::move(key), std::move(v));
				} else
					j.items.push_back(value());
			}
			if (p >= end)
				bad();
			p++;
		} else if (*p == '"') {
			j.kind = Json::String;
			j.text = quoted();
		} else if (*p == 't' || *p == 'f' || *p == 'n') {
			j.kind = *p == 'n' ? Json::Null : Json::Bool;
			j.number = *p == 't';
			p += *p == 'f' ? 5 : 4;
		} else {
			char *after;
			j.kind = Json::Number;
			j.number = strtod(p, &after);
			if (after == p)
				bad();
			p = after;
		}
		return j;
	}
};

static vector<uint8_t> read_file(const fs::path &path)
{
	std::ifstream f(path, std::ios::binary | std::ios::ate);
	if (!f)
		throw std::runtime_error("cannot read " + path.string());
	vector<uint8_t> data((size_t)f.tellg());
	f.seekg(0);
	f.read((char *)data.data(), (std::streamsize)data.size());
	return data;
}

static Json read_json(const fs::path &path)
{
	vector<uint8_t> data = read_file(path);
	data.push_back(0);  // strtod stops here
	JsonReader r{ (const char *)data.data(), (const char *)data.data() + data.size() - 1 };
	return r.value();
}

// ---- big-endian output ------------------------------------------------------------------------------------------

struct Out {
	vector<uint8_t> bytes;
	void u8(uint8_t v) { bytes.push_back(v); }
	void u16(uint16_t v) { u8(v >> 8), u8((uint8_t)v); }
	void u32(uint32_t v) { u16(v >> 16), u16((uint16_t)v); }
	void f32(float v)
	{
		uint32_t w;
		memcpy(&w, &v, 4);
		u32(w);
	}
	void put32(size_t at, uint32_t v)
	{
		for (int i = 0; i < 4; i++)
			bytes[at + i] = (uint8_t)(v >> (24 - 8 * i));
	}
	void align(size_t n)
	{
		while (bytes.size() % n)
			u8(0);
	}
	void save(const fs::path &path) const
	{
		std::ofstream f(path, std::ios::binary);
		f.write((const char *)bytes.data(), (std::streamsize)bytes.size());
		if (!f)
			throw std::runtime_error("cannot write " + path.string());
	}
};

static constexpr uint32_t tag(const char (&s)[5])
{
	return (uint32_t)s[0] << 24 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 8 | (uint32_t)s[3];
}

// ---- meshes -----------------------------------------------------------------------------------------------------

// The pack's vertex (superdream's FORMAT.md): position in 1/768, UV in 1/1024, normal biased by 128, square-root colour.
struct Vertex {
	int16_t x, y, z, u, v;
	uint8_t nx, ny, nz, wind, r, g, b, tree;
	uint16_t base;
};
static_assert(sizeof(Vertex) == 20);

static constexpr float UNIT = 1.0f / 768;

struct Mesh {
	vector<Vertex> vertices;
	vector<uint32_t> indices;
};

// How much a reduction may change, in tiles: a pixel at the hero's distance is 0.015.
struct Detail {
	float error;
	float per_area;  // the most triangles for each square tile: the mesh's box from above, plus half its sides
	size_t least;
	float colour = 0.075f;  // how far a colour may go, 1 a full one, before it counts as much as error does
};
// The console draws some 350 square tiles a frame, twice with the shadows, so each kind of scenery has its budget.
struct Budget {
	Detail fine, rough;
	bool loose;   // made of loose pieces: leaves, petals, blades. Past the budget pieces go, and the rest grow.
	bool rooted;  // pieces grow from where they stand
};
static const Budget SCENERY = { { 0.028f, 190, 48 }, { 0.070f, 44, 16 }, false, false };
// Low mounds lie half under the plain ground, so where they come out of it shows every bit of error;
// paths are painted on it in its colours alone.
static const Budget GROUND = { { 0.006f, 200, 48, 0.018f }, { 0.025f, 48, 16, 0.03f }, false, false };
static const Budget LEAVES = { { 0.030f, 42, 48 }, { 0.070f, 14, 24 }, true, false };
static const Budget WOOD = { { 0.030f, 16, 48 }, { 0.080f, 5, 16 }, false, false };
static const Budget FLORA = { { 0.022f, 110, 32 }, { 0.050f, 36, 12 }, true, true };
static const Budget BLADES = { { 0.015f, 80, 24 }, { 0.030f, 26, 8 }, true, true };

static const Budget &budget(uint32_t material, uint32_t tex)
{
	switch (material) {
	case 1:
	case 7:
	case 10: return GROUND;
	case 2: return LEAVES;
	case 5: return tex ? FLORA : WOOD;
	case 6: return BLADES;
	default: return SCENERY;
	}
}

// Rounds what no one sees (normals to 4 degrees, colours to 2%) and clears what isn't drawn, so more vertices are one.
static void settle(vector<Vertex> &vertices, uint32_t material, uint32_t tex)
{
	const bool plain = tex == 0 && material <= 7;
	for (Vertex &v : vertices) {
		for (uint8_t *n : { &v.nx, &v.ny, &v.nz })
			*n = (uint8_t)std::clamp((*n - 128 + (*n >= 128 ? 4 : -4)) / 8 * 8 + 128, 1, 255);
		for (uint8_t *k : { &v.r, &v.g, &v.b })
			*k = (uint8_t)std::min(255, (*k + 2) / 4 * 4);
		if (plain)
			v.u = v.v = 0;
		if (material == 0)
			v.wind = 0, v.base = 0;
	}
}

static vector<uint32_t> weld(vector<Vertex> &vertices, const vector<uint32_t> &indices)
{
	vector<uint32_t> remap(vertices.size());
	const size_t n =
		meshopt_generateVertexRemap(remap.data(), indices.data(), indices.size(), vertices.data(), vertices.size(), 20);
	vector<Vertex> packed(n);
	vector<uint32_t> out(indices.size());
	meshopt_remapVertexBuffer(packed.data(), vertices.data(), vertices.size(), 20, remap.data());
	meshopt_remapIndexBuffer(out.data(), indices.data(), indices.size(), remap.data());
	vertices.swap(packed);
	return out;
}

// extra: more positions of each vertex, 3 floats each, that the reduction must also keep (a person's other poses).
// The pieces of a mesh that no edge joins, each by the vertex it's known by.
static std::map<uint32_t, vector<uint32_t>> split(const vector<Vertex> &v, const vector<uint32_t> &indices)
{
	vector<float> position(v.size() * 3);
	for (size_t i = 0; i < v.size(); i++)
		position[i * 3] = v[i].x, position[i * 3 + 1] = v[i].y, position[i * 3 + 2] = v[i].z;
	vector<uint32_t> same(v.size()), parent(v.size());
	meshopt_generateVertexRemap(same.data(), nullptr, v.size(), position.data(), v.size(), 12);
	for (size_t i = 0; i < v.size(); i++)
		parent[i] = (uint32_t)i;
	const auto root = [&](uint32_t i) {
		while (parent[i] != i)
			i = parent[i] = parent[parent[i]];
		return i;
	};
	for (size_t i = 0; i < indices.size(); i += 3) {
		const uint32_t a = root(same[indices[i]]), b = root(same[indices[i + 1]]);
		parent[b] = a;
		parent[root(same[indices[i + 2]])] = a;
	}
	std::map<uint32_t, vector<uint32_t>> loose;
	for (size_t i = 0; i < indices.size(); i += 3) {
		auto &piece = loose[root(same[indices[i]])];
		piece.insert(piece.end(), &indices[i], &indices[i] + 3);
	}
	return loose;
}

// A house is hundreds of loose pieces: tiles, beams, panes. Reducing them together eats the small ones whole, so each
// gets its share of the triangles, by its size, and only those too small to see go.
static vector<uint32_t> reduce_each(
	const vector<Vertex> &v, const std::map<uint32_t, vector<uint32_t>> &loose, float scale, const Detail &d, size_t target)
{
	struct Part {
		const vector<uint32_t> *piece;
		float across, share;
	};
	vector<Part> parts;
	float shares = 0;
	for (const auto &l : loose) {
		float low[3] = { 1e9f, 1e9f, 1e9f }, high[3] = { -1e9f, -1e9f, -1e9f };
		for (uint32_t i : l.second) {
			const float at[3] = { v[i].x * UNIT, v[i].y * UNIT, v[i].z * UNIT };
			for (int k = 0; k < 3; k++)
				low[k] = std::min(low[k], at[k]), high[k] = std::max(high[k], at[k]);
		}
		const float across = scale * std::hypot(high[0] - low[0], high[1] - low[1], high[2] - low[2]);
		if (across < d.error * 2)
			continue;
		parts.push_back({ &l.second, across, std::sqrt(across) });
		shares += parts.back().share;
	}
	vector<uint32_t> out;
	for (const Part &p : parts) {
		std::map<uint32_t, uint32_t> local;
		vector<uint32_t> global, indices;
		for (uint32_t i : *p.piece) {
			const auto at = local.emplace(i, (uint32_t)global.size());
			if (at.second)
				global.push_back(i);
			indices.push_back(at.first->second);
		}
		const size_t most = std::max<size_t>(10, (size_t)((float)target / 3 * p.share / shares)) * 3;
		vector<float> position, attributes;
		for (uint32_t i : global) {
			for (float f : { v[i].x * UNIT, v[i].y * UNIT, v[i].z * UNIT })
				position.push_back(f);
			for (float f : { (v[i].nx - 128) / 120.0f, (v[i].ny - 128) / 120.0f, (v[i].nz - 128) / 120.0f, v[i].r / 160.0f,
					 v[i].g / 160.0f, v[i].b / 160.0f })
				attributes.push_back(f);
		}
		const float extent = meshopt_simplifyScale(position.data(), global.size(), 12);
		for (float more = 1; indices.size() > most && extent > 0 && more <= 16; more *= 2) {
			const float error = d.error * more / scale / extent;
			const float n = error / 0.45f, c = error / d.colour;
			const float weights[6] = { n, n, n, c, c, c };
			vector<uint32_t> next(indices.size());
			next.resize(meshopt_simplifyWithAttributes(next.data(), indices.data(), indices.size(), position.data(),
				global.size(), 12, attributes.data(), 24, weights, 6, nullptr, most, error, meshopt_SimplifyPermissive,
				nullptr));
			if (next.size() < 12)
				break;  // all but gone: as it was, then
			indices.swap(next);
		}
		for (uint32_t i : indices)
			out.push_back(global[i]);
	}
	return out;
}

static vector<uint32_t> reduce(const vector<Vertex> &v, const vector<uint32_t> &indices, float scale, const Detail &d,
	size_t cap, bool loose, const vector<float> *extra = nullptr, size_t extra_floats = 0)
{
	if (indices.size() / 3 <= d.least)
		return indices;
	vector<float> position(v.size() * 3);
	for (size_t i = 0; i < v.size(); i++)
		position[i * 3] = v[i].x * UNIT, position[i * 3 + 1] = v[i].y * UNIT, position[i * 3 + 2] = v[i].z * UNIT;
	const float extent = meshopt_simplifyScale(position.data(), v.size(), 12);
	if (extent <= 0)
		return indices;
	const float error = d.error / scale / extent;
	// Normals may turn by a third before they count as much as the error in place.
	const size_t floats = 6 + extra_floats;
	vector<float> weights(floats);
	for (size_t i = 0; i < 3; i++)
		weights[i] = error / 0.45f, weights[3 + i] = error / d.colour;
	for (size_t i = 6; i < floats; i++)
		weights[i] = 0.5f / extent;
	vector<float> attributes(v.size() * floats);
	for (size_t i = 0; i < v.size(); i++) {
		float *a = &attributes[i * floats];
		const float x = v[i].nx - 128.0f, y = v[i].ny - 128.0f, z = v[i].nz - 128.0f;
		const float l = std::max(1e-3f, std::sqrt(x * x + y * y + z * z));
		a[0] = x / l, a[1] = y / l, a[2] = z / l;
		a[3] = v[i].r / 160.0f, a[4] = v[i].g / 160.0f, a[5] = v[i].b / 160.0f;
		for (size_t k = 0; k < extra_floats; k++)
			a[6 + k] = (*extra)[i * extra_floats + k];
	}
	size_t target = std::max<size_t>(d.least, cap) * 3;
	const size_t wanted = target;
	// Pruning drops pieces smaller than the error, which would be every blade and leaf.
	const unsigned options = meshopt_SimplifyPermissive | (loose ? 0 : (unsigned)meshopt_SimplifyPrune);
	vector<uint32_t> out(indices.size());
	float reached = 0;
	out.resize(meshopt_simplifyWithAttributes(out.data(), indices.data(), indices.size(), position.data(), v.size(), 12,
		attributes.data(), floats * 4, weights.data(), floats, nullptr, 0, error,
		options, &reached));
	size_t slack = target / 4;
	if (out.size() > target && !extra && !loose) {
		const auto parts = split(v, indices);
		if (parts.size() >= 8) {
			out = reduce_each(v, parts, scale, d, target);
			slack = target * (d.per_area > 100 ? 4 : 1);  // near by, mashing them together shows
			target = std::max(target, out.size());
		}
	}
	// Past the cap, give up colour and crease detail before outline. By now the error allowed is a roof tile's size, so
	// pruning would take a house's tiles one by one.
	for (float more = 2; out.size() > target && more <= 16; more *= 2) {
		vector<uint32_t> next(out.size());
		next.resize(meshopt_simplifyWithAttributes(next.data(), out.data(), out.size(), position.data(), v.size(), 12,
			attributes.data(), floats * 4, weights.data(), floats, nullptr, target, error * more,
			meshopt_SimplifyPermissive, &reached));
		out.swap(next);
	}
	// What collapsing edges can't merge: cluster it.
	if (out.size() > wanted + slack && !extra && !loose) {
		vector<uint32_t> next(out.size());
		next.resize(meshopt_simplifySloppy(
			next.data(), out.data(), out.size(), position.data(), v.size(), 12, nullptr, wanted + slack / 2, 1.0f, &reached));
		if (next.size() >= 3)
			out.swap(next);
	}
	return out;
}

// Keeps whole loose pieces up to about target indices, scattered evenly, and grows them so the mass stays as full.
static vector<uint32_t> thin(vector<Vertex> &v, const vector<uint32_t> &indices, size_t target, bool rooted)
{
	if (indices.size() <= target)
		return indices;
	const auto loose = split(v, indices);
	if (loose.size() < 8)
		return indices;
	struct Part {
		uint32_t key;
		const vector<uint32_t> *piece;
	};
	vector<Part> parts;
	for (const auto &l : loose)
		parts.push_back({ l.first * 2654435761u, &l.second });
	std::sort(parts.begin(), parts.end(), [](const Part &a, const Part &b) { return a.key < b.key; });
	size_t kept = 0, n = 0;
	while (n < parts.size() && (kept + parts[n].piece->size() <= target || n < 4))
		kept += parts[n++].piece->size();
	const float grow = std::min(rooted ? 1.75f : 1.9f, std::sqrt((float)indices.size() / (float)kept));
	vector<uint32_t> out;
	for (size_t i = 0; i < n; i++) {
		std::map<uint32_t, uint32_t> moved;
		float x = 0, y = 0, z = 0, low = 1e9f;
		for (uint32_t k : *parts[i].piece)
			x += v[k].x, y += v[k].y, z += v[k].z, low = std::min(low, (float)v[k].y);
		const float s = 1.0f / (float)parts[i].piece->size();
		x *= s, y = rooted ? low : y * s, z *= s;
		for (uint32_t k : *parts[i].piece) {
			auto at = moved.find(k);
			if (at == moved.end()) {
				Vertex c = v[k];
				const auto place = [&](int16_t value, float center, float by) {
					return (int16_t)std::lround(std::clamp(center + (value - center) * by, -32768.0f, 32767.0f));
				};
				// Blades get wider, not taller.
				c.x = place(c.x, x, grow), c.z = place(c.z, z, grow), c.y = place(c.y, y, rooted ? 1.0f : grow);
				at = moved.emplace(k, (uint32_t)v.size()).first;
				v.push_back(c);
			}
			out.push_back(at->second);
		}
	}
	return out;
}

struct Lod {
	uint32_t vertex = 0, vertices = 0, index = 0, indices = 0;
};

static void put_vertex(Out &o, const Vertex &v)
{
	o.u16((uint16_t)v.x), o.u16((uint16_t)v.y), o.u16((uint16_t)v.z), o.u16(v.base);
	o.u16((uint16_t)v.u), o.u16((uint16_t)v.v);
	o.u8(v.nx), o.u8(v.ny), o.u8(v.nz), o.u8(v.wind);
	o.u8(v.r), o.u8(v.g), o.u8(v.b), o.u8(v.tree);
}

// Orders triangles for the vertex cache and vertices for fetching; the vertices used, in their new order.
static vector<uint32_t> order(vector<uint32_t> &indices, size_t vertex_count)
{
	vector<uint32_t> cached(indices.size());
	meshopt_optimizeVertexCache(cached.data(), indices.data(), indices.size(), vertex_count);
	vector<uint32_t> remap(vertex_count);
	const size_t n = meshopt_optimizeVertexFetchRemap(remap.data(), cached.data(), cached.size(), vertex_count);
	vector<uint32_t> used(n);
	for (size_t i = 0; i < vertex_count; i++)
		if (remap[i] != ~0u)
			used[remap[i]] = (uint32_t)i;
	for (size_t i = 0; i < indices.size(); i++)
		indices[i] = remap[cached[i]];
	return used;
}

static Lod put_lod(Out &vb, Out &ib, const vector<Vertex> &v, vector<uint32_t> indices)
{
	const vector<uint32_t> used = order(indices, v.size());
	if (used.size() > 65535)
		throw std::runtime_error("a piece has too many vertices");
	Lod lod{ (uint32_t)vb.bytes.size(), (uint32_t)used.size(), (uint32_t)ib.bytes.size(), (uint32_t)indices.size() };
	for (uint32_t i : used)
		put_vertex(vb, v[i]);
	for (uint32_t i : indices)
		ib.u16((uint16_t)i);
	ib.align(4);
	return lod;
}

// Cuts a mesh into pieces of at most 21000 triangles, so 16-bit indices and one packet always do.
static vector<vector<uint32_t>> pieces(const vector<uint32_t> &indices)
{
	const size_t most = 21000 * 3;
	vector<vector<uint32_t>> out;
	for (size_t i = 0; i < indices.size(); i += most)
		out.emplace_back(indices.begin() + (long)i, indices.begin() + (long)std::min(indices.size(), i + most));
	return out;
}

struct Chunk {
	uint32_t mesh, material, tex;
	float x, y, z, yaw, scale;
	float cx, cy, cz, radius;
};

struct Source {
	size_t vertex, start, count;
	bool operator<(const Source &o) const
	{
		return std::tie(vertex, start, count) < std::tie(o.vertex, o.start, o.count);
	}
};

static Mesh read_mesh(const vector<uint8_t> &data, const Source &s, size_t vertex_bytes)
{
	if (s.vertex + vertex_bytes > data.size() || s.start + s.count * 4 > data.size() || s.count % 3)
		throw std::runtime_error("a chunk is past its file's end");
	Mesh m;
	m.vertices.resize(vertex_bytes / 20);
	memcpy(m.vertices.data(), &data[s.vertex], m.vertices.size() * 20);
	m.indices.resize(s.count);
	memcpy(m.indices.data(), &data[s.start], s.count * 4);
	for (uint32_t i : m.indices)
		if (i >= m.vertices.size())
			throw std::runtime_error("an index is past its vertices");
	return m;
}

static vector<uint8_t> base64(const string &s)
{
	vector<uint8_t> out;
	uint32_t bits = 0;
	int n = 0;
	for (char c : s) {
		int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
			: c == '+'                                                                                       ? 62
			: c == '/'                                                                                       ? 63
																											 : -1;
		if (v < 0)
			continue;
		bits = bits << 6 | (uint32_t)v;
		if ((n += 6) >= 8)
			out.push_back((uint8_t)(bits >> (n -= 8)));
	}
	return out;
}

struct Totals {
	std::atomic<uint64_t> before{ 0 }, after{ 0 }, bytes{ 0 };
};
static Totals totals;

struct Input {
	Source source;
	size_t vertex_bytes;
	uint32_t material, tex;
	float x, y, z, yaw, scale;
};

static void write_map(const fs::path &to, const Json &map, int id, int width, int height, bool indoor,
	const vector<Input> &inputs, const vector<uint8_t> &data)
{
	struct Piece {
		Lod lod[2];
		float center[3], radius;
	};
	Out vb, ib;
	vector<Piece> meshes;
	std::map<Source, std::pair<uint32_t, uint32_t>> known;  // the first piece of a source, and how many
	std::map<Source, float> largest;
	for (const Input &c : inputs)
		largest[c.source] = std::max(largest[c.source], c.scale);
	vector<Chunk> chunks;
	for (const Input &c : inputs) {
		auto found = known.find(c.source);
		if (found == known.end()) {
			Mesh m = read_mesh(data, c.source, c.vertex_bytes);
			settle(m.vertices, c.material, c.tex);
			m.indices = weld(m.vertices, m.indices);
			const uint32_t first = (uint32_t)meshes.size();
			float low[3] = { 1e9f, 1e9f, 1e9f }, high[3] = { -1e9f, -1e9f, -1e9f };
			for (const Vertex &v : m.vertices) {
				const float p[3] = { v.x * UNIT, v.y * UNIT, v.z * UNIT };
				for (int k = 0; k < 3; k++)
					low[k] = std::min(low[k], p[k]), high[k] = std::max(high[k], p[k]);
			}
			const float s = largest[c.source];
			const float sx = (high[0] - low[0]) * s, sy = (high[1] - low[1]) * s, sz = (high[2] - low[2]) * s;
			const Budget &most = budget(c.material, c.tex);
			const float area = sx * sz + (most.rooted ? 0.0f : 0.5f * (sx + sz) * sy);
			const size_t caps[2] = { std::max<size_t>(most.fine.least, (size_t)(area * most.fine.per_area)),
				std::max<size_t>(most.rough.least, (size_t)(area * most.rough.per_area)) };
			vector<uint32_t> fine = reduce(m.vertices, m.indices, s, most.fine, caps[0], most.loose);
			vector<uint32_t> rough = reduce(m.vertices, fine, s, most.rough, caps[1], most.loose);
			if (most.loose) {
				// The finer of the two first, as thinning adds vertices.
				fine = thin(m.vertices, fine, caps[0] * 3, most.rooted);
				rough = thin(m.vertices, rough, caps[1] * 3, most.rooted);
			}
			const auto a = pieces(fine), b = pieces(rough);
			for (size_t i = 0; i < a.size(); i++) {
				Piece piece;
				piece.lod[0] = put_lod(vb, ib, m.vertices, a[i]);
				if (i < b.size())
					piece.lod[1] = put_lod(vb, ib, m.vertices, b[i]);
				for (int k = 0; k < 3; k++)
					piece.center[k] = (low[k] + high[k]) / 2;
				piece.radius = std::sqrt((high[0] - low[0]) * (high[0] - low[0]) + (high[1] - low[1]) * (high[1] - low[1]) +
							   (high[2] - low[2]) * (high[2] - low[2])) / 2;
				meshes.push_back(piece);
			}
			found = known.emplace(c.source, std::make_pair(first, (uint32_t)a.size())).first;
		}
		totals.before += c.source.count / 3;
		const float co = std::cos(c.yaw), si = std::sin(c.yaw);
		for (uint32_t i = 0; i < found->second.second; i++) {
			const Piece &p = meshes[found->second.first + i];
			totals.after += p.lod[0].indices / 3;
			if (!p.lod[0].indices)
				continue;
			const float x = p.center[0] * c.scale, y = p.center[1] * c.scale, z = p.center[2] * c.scale;
			// The pack's turn: x' = c x + s z, z' = -s x + c z (Mesh.h, place).
			chunks.push_back({ found->second.first + i, c.material, c.tex, c.x, c.y, c.z, c.yaw, c.scale,
				co * x + si * z + c.x, y + c.y, -si * x + co * z + c.z, p.radius * c.scale });
		}
	}
	// Like with like, so the title changes shaders and textures seldom.
	std::stable_sort(chunks.begin(), chunks.end(), [](const Chunk &a, const Chunk &b) {
		return std::tie(a.material, a.tex, a.mesh) < std::tie(b.material, b.tex, b.mesh);
	});

	const vector<uint8_t> heights = base64(map["relief"]["heights"].text);
	const auto &tiles = map["relief"]["tiles"].items;
	const int rate = map["relief"]["rate"].integer();
	const bool relief = rate > 0 && heights.size() >= tiles.size() * (size_t)((rate + 1) * (rate + 1));
	Out o;
	o.u32(tag("E3M1")), o.u32((uint32_t)id), o.u32((uint32_t)width), o.u32((uint32_t)height), o.u32(indoor);
	const uint32_t counts[] = { (uint32_t)chunks.size(), (uint32_t)map["links"].items.size(), (uint32_t)meshes.size(),
		relief ? (uint32_t)tiles.size() : 0, relief ? (uint32_t)rate : 0, (uint32_t)map["buildings"].items.size(),
		(uint32_t)vb.bytes.size(), (uint32_t)ib.bytes.size() };
	for (uint32_t c : counts)
		o.u32(c);
	const size_t places = o.bytes.size();
	for (int i = 0; i < 7; i++)
		o.u32(0);  // chunks, links, meshes, relief, buildings, vertices, indices
	o.put32(places, (uint32_t)o.bytes.size());
	for (const Chunk &c : chunks) {
		o.u32(c.mesh), o.u32(c.material), o.u32(c.tex), o.u32(0);
		for (float f : { c.x, c.y, c.z, c.yaw, c.scale, c.cx, c.cy, c.cz, c.radius })
			o.f32(f);
	}
	o.put32(places + 4, (uint32_t)o.bytes.size());
	for (const Json &l : map["links"].items)
		o.u32((uint32_t)l["id"].integer()), o.f32(l["x"].real()), o.f32(l["z"].real());
	o.put32(places + 8, (uint32_t)o.bytes.size());
	for (const Piece &m : meshes)
		for (const Lod &l : m.lod)
			o.u32(l.vertex), o.u32(l.vertices), o.u32(l.index), o.u32(l.indices);
	o.put32(places + 12, (uint32_t)o.bytes.size());
	if (relief) {
		for (const Json &t : tiles)
			o.u32((uint32_t)t.integer());
		o.bytes.insert(o.bytes.end(), heights.begin(), heights.begin() + (long)(tiles.size() * (rate + 1) * (rate + 1)));
		o.align(4);
	}
	o.put32(places + 16, (uint32_t)o.bytes.size());
	for (const Json &b : map["buildings"].items)
		o.f32(b.items.size() > 0 ? b.items[0].real() : 0), o.f32(b.items.size() > 1 ? b.items[1].real() : 0);
	o.align(32);
	o.put32(places + 20, (uint32_t)o.bytes.size());
	o.bytes.insert(o.bytes.end(), vb.bytes.begin(), vb.bytes.end());
	o.align(32);
	o.put32(places + 24, (uint32_t)o.bytes.size());
	o.bytes.insert(o.bytes.end(), ib.bytes.begin(), ib.bytes.end());
	o.align(32);
	totals.bytes += o.bytes.size();
	char name[32];
	snprintf(name, sizeof name, "%04x.e3m", (unsigned)id);
	o.save(to / name);
}

static void convert_region(const fs::path &file, const fs::path &to)
{
	const Json map = read_json(file);
	fs::path bin = file;
	const vector<uint8_t> data = read_file(bin.replace_extension(".bin"));
	vector<Input> inputs;
	for (const Json &c : map["chunks"].items) {
		const size_t vertex = (size_t)c["vertex"].number, start = (size_t)c["start"].number;
		if (start < vertex)
			throw std::runtime_error("a chunk's indices come before its vertices");
		inputs.push_back({ { vertex, start, (size_t)c["count"].number }, start - vertex,
			(uint32_t)c["material"].integer(), (uint32_t)c["tex"].integer(), c["x"].real(), c["y"].real(), c["z"].real(),
			c["yaw"].real(), c["scale"].real(1) });
	}
	write_map(to, map, map["id"].integer(), map["width"].integer(), map["height"].integer(), map["indoor"].number != 0,
		inputs, data);
}

// Littleroot is the town scene, its chunks placed already: actor 0 of scene.json.
static void convert_town(const fs::path &pack, const fs::path &to)
{
	const Json scene = read_json(pack / "scene.json");
	vector<uint8_t> data = read_file(pack / "scene.bin");
	vector<Input> inputs;
	for (const Json &c : scene["chunks"].items) {
		if (c["actor"].integer() != 0 || c["poses"].integer() != 1)
			continue;
		Input in{ { (size_t)c["vertex"].number, (size_t)c["start"].number, (size_t)c["count"].number },
			(size_t)c["stride"].number, (uint32_t)c["material"].integer(), (uint32_t)c["tex"].integer(), 0, 0, 0, 0, 1 };
		// The town comes with woods all around, which would bury Route 101's paths: north of it only the route's own
		// land stays. Ground is cut along the line; of the rest, each thing goes or stays whole.
		const Mesh m = read_mesh(data, in.source, in.vertex_bytes);
		const bool ground = in.material == 1 || in.material == 6 || in.material == 7;
		const float line = ground ? -1.0f : -0.5f;  // the two lands overlap a little, for no gap to show
		float low = 1e9f, high = -1e9f;
		for (uint32_t i : m.indices)
			low = std::min(low, m.vertices[i].z * UNIT), high = std::max(high, m.vertices[i].z * UNIT);
		if (ground ? high < line : (low + high) / 2 < line)
			continue;
		if (ground && low < line) {
			vector<uint32_t> kept;
			for (size_t i = 0; i < m.indices.size(); i += 3) {
				float z = 0;
				for (size_t k = 0; k < 3; k++)
					z += m.vertices[m.indices[i + k]].z * UNIT / 3;
				if (z >= line)
					kept.insert(kept.end(), &m.indices[i], &m.indices[i] + 3);
			}
			if (kept.empty())
				continue;
			memcpy(&data[in.source.start], kept.data(), kept.size() * 4);
			in.source.count = kept.size();
		}
		inputs.push_back(in);
	}
	Json map;  // Route 101 lies north
	map.kind = Json::Object;
	Json link, links;
	links.kind = Json::Array;
	const char *text = "{\"id\":4096,\"x\":0,\"z\":-20}";
	JsonReader r{ text, text + strlen(text) };
	links.items.push_back(r.value());
	map.fields.emplace_back("links", links);
	write_map(to, map, 0x900, 20, 20, false, inputs, data);
}

// ---- textures ---------------------------------------------------------------------------------------------------

static int power_of_two(int n, int most)
{
	int p = 4;
	while (p * 3 / 2 <= n && p < most)
		p *= 2;
	return p;
}

// Magic, 0 for DXT1 or 1 for DXT5, width, height, levels, then each level's byte count and blocks.
static void put_texture(Out &o, const fs::path &png, int most, bool cutout)
{
	int w, h, channels;
	uint8_t *pixels = stbi_load(png.string().c_str(), &w, &h, &channels, 4);
	if (!pixels)
		throw std::runtime_error("cannot read " + png.string());
	bool alpha = false;
	for (size_t i = 0; i < (size_t)w * h && !alpha; i++)
		alpha = pixels[i * 4 + 3] < 250;
	alpha = alpha && cutout;
	int tw = power_of_two(w, most), th = power_of_two(h, most);
	vector<uint8_t> level((size_t)tw * th * 4);
	stbir_resize_uint8_srgb(pixels, w, h, 0, level.data(), tw, th, 0, STBIR_RGBA);
	stbi_image_free(pixels);
	int levels = 1;
	while ((std::min(tw, th) >> levels) >= 32)
		levels++;
	o.u32(tag("E3T1")), o.u32(alpha), o.u32((uint32_t)tw), o.u32((uint32_t)th), o.u32((uint32_t)levels);
	for (int l = 0; l < levels; l++) {
		const int bytes = alpha ? 16 : 8;
		o.u32((uint32_t)(tw / 4 * (th / 4) * bytes));
		for (int by = 0; by < th; by += 4)
			for (int bx = 0; bx < tw; bx += 4) {
				uint8_t block[64], packed[16];
				for (int y = 0; y < 4; y++)
					memcpy(block + y * 16, &level[((size_t)(by + y) * tw + bx) * 4], 16);
				stb_compress_dxt_block(packed, block, alpha, STB_DXT_HIGHQUAL);
				for (int i = 0; i < bytes; i += 2)  // 16-bit words in the console's order
					o.u8(packed[i + 1]), o.u8(packed[i]);
			}
		if (l + 1 < levels) {
			vector<uint8_t> next((size_t)(tw / 2) * (th / 2) * 4);
			stbir_resize_uint8_srgb(level.data(), tw, th, 0, next.data(), tw / 2, th / 2, 0, STBIR_RGBA);
			level.swap(next);
			tw /= 2, th /= 2;
		}
	}
}

// ---- people -----------------------------------------------------------------------------------------------------

// A person's pose 0 stands and 1 to 12 are a walk. One index list serves every pose.
static void convert_person(const fs::path &folder, const fs::path &to, int graphic)
{
	const Json scene = read_json(folder / "scene.json");
	const vector<uint8_t> data = read_file(folder / "scene.bin");
	struct Part {
		uint32_t tex, poses, vertices, indices, fixed, moving, index;
	};
	vector<Part> parts;
	Out fixed, moving, ib;
	std::set<uint32_t> textures;
	float top = 0;
	for (const Json &c : scene["chunks"].items) {
		const size_t stride = (size_t)c["stride"].number, poses = (size_t)c["poses"].integer(1);
		const size_t vertex = (size_t)c["vertex"].number;
		if (c.has("skin") || !stride || !poses || poses > 32 || vertex + stride * poses > data.size())
			continue;
		Mesh m = read_mesh(data, { vertex, (size_t)c["start"].number, (size_t)c["count"].number }, stride);
		const size_t n = m.vertices.size();
		const Vertex *all = (const Vertex *)&data[vertex];
		// Keep what the legs and arms do over the walk, sampled at four poses.
		const size_t samples = poses >= 13 ? 4 : 0;
		vector<float> extra(n * samples * 3);
		for (size_t s = 0; s < samples; s++)
			for (size_t i = 0; i < n; i++) {
				Vertex v;
				memcpy(&v, &all[(1 + s * 3) * n + i], 20);
				float *e = &extra[(i * samples + s) * 3];
				e[0] = v.x * UNIT, e[1] = v.y * UNIT, e[2] = v.z * UNIT;
			}
		const Detail detail{ 0.008f, 0, 400 };
		vector<uint32_t> indices = reduce(m.vertices, m.indices, 0.84f, detail, 2600, false, &extra, samples * 3);
		const vector<uint32_t> used = order(indices, n);
		if (used.size() > 65535 || indices.size() > 65535)
			throw std::runtime_error("a person is too detailed");
		totals.before += m.indices.size() / 3, totals.after += indices.size() / 3;
		parts.push_back({ (uint32_t)c["tex"].integer(), (uint32_t)poses, (uint32_t)used.size(), (uint32_t)indices.size(),
			(uint32_t)fixed.bytes.size(), (uint32_t)moving.bytes.size(), (uint32_t)ib.bytes.size() });
		textures.insert(parts.back().tex);
		top = std::max(top, c["top"].real());
		for (uint32_t i : used) {
			const Vertex &v = m.vertices[i];
			fixed.u16((uint16_t)v.u), fixed.u16((uint16_t)v.v);
			fixed.u8(v.r), fixed.u8(v.g), fixed.u8(v.b), fixed.u8(v.tree);
		}
		for (size_t p = 0; p < poses; p++)
			for (uint32_t i : used) {
				Vertex v;
				memcpy(&v, &all[p * n + i], 20);
				moving.u16((uint16_t)v.x), moving.u16((uint16_t)v.y), moving.u16((uint16_t)v.z), moving.u16(0);
				moving.u8(v.nx), moving.u8(v.ny), moving.u8(v.nz), moving.u8(v.wind);
			}
		for (uint32_t i : indices)
			ib.u16((uint16_t)i);
		ib.align(4);
	}
	if (parts.empty())
		return;
	Out o;
	o.u32(tag("E3P1")), o.u32((uint32_t)graphic), o.u32((uint32_t)parts.size()), o.u32((uint32_t)textures.size());
	o.f32(top);
	o.u32((uint32_t)fixed.bytes.size()), o.u32((uint32_t)moving.bytes.size()), o.u32((uint32_t)ib.bytes.size());
	const size_t places = o.bytes.size();
	for (int i = 0; i < 3; i++)
		o.u32(0);  // fixed, moving, indices
	for (const Part &p : parts)
		for (uint32_t v : { p.tex, p.poses, p.vertices, p.indices, p.fixed, p.moving, p.index })
			o.u32(v);
	for (uint32_t t : textures) {
		const fs::path png = folder / ("t" + std::to_string(t) + ".png");
		Out texture;
		if (t && fs::exists(png))
			put_texture(texture, png, 512, true);
		o.u32(t), o.u32((uint32_t)texture.bytes.size());
		o.bytes.insert(o.bytes.end(), texture.bytes.begin(), texture.bytes.end());
	}
	const Out *const blocks[3] = { &fixed, &moving, &ib };
	for (int i = 0; i < 3; i++) {
		o.align(32);
		o.put32(places + i * 4, (uint32_t)o.bytes.size());
		o.bytes.insert(o.bytes.end(), blocks[i]->bytes.begin(), blocks[i]->bytes.end());
	}
	o.align(32);
	totals.bytes += o.bytes.size();
	o.save(to / (std::to_string(graphic) + ".e3p"));
}

// ---- all of it --------------------------------------------------------------------------------------------------

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "pack360 <expanded pack> <output folder> [map id...]\n");
		return 2;
	}
	const fs::path pack = argv[1], to = argv[2];
	std::set<int> only;
	for (int i = 3; i < argc; i++)
		only.insert((int)strtol(argv[i], nullptr, 0));
	struct Job {
		uintmax_t size;
		string name;
		std::function<void()> run;
	};
	vector<Job> jobs;
	std::atomic<size_t> next{ 0 }, failed{ 0 };
	try {
		for (const char *sub : { "maps", "people", "tex" })
			fs::create_directories(to / sub);
		for (const auto &f : fs::directory_iterator(pack / "regions")) {
			if (f.path().extension() != ".json")
				continue;
			int group = 0, number = 0;
			if (sscanf(f.path().stem().string().c_str(), "%d.%d", &group, &number) != 2)
				continue;
			if (!only.empty() && !only.count(group | number << 8))
				continue;
			fs::path bin = f.path();
			jobs.push_back({ fs::file_size(bin.replace_extension(".bin")), f.path().filename().string(),
				[p = f.path(), &to] { convert_region(p, to / "maps"); } });
		}
		if (only.empty() || only.count(0x900))
			jobs.push_back({ 1u << 31, "Littleroot", [&] { convert_town(pack, to / "maps"); } });
		for (const auto &f : fs::directory_iterator(pack / "humans")) {
			const string name = f.path().filename().string();
			if (name.find_first_not_of("0123456789") == string::npos && fs::exists(f.path() / "scene.json"))
				jobs.push_back({ 5000000, "person " + name,
					[p = f.path(), &to, n = atoi(name.c_str())] { convert_person(p, to / "people", n); } });
		}
		for (int i = 1; i <= 10; i++) {
			const fs::path png = pack / ("t" + std::to_string(i) + ".png");
			if (fs::exists(png))
				jobs.push_back({ 9000000, png.filename().string(), [png, i, &to] {
					Out o;
					put_texture(o, png, i == 1 ? 2048 : 1024, i == 6 || i == 7);
					o.save(to / "tex" / ("t" + std::to_string(i) + ".e3t"));
				} });
		}
	} catch (const std::exception &e) {
		fprintf(stderr, "pack360: %s\n", e.what());
		return 1;
	}
	std::sort(jobs.begin(), jobs.end(), [](const Job &a, const Job &b) { return a.size > b.size; });
	std::mutex print;
	vector<std::thread> threads;
	for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency()); t++)
		threads.emplace_back([&] {
			for (size_t i; (i = next++) < jobs.size();) {
				try {
					jobs[i].run();
				} catch (const std::exception &e) {
					failed++;
					std::lock_guard<std::mutex> lock(print);
					fprintf(stderr, "pack360: %s: %s\n", jobs[i].name.c_str(), e.what());
				}
				if (i % 50 == 49) {
					std::lock_guard<std::mutex> lock(print);
					printf("%zu de %zu\n", i + 1, jobs.size());
					fflush(stdout);
				}
			}
		});
	for (auto &t : threads)
		t.join();
	printf("triangulos: %llu -> %llu; %.1f MB\n", (unsigned long long)totals.before, (unsigned long long)totals.after,
		totals.bytes / 1048576.0);
	return failed ? 1 : 0;
}
