#include <monkey_dust/world/terrain_lod_tree.h>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace md {

namespace {
inline uint64_t Key(int L, int i, int j) { return ((uint64_t)L << 56) | ((uint64_t)(uint32_t)j << 28) | (uint64_t)(uint32_t)i; }

// fixed buffers (no allocation per frame): an open-addressing table over (level, i, j) with a generation stamp (Build needs no clear), the split flags and the output scratch
constexpr int kCap = TerrainLodTree::kMaxNodes, kTab = 2 * kCap;
struct Slot { uint64_t key; int idx; uint32_t gen; };
Slot g_tab[kTab];
uint32_t g_gen = 0;
unsigned char g_split[kCap];
TerrainLodNode g_tmp[kCap];

struct Grid {
    int min_level = 99;
    static inline uint32_t H(uint64_t k) { return (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 40) & (uint32_t)(kTab - 1); }
    int I(const TerrainLodNode& n) const { return (int)std::lround(n.origin_x / n.size); }
    int J(const TerrainLodNode& n) const { return (int)std::lround(n.origin_z / n.size); }
    void Build(const TerrainLodNode* nodes, int count) {
        if (++g_gen == 0) { std::memset(g_tab, 0, sizeof g_tab); g_gen = 1; }
        min_level = 99;
        for (int k = 0; k < count; ++k) {
            const uint64_t key = Key(nodes[k].level, I(nodes[k]), J(nodes[k]));
            uint32_t h = H(key);
            while (g_tab[h].gen == g_gen && g_tab[h].key != key) h = (h + 1) & (uint32_t)(kTab - 1);
            g_tab[h] = { key, k, g_gen };   // the last node with a key wins
            if (nodes[k].level < min_level) min_level = nodes[k].level;
        }
    }
    int Find(uint64_t key) const {
        uint32_t h = H(key);
        while (g_tab[h].gen == g_gen) { if (g_tab[h].key == key) return g_tab[h].idx; h = (h + 1) & (uint32_t)(kTab - 1); }
        return -1;
    }
    // the leaf covering cell (L, i, j) at its own level or coarser: returns its index and level, -1 when there is none
    int Cover(int L, int i, int j, int& found_level) const {
        for (int l = L; l >= min_level && i >= 0 && j >= 0; --l, i >>= 1, j >>= 1) {
            const int f = Find(Key(l, i, j));
            if (f >= 0) { found_level = l; return f; }
        }
        return -1;
    }
};
constexpr int kDi[4] = {0, 0, -1, 1}, kDj[4] = {-1, 1, 0, 0};
}

