#pragma once
// FeatureScatter — loads and draws real Kenshi hand-authored scatter-object
// placement (features.dat, via private/md_features_parse.py --export ->
// game/data/features_scatter.txt), replacing the disabled noise-based
// PropGen_Build (see its own definition for why it was turned off — this
// is the real replacement content pipeline that comment points at).
// ClutterGen (a second, dense noise-driven ground-clutter placement system)
// was deleted entirely 2026-09-05 — its draw call had been disabled since
// 2026-08-02 (visual quality) while its CPU bake + GPU upload kept running
// every chunk load for nothing.
//
// Small enough (757 placements, 113 unique meshes) to load entirely once
// at startup and filter by camera distance every frame — no per-chunk
// baking/streaming needed, unlike the terrain/clutter systems.
#include <monkey_dust/render/prop_renderer.h>
#include <cstdint>
#include <string>
#include <vector>

#include <SDL3/SDL_gpu.h>

// The placement text (same lines as game/data/features_scatter.txt) built from the install's features.dat and game data; "" when the install lacks them.
// `extra`, when given, gets one entry per placement line: the record fields the text does not carry.
struct FeatureExtra { int alpha_threshold; float tile_y; };
std::string BuildFeatureScatterText(const std::string& kenshi_dir, std::vector<FeatureExtra>* extra = nullptr);

// Which texture a MAP_FEATURES record gets, by its `texture mode` (exe 140843920: 1 triplanar, 2 terrain, 3 dual texture, 4 foliage, 5 dual triplanar).
// Of the two dual modes only the first map is drawn. layer = the value the prop programs read from the vertex.
struct FeatureMaterial { enum Kind { GENERIC, OWN, OWN_CUT, TRIPLANAR } kind; float layer; };
FeatureMaterial FeatureMaterialFor(int mode, bool has_texture, bool has_normal_map, float tile_x, int alpha_threshold);

class FeatureScatterSystem {
public:
    static constexpr int MAX_MESHES     = 128;
    static constexpr int MAX_PLACEMENTS = 900;
    static constexpr int MAX_DRAW_BATCH = PropRenderer::MAX_PROPS;

    static FeatureScatterSystem& Get();

    // Loads mesh_dir/<sanitized-name>.glb for every unique mesh referenced
    // in scatter_path, then the placement records themselves. Safe to call
    // once at startup; a missing scatter_path is a graceful no-op (Draw()
    // then draws nothing), same tolerance as PropGen_Build's own missing-
    // asset handling.
    bool Init(const char* scatter_path = "game/data/features_scatter.txt",
              const char* mesh_dir     = "game/data/props/features");
    void Shutdown();

    // #176: placements with texture mode 2 (TERRAIN) are drawn into the terrain G-buffer by DrawGbuf (shaded as ground) instead of by Draw, when on.
    void SetTerrainInGbuffer(bool on) { terrain_in_gbuf_ = on; }
    bool TerrainInGbuffer() const { return terrain_in_gbuf_; }
    void DrawGbuf(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, const float* vp16, float cam_x, float cam_z, float radius);

    // Draws every placement within `radius` metres of (cam_x, cam_z),
    // batched per mesh type (one PropRenderer::DrawRaw call per mesh that
    // has >=1 visible instance this frame).
    void Draw(
        SDL_GPURenderPass*    rp,
        md::GpuCommandBufferHandle cmd,
        const float* vp16,
        const float* sun32,
        float        cam_x,
        float        cam_z,
        float        radius);

    // The placements of Draw without the TERRAIN-mode ones, with the caller's instanced pipelines (three samplers, the vertex block pushed to slot 0): `solid` culls
    // back faces (the install's StaticObject), `two_sided` draws the foliage mode (FeatureAlpha: cull none), `cut` (may be null) the alpha-cut foliage meshes with
    // their normal map at sampler 3. Each object's sphere is tested against frustum16 (MdCamera::FrustumPlanes, 4 side planes; nullptr: none). Returns the number
    // of objects drawn; `triangles`, when given, gets theirs.
    int DrawInstanced(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, GpuPipeline& solid, GpuPipeline& two_sided, GpuPipeline* cut, const void* vs_block, uint32_t vs_size,
                      const float* vp16, float cam_x, float cam_z, float radius, const float* frustum16, long long* triangles = nullptr);

private:
    struct Placement {
        int16_t mesh_idx;
        float   x, y, z;
        float   sx, sy, sz;
        float   Scale() const;   // one uniform scale (the drawing programs have no per-axis one): the cube root of sx * sy * sz
        float   qw, qx, qy, qz;
        int8_t  mode;   // texture mode of the MAP_FEATURES record (2 = TERRAIN)
    };

    PropRenderer renderers_[MAX_MESHES];
    char         mesh_names_[MAX_MESHES][64] = {};
    int          mesh_count_ = 0;

    Placement placements_[MAX_PLACEMENTS];
    int       placement_count_ = 0;

    void BuildInstances();
    bool two_sided_[MAX_MESHES] = {};   // foliage mode
    const GpuTexture* cut_tex_[MAX_MESHES] = {};   // normal map of the alpha-cut meshes (cache-owned)
    GpuStaticBuffer inst_;   // 8 floats per object (position, scale 1, quaternion), grouped by mesh; inst_place_[i] = its placement
    int16_t inst_place_[MAX_PLACEMENTS] = {};
    int inst_first_[MAX_MESHES] = {}, inst_count_[MAX_MESHES] = {};

    bool terrain_in_gbuf_ = true;   // default on: #176 (Gates-approved)
    GpuPipeline gbuf_pipeline_;
    int FindOrSkipMesh(const char* kenshi_mesh_path) const;
};
