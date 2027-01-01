#pragma once
// PropRenderer — draws rock props on terrain.
// - Loads a GLB mesh once via Init(glb_path).
// - Draws up to MAX_PROPS instances per frame (no per-frame malloc).
// - If GLB is missing / null, DrawRaw is a no-op.

#include <monkey_dust/render/prop_mesh.h>
#include <monkey_dust/render/gpu_pipeline.h>
#include <monkey_dust/render/gpu_sampler_texture.h>
#include <cstdint>
#include <string>

#include <SDL3/SDL_gpu.h>

class PropRenderer {
    static GpuPipeline::Desc PipelineDesc(bool triplanar, bool cut, bool cull_back);
public:
    static constexpr int   MAX_PROPS = 512;
    static constexpr float SCALE     = 1.5f;  // rock scale in metres

    // Init: load GLB mesh + create pipeline.
    // path=nullptr → no-op, returns false (graceful for missing assets).
    // layer: PropVertex::layer written for every vertex — 0=rock diffuse,
    // 1=vegetation atlas (see PropTexShared).
    bool Init(const char* glb_path, float layer = 0.0f);
    // Same pipeline and textures as Init, geometry supplied by the caller (#119 spike: Ogre meshes).
    // Replace the per-mesh texture (white 1x1 by default) with a file (DDS or image); layer 2 / 3 vertices sample it.
    bool SetCustomTexture(const char* path);
    void SetSharedTexture(const GpuTexture* t) { shared_tex_ = t; }   // bind a texture the caller keeps alive (texture cache)
    void SetTriplanar(bool on) { triplanar_ = on; }   // before Init: texture mode 1 feature (prop_tri.frag: diffuse + normal map from the world position, layer = 4 + tile / 1000)
    void SetNormalTexture(const GpuTexture* t) { shared_normal_ = t; }   // triplanar normal map (cache-owned); flat when unset
    void SetNormalAlphaCut(const GpuTexture* nrm) { cut_nrm_ = nrm; }   // before InitFromArrays: TRANSPARENCY batch (prop_cut.frag: discard where the normal map alpha < the threshold carried in the vertex layer, 2 + t); non-instanced draws only
    void SetCullBack(bool on) { cull_back_ = on; }   // before InitFromArrays: single-sided mesh (default off: both sides)
    // A Kenshi static .mesh from the install (see LoadOgreStaticMesh): the same geometry the converted .glb held.
    bool InitFromOgreMesh(const std::string& stored_path, float scale, float layer = 0.0f, float tile_u = 1.0f, float tile_v = 1.0f);   // tile: UV 0 x tile (material `tile X` / `tile Y`)
    bool InitFromArrays(const PropVertex* verts, uint32_t vert_count, const uint32_t* idx, uint32_t idx_count);
    static void PrewarmPipelines();   // render thread, at start: the pipeline variants InitFromArrays uses
    void Shutdown();

    bool IsReady() const { return mesh_.loaded; }
    float Radius() const { return mesh_.radius; }
    uint32_t Triangles() const { return mesh_.index_count / 3; }

    // Draw N instances inside an already-open render pass.
    // positions_xyz: float array [count * 3], each triple is (x, y, z) world pos.
    // vp16:   column-major mat4 (64 bytes).
    // sun32:  TerrainRenderer::SunParams (32 bytes: vec4 sun_dir_str + vec4 ambient).
    // anim_mode: 0=static, 1=wind sway (vegetation), 2=character bob
    // normals_xyz: parallel array [count*3] of terrain surface normals (G-2 tilt).
    // nullptr = no tilt (props stay upright, e.g. vegetation).
    // quats_xyzw: parallel array [count*4] of real per-instance placement
    // rotations (FeatureScatter — real Kenshi authored orientation, not a
    // terrain-tilt approximation). nullptr = use normals_xyz/tilt instead
    // (existing procedural-prop behaviour, unchanged). Takes priority over
    // normals_xyz when both are non-null (see prop.vert's model_quat.w!=0 check).
    void DrawRaw(
        SDL_GPURenderPass*    rp,
        md::GpuCommandBufferHandle cmd,
        const float* positions_xyz,
        int          count,
        const float* vp16,
        const float* sun32,
        float        scale       = SCALE,
        float        anim_mode   = 0.0f,
        float        anim_time   = 0.0f,
        const float* normals_xyz = nullptr,
        const float* quats_xyzw  = nullptr,
        const float* scales      = nullptr,    // [count] per-instance scale, overrides `scale` (#119 spike)
        const uint8_t* lods      = nullptr);   // [count] detail level per instance (0 = full), only with SetLods

    // Detail levels inside the one index buffer given to InitFromArrays: level k draws `count[k]` indices from `first[k]` (level 0 = the full mesh). At most MAX_LODS.
    static constexpr int MAX_LODS = 4;
    void SetLods(const uint32_t* first, const uint32_t* count, int levels);

    // #176: draw count instances of this mesh with `pipe` (feature_gbuf.vert + terrain_gbuffer_mini.frag, the terrain G-buffer pass): vp16, then per instance
    // position (xyz), quaternion (xyzw), uniform scale 1. No textures, no fragment uniforms.
    void DrawGbuf(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, GpuPipeline& pipe, const float* positions_xyz, const float* quats_xyzw, int count, const float* vp16, const float* scales = nullptr, const float* slots = nullptr);   // scales: one uniform scale per instance (nullptr = 1)
    // #119 spike: instanced draws. BeginInstanced binds `pipe` (hub_inst.vert + prop.frag: vertex slot 0 = this mesh, slot 1 = `inst`, 8 floats per instance:
    // position xyz + scale, quaternion xyzw), the mesh index buffer, the rock / vegetation / own textures and the sun UBO; DrawInstancedRange then draws instances
    // [first, first + count) of `inst` (one call per run of visible tiles).
    void BeginInstanced(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, GpuPipeline& pipe, const GpuStaticBuffer& inst, const float* vp16, const float* sun32, bool samplers = true, bool sun_ubo = true, bool three_samplers = false);   // three_samplers: a triplanar mesh binds the usual three too, its own texture at slot 2
    void DrawInstancedRange(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, uint32_t first, uint32_t count);
private:
    bool FinishInit();
    int lod_n_ = 0; uint32_t lod_first_[MAX_LODS] = {}, lod_count_[MAX_LODS] = {};
    PropMesh    mesh_;
    GpuPipeline pipeline_;
    bool cull_back_ = false;
    const GpuTexture* cut_nrm_ = nullptr;
    // Real per-mesh texture (PropMesh::has_custom_tex) — separate GPU
    // resource per PropRenderer instance, unlike the two PropTexShared
    // textures shared across all instances. Bound at set=2 binding=2,
    // always (even a dummy 1x1 white texture when unused) — HD520 sampler
    // binding-order rule: no gaps in fragment sampler slots.
    GpuTexture  tex_custom_;
    const GpuTexture* shared_tex_ = nullptr;   // a texture owned by someone else (cache), bound instead of tex_custom_; never shut down here
    bool        triplanar_ = false;
    const GpuTexture* shared_normal_ = nullptr;
    bool        custom_owned_ = false;   // false: the shared 1x1 white texture is bound instead of tex_custom_
    const GpuTexture& CustomTex() const;
};
