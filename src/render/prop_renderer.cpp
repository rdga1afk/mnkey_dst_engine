// PropRenderer — per-instance rock prop draw (up to MAX_PROPS per frame, no malloc).
#include <algorithm>
#include <monkey_dust/render/prop_renderer.h>
#include <monkey_dust/render/prop_tex_shared.h>
#include <monkey_dust/render/gpu_pass_view.h>
#include <cstring>
#include <cstdio>

// Declaration-only include (STB_IMAGE_IMPLEMENTATION lives in
// stb_image_impl.cpp) — needed here only for stbi_image_free() after
// uploading PropMesh::custom_tex_rgba to the GPU below.
#include "stb_image.h"

#include <SDL3/SDL_gpu.h>

bool PropRenderer::Init(const char* glb_path, float layer) {
    if (!glb_path) {
        fprintf(stdout, "[PropRenderer] No GLB path supplied — prop draw disabled\n");
        return false;
    }

    if (!mesh_.LoadGLB(glb_path, layer)) {
        fprintf(stdout, "[PropRenderer] GLB load failed — prop draw disabled\n");
        return false;
    }
    return FinishInit();
}

// One 1x1 white texture for every PropRenderer without a texture of its own (a texture upload per renderer cost a GPU submit each, #119).
static GpuTexture& SharedWhite() {
    static GpuTexture t;
    static bool ready = false;
    if (!ready) { static const uint8_t white1x1[4] = {255, 255, 255, 255}; t.InitFromMemory(white1x1, 1, 1, GpuSamplerDesc{}); ready = true; }
    return t;
}

// A flat normal (0.5, 0.5, 1) for a triplanar feature without a normal map.
static GpuTexture& SharedFlatNormal() {
    static GpuTexture t;
    static bool ready = false;
    if (!ready) { static const uint8_t flat1x1[4] = {128, 128, 255, 255}; t.InitFromMemory(flat1x1, 1, 1, GpuSamplerDesc{}); ready = true; }
    return t;
}

const GpuTexture& PropRenderer::CustomTex() const { return shared_tex_ ? *shared_tex_ : (custom_owned_ ? tex_custom_ : SharedWhite()); }

bool PropRenderer::SetCustomTexture(const char* path) {
    GpuSamplerDesc sd; sd.gen_mipmap = true;
    GpuTexture t;
    if (!t.InitFromFile(path, sd)) return false;
    if (custom_owned_) tex_custom_.Shutdown();
    tex_custom_ = t;
    custom_owned_ = true;
    return true;
}

bool PropRenderer::InitFromOgreMesh(const std::string& stored_path, float scale, float layer, float tile_u, float tile_v) {
    std::vector<PropVertex> v; std::vector<uint32_t> i;
    if (!LoadOgreStaticMesh(stored_path, scale, layer, v, i)) return false;
    if (tile_u != 1.0f || tile_v != 1.0f) for (PropVertex& x : v) { x.u *= tile_u; x.v *= tile_v; }
    WeldVertices(v, i);
    fprintf(stdout, "[PropRenderer] Ogre mesh %zu verts / %zu idx: %s\n", v.size(), i.size(), stored_path.c_str());
    return InitFromArrays(v.data(), (uint32_t)v.size(), i.data(), (uint32_t)i.size());
}

GpuPipeline::Desc PropRenderer::PipelineDesc(bool triplanar, bool cut, bool cull_back) {
    GpuPipeline::Desc pd;
    pd.vert_path = "shaders/prop.vert";
    pd.frag_path = triplanar ? "shaders/prop_tri.frag" : (cut ? "shaders/prop_cut.frag" : "shaders/prop.frag");

    // PropVertex: pos(loc=0,off=0,F3) + normal(loc=1,off=12,F3) + uv(loc=2,off=24,F2)
    // + layer(loc=3,off=32,F1), stride=36.
    pd.layout.count      = 4;
    pd.layout.stride     = 36;
    pd.layout.attribs[0] = { 0,  0, GpuAttribFmt::F3 };  // aPos
    pd.layout.attribs[1] = { 1, 12, GpuAttribFmt::F3 };  // aNormal
    pd.layout.attribs[2] = { 2, 24, GpuAttribFmt::F2 };  // aUV
    pd.layout.attribs[3] = { 3, 32, GpuAttribFmt::F1 };  // aLayer

    pd.raster.depth_test  = true;
    pd.raster.depth_write = true;
    pd.raster.cull_back   = cull_back;   // front_face CCW (HAL): checked on the Hub buildings
    pd.has_depth_target   = true;

    pd.vert_uniform_bufs = 1;  // slot 0: PropVert UBO (80 bytes: mat4 vp + vec4 model_pos_scale)
    pd.frag_uniform_bufs = 1;  // slot 0: PropFrag UBO (32 bytes: sun_dir_str + ambient)
    pd.frag_samplers     = triplanar ? 2 : (cut ? 4 : 3);  // triplanar: 0=diffuse, 1=normal; else 0=tex_rock, 1=tex_veg (PropTexShared), 2=tex_custom (per-instance)
    return pd;
}