namespace {
// The result depends on the leaves' (level, i, j) only; the other fields are copied from the input leaf a result leaf came from. While the selection keeps the
// same leaves (a camera that stands or moves a little) the last result is replayed: from which input leaf, by which halvings, and its edge_diff.
struct Made { uint16_t src; uint8_t depth, edge[4]; uint64_t path; };   // path: 2 bits a halving, the first in the low bits
uint64_t g_prev_keys[kCap];
int g_prev_count = -1, g_prev_max_out = 0, g_prev_max_diff = 0, g_made_count = 0;
Made g_made[kCap];
uint16_t g_src[kCap], g_src_tmp[kCap];
uint8_t g_depth[kCap], g_depth_tmp[kCap];
uint64_t g_path[kCap], g_path_tmp[kCap];
TerrainLodNode g_in[kCap];

int Restrict(TerrainLodNode* nodes, int count, int max_out, int max_diff) {
    for (int k = 0; k < count; ++k) { g_src[k] = (uint16_t)k; g_depth[k] = 0; g_path[k] = 0; }
    Grid g;
    for (int pass = 0; pass < 32; ++pass) {
        g.Build(nodes, count);
        for (int k = 0; k < count; ++k) g_split[k] = 0;
        int n_split = 0;
        for (int k = 0; k < count; ++k) {
            const TerrainLodNode& n = nodes[k];
            const int i = g.I(n), j = g.J(n);
            for (int e = 0; e < 4; ++e) {
                int fl;
                const int c = g.Cover(n.level, i + kDi[e], j + kDj[e], fl);
                if (c >= 0 && n.level - fl > max_diff && !g_split[c]) { g_split[c] = 1; ++n_split; }
            }
        }
        if (!n_split || count + 3 * n_split > max_out) break;
        int out = 0;
        for (int k = 0; k < count; ++k) if (!g_split[k]) { g_src_tmp[out] = g_src[k]; g_depth_tmp[out] = g_depth[k]; g_path_tmp[out] = g_path[k]; g_tmp[out++] = nodes[k]; }
        for (int k = 0; k < count; ++k) {
            if (!g_split[k]) continue;
            const TerrainLodNode p = nodes[k];
            for (int q = 0; q < 4; ++q) {
                TerrainLodNode c = p;
                c.size = p.size * 0.5f; c.origin_x = p.origin_x + (float)(q & 1) * c.size; c.origin_z = p.origin_z + (float)(q >> 1) * c.size;
                c.level = p.level + 1; c.morph = 0.f;
                g_src_tmp[out] = g_src[k]; g_depth_tmp[out] = (uint8_t)(g_depth[k] + 1); g_path_tmp[out] = g_path[k] | ((uint64_t)q << (2 * g_depth[k]));
                g_tmp[out++] = c;
            }
        }
        std::memcpy(nodes, g_tmp, (size_t)out * sizeof(TerrainLodNode));
        std::memcpy(g_src, g_src_tmp, (size_t)out * sizeof(g_src[0])); std::memcpy(g_depth, g_depth_tmp, (size_t)out); std::memcpy(g_path, g_path_tmp, (size_t)out * sizeof(g_path[0]));
        count = out;
    }
    g.Build(nodes, count);
    for (int k = 0; k < count; ++k) {
        TerrainLodNode& n = nodes[k];
        const int i = g.I(n), j = g.J(n);
        for (int e = 0; e < 4; ++e) {
            int fl;
            const int c = g.Cover(n.level, i + kDi[e], j + kDj[e], fl);
            const int d = (c >= 0) ? n.level - fl : 0;
            n.edge_diff[e] = (unsigned char)(d > 3 ? 3 : d);
        }
        n.stitched = true;
        n.skirt_depth = 0.f;
        g_made[k] = { g_src[k], g_depth[k], { n.edge_diff[0], n.edge_diff[1], n.edge_diff[2], n.edge_diff[3] }, g_path[k] };
    }
    g_made_count = count;
    return count;
}
} // namespace

int RestrictLodNodes(TerrainLodNode* nodes, int count, int max_out, int max_diff) {
    if (count < 0) count = 0;
    if (count > kCap) count = kCap;
    if (max_out > kCap) max_out = kCap;
    static uint64_t keys[kCap];
    {
        Grid g;
        for (int k = 0; k < count; ++k) keys[k] = Key(nodes[k].level, g.I(nodes[k]), g.J(nodes[k]));
    }
    if (count == g_prev_count && max_out == g_prev_max_out && max_diff == g_prev_max_diff && std::memcmp(keys, g_prev_keys, (size_t)count * sizeof(keys[0])) == 0) {
        std::memcpy(g_in, nodes, (size_t)count * sizeof(TerrainLodNode));
        for (int k = 0; k < g_made_count; ++k) {
            const Made& m = g_made[k];
            TerrainLodNode n = g_in[m.src];
            for (int d = 0; d < m.depth; ++d) {   // the same halvings, in the same arithmetic
                const int q = (int)((m.path >> (2 * d)) & 3u);
                n.size = n.size * 0.5f; n.origin_x = n.origin_x + (float)(q & 1) * n.size; n.origin_z = n.origin_z + (float)(q >> 1) * n.size;
                n.level = n.level + 1; n.morph = 0.f;
            }
            for (int e = 0; e < 4; ++e) n.edge_diff[e] = m.edge[e];
            n.stitched = true;
            n.skirt_depth = 0.f;
            nodes[k] = n;
        }
        return g_made_count;
    }
    std::memcpy(g_prev_keys, keys, (size_t)count * sizeof(keys[0]));
    g_prev_count = count; g_prev_max_out = max_out; g_prev_max_diff = max_diff;
    return Restrict(nodes, count, max_out, max_diff);
}

} // namespace md