// The six variants (diffuse / cut-out / triplanar x one / two sides) made once at start: InitFromArrays then finds them in the pipeline cache
// instead of creating one at a zone load (town: a 26 ms first-use frame). Kept alive for the process, so their cache entries stay.
void PropRenderer::PrewarmPipelines() {
    static GpuPipeline s_warm[6]; static bool done = false;
    if (done) return;
    done = true;
    int k = 0;
    for (int v = 0; v < 3; ++v) for (int c = 0; c < 2; ++c) s_warm[k++].Create(PipelineDesc(v == 2, v == 1, c == 1));
}

bool PropRenderer::InitFromArrays(const PropVertex* verts, uint32_t vert_count, const uint32_t* idx, uint32_t idx_count) {
    if (!mesh_.LoadFromArrays(verts, vert_count, idx, idx_count)) return false;
    return FinishInit();
}

bool PropRenderer::FinishInit() {
    PropTexShared::Get().Init();  // idempotent; shared across all PropRenderer instances

    // task propmesh-materials (2026-08-02): upload the mesh's own embedded
    // texture (if any) as a dedicated per-instance GPU texture. Always
    // create SOME texture here (1x1 white dummy when the mesh has none) —
    // HD520 sampler binding-order rule: fragment sampler slots must be
    // bound contiguously from 0 every draw, a missing binding at slot 2
    // silently reads garbage on this hardware (see CLAUDE.md checklist).
    if (mesh_.has_custom_tex && mesh_.custom_tex_rgba) {
        GpuSamplerDesc sd;
        sd.gen_mipmap = true;
        tex_custom_.InitFromMemory(mesh_.custom_tex_rgba, mesh_.custom_tex_w,
                                    mesh_.custom_tex_h, sd);
        custom_owned_ = true;
        stbi_image_free(mesh_.custom_tex_rgba);
        mesh_.custom_tex_rgba = nullptr;  // ownership transferred to the GPU; avoid double free in PropMesh::Shutdown
    } else {
        SharedWhite();   // not owned: CustomTex() returns the shared 1x1 white
    }

    const GpuPipeline::Desc pd = PipelineDesc(triplanar_, cut_nrm_ != nullptr, cull_back_);

    if (!pipeline_.Create(pd)) {
        fprintf(stderr, "[PropRenderer] Pipeline creation failed\n");
        mesh_.Shutdown();
        return false;
    }

    return true;
}

void PropRenderer::Shutdown() {
    pipeline_.Destroy();
    mesh_.Shutdown();
    if (custom_owned_) tex_custom_.Shutdown();
    custom_owned_ = false;
}

// Vertex UBO layout (std140, 128 bytes):
//   mat4 vp              — 64 bytes
//   vec4 model_pos_scale — 16 bytes (xyz=world pos, w=scale)
//   vec4 anim_params     — 16 bytes (x=time, y=mode, z=mesh_height, w=phase)
//   vec4 model_normal    — 16 bytes (xyz=terrain normal; (0,1,0) = no tilt, G-2)
//   vec4 model_quat      — 16 bytes (xyzw; w==0 = unused, falls back to model_normal tilt)
// 128B is the documented push-constant ceiling on this project's target
// hardware (CLAUDE.md's Intel HD 520 checklist) — right at the limit, not
// over it; verified live before this became the shipped size.
struct alignas(16) PropVertUBO {
    float vp[16];              // 64 bytes
    float model_pos_scale[4];  // 16 bytes
    float anim_params[4];      // 16 bytes
    float model_normal[4];     // 16 bytes
    float model_quat[4];       // 16 bytes
};
static_assert(sizeof(PropVertUBO) == 128, "PropVertUBO size mismatch");

void PropRenderer::DrawRaw(
    SDL_GPURenderPass*    rp,
    md::GpuCommandBufferHandle cmd,
    const float* positions_xyz,
    int          count,
    const float* vp16,
    const float* sun32,
    float        scale,
    float        anim_mode,
    float        anim_time,
    const float* normals_xyz,
    const float* quats_xyzw,
    const float* scales,
    const uint8_t* lods)
{
    if (!mesh_.loaded || count <= 0) return;
    if (count > MAX_PROPS) count = MAX_PROPS;

    if (!pipeline_.SDLPipeline()) return;
    if (!mesh_.vbo.SDLBuffer() || !mesh_.ibo.SDLBuffer()) return;

    // Bind pipeline + mesh buffers once.
    GpuPassView pv = GpuPassView::FromRaw(rp, cmd);
    pv.BindPipeline(&pipeline_);
    pv.BindVertexBuffer(&mesh_.vbo);

    SDL_GPUIndexElementSize idx_size = mesh_.indices_u16
        ? SDL_GPU_INDEXELEMENTSIZE_16BIT
        : SDL_GPU_INDEXELEMENTSIZE_32BIT;
    pv.BindIndexBuffer(&mesh_.ibo, idx_size);

    // Bind rock+veg samplers (PropTexShared) + this instance's own texture
    // (tex_custom_ — real per-mesh diffuse when PropMesh::has_custom_tex,
    // else the 1x1 white dummy from Init()) — aLayer picks between all 3 in
    // prop.frag. All 3 slots always bound together (HD520: no gaps).
    PropTexShared& pt = PropTexShared::Get();
    if (triplanar_) {
        const GpuTexture& nm = shared_normal_ ? *shared_normal_ : SharedFlatNormal();
        SDL_GPUTextureSamplerBinding sb[2] = { { CustomTex().SDLTexture(), CustomTex().SDLSampler() }, { nm.SDLTexture(), nm.SDLSampler() } };
        pv.BindFragmentSamplers(0, sb, 2);
    } else if (pt.ready) {
        SDL_GPUTextureSamplerBinding sb[4] = {
            { pt.tex_rock->SDLTexture(),   pt.tex_rock->SDLSampler()   },
            { pt.tex_veg->SDLTexture(),    pt.tex_veg->SDLSampler()    },
            { CustomTex().SDLTexture(),    CustomTex().SDLSampler()    },
            { cut_nrm_ ? cut_nrm_->SDLTexture() : nullptr, cut_nrm_ ? cut_nrm_->SDLSampler() : nullptr },
        };
        pv.BindFragmentSamplers(0, sb, cut_nrm_ ? 4 : 3);
    }

    // Push fragment UBO once (sun params are shared for all props).
    pv.PushFragmentUniforms(0, sun32, 32);

    // Per-instance draws (no malloc, fixed UBO stack).
    PropVertUBO v_ubo;
    memcpy(v_ubo.vp, vp16, 64);

    // mesh_height from AABB (y-extent in model space, before scale)
    float mesh_h = mesh_.aabb_y_max - mesh_.aabb_y_min;

    v_ubo.anim_params[0] = anim_time;
    v_ubo.anim_params[1] = anim_mode;
    v_ubo.anim_params[2] = mesh_h;

    for (int i = 0; i < count; ++i) {
        const float* p = positions_xyz + i * 3;
        v_ubo.model_pos_scale[0] = p[0];
        v_ubo.model_pos_scale[1] = p[1];
        v_ubo.model_pos_scale[2] = p[2];
        v_ubo.model_pos_scale[3] = scales ? scales[i] : scale;
        v_ubo.anim_params[3] = (p[0] * 0.31f + p[2] * 0.17f);
        if (normals_xyz) {
            const float* n = normals_xyz + i * 3;
            v_ubo.model_normal[0] = n[0];
            v_ubo.model_normal[1] = n[1];
            v_ubo.model_normal[2] = n[2];
        } else {
            v_ubo.model_normal[0] = 0.f;
            v_ubo.model_normal[1] = 1.f;
            v_ubo.model_normal[2] = 0.f;
        }
        v_ubo.model_normal[3] = 0.f;

        if (quats_xyzw) {
            memcpy(v_ubo.model_quat, quats_xyzw + i * 4, 16);
        } else {
            v_ubo.model_quat[0] = 0.f;
            v_ubo.model_quat[1] = 0.f;
            v_ubo.model_quat[2] = 0.f;
            v_ubo.model_quat[3] = 0.f;  // w==0 -> shader falls back to model_normal tilt
        }

        pv.PushVertexUniforms(0, &v_ubo, sizeof(v_ubo));
        const int lv = (lods && lod_n_ > 0) ? std::min<int>(lods[i], lod_n_ - 1) : 0;
        if (lod_n_ > 0) pv.DrawIndexed(lod_count_[lv], 1, lod_first_[lv], 0, 0);
        else pv.DrawIndexed(mesh_.index_count, 1, 0, 0, 0);
    }
}

void PropRenderer::SetLods(const uint32_t* first, const uint32_t* count, int levels) {
    lod_n_ = std::min(levels, MAX_LODS);
    for (int k = 0; k < lod_n_; ++k) { lod_first_[k] = first[k]; lod_count_[k] = count[k]; }
}

void PropRenderer::DrawGbuf(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, GpuPipeline& pipe, const float* positions_xyz, const float* quats_xyzw, int count, const float* vp16, const float* scales, const float* slots) {
    if (!mesh_.loaded || count <= 0 || !pipe.SDLPipeline()) return;
    if (!mesh_.vbo.SDLBuffer() || !mesh_.ibo.SDLBuffer()) return;
    GpuPassView pv = GpuPassView::FromRaw(rp, cmd);
    pv.BindPipeline(&pipe);
    pv.BindVertexBuffer(&mesh_.vbo);
    pv.BindIndexBuffer(&mesh_.ibo, mesh_.indices_u16 ? SDL_GPU_INDEXELEMENTSIZE_16BIT : SDL_GPU_INDEXELEMENTSIZE_32BIT);
    struct alignas(16) FeatureVertUBO { float vp[16]; float pos_scale[4]; float quat[4]; float slot[4]; } u;
    u.slot[1] = u.slot[2] = u.slot[3] = 0.f;
    memcpy(u.vp, vp16, 64);
    for (int i = 0; i < count; ++i) {
        u.pos_scale[0] = positions_xyz[i * 3]; u.pos_scale[1] = positions_xyz[i * 3 + 1]; u.pos_scale[2] = positions_xyz[i * 3 + 2]; u.pos_scale[3] = scales ? scales[i] : 1.f;
        memcpy(u.quat, quats_xyzw + i * 4, 16);
        u.slot[0] = slots ? slots[i] : 0.f;
        pv.PushVertexUniforms(0, &u, sizeof(u));
        pv.DrawIndexed(mesh_.index_count, 1, 0, 0, 0);
    }
}

void PropRenderer::BeginInstanced(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, GpuPipeline& pipe, const GpuStaticBuffer& inst, const float* vp16, const float* sun32, bool samplers, bool sun_ubo, bool three_samplers) {
    if (!mesh_.loaded || !pipe.SDLPipeline() || !mesh_.vbo.SDLBuffer() || !mesh_.ibo.SDLBuffer() || !inst.SDLBuffer()) return;
    GpuPassView pv = GpuPassView::FromRaw(rp, cmd);
    pv.BindPipeline(&pipe);
    pv.BindVertexBuffer(&mesh_.vbo);
    pv.BindVertexBufferAt(1, &inst);
    pv.BindIndexBuffer(&mesh_.ibo, mesh_.indices_u16 ? SDL_GPU_INDEXELEMENTSIZE_16BIT : SDL_GPU_INDEXELEMENTSIZE_32BIT);
    PropTexShared& pt = PropTexShared::Get();
    if (samplers && triplanar_ && !three_samplers) {
        const GpuTexture& nm = shared_normal_ ? *shared_normal_ : SharedFlatNormal();
        SDL_GPUTextureSamplerBinding sb[2] = { { CustomTex().SDLTexture(), CustomTex().SDLSampler() }, { nm.SDLTexture(), nm.SDLSampler() } };
        pv.BindFragmentSamplers(0, sb, 2);
    } else if (samplers && pt.ready) {
        SDL_GPUTextureSamplerBinding sb[3] = {
            { pt.tex_rock->SDLTexture(), pt.tex_rock->SDLSampler() },
            { pt.tex_veg->SDLTexture(),  pt.tex_veg->SDLSampler()  },
            { CustomTex().SDLTexture(),  CustomTex().SDLSampler()  },
        };
        pv.BindFragmentSamplers(0, sb, 3);
    }
    if (sun_ubo) pv.PushFragmentUniforms(0, sun32, 32);
    pv.PushVertexUniforms(0, vp16, 64);
}

void PropRenderer::DrawInstancedRange(SDL_GPURenderPass* rp, md::GpuCommandBufferHandle cmd, uint32_t first, uint32_t count) {
    if (!mesh_.loaded || count == 0) return;
    GpuPassView::FromRaw(rp, cmd).DrawIndexed(mesh_.index_count, count, 0, 0, first);
}
