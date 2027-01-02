#include <monkey_dust/core/load_tick.h>
#include <monkey_dust/render/terrain_world_heightmap.h>
#include <monkey_dust/render/gpu_compute.h>
#include <monkey_dust/render/gpu_copy_pass.h>
#include <monkey_dust/render/gpu_sampler_texture.h>
#include <monkey_dust/render/gpu_hal_free_functions.h>
#include <monkey_dust/render/gpu_device.h>
#include <monkey_dust/world/terrain_gen.h>
#include <monkey_dust/world/chunk_def.h>
#include <monkey_dust/world/terrain_chunk.h>  // TERRAIN_GRID
#include <cstdio>
#include <cstdlib>
#include <cmath>

namespace {

// Debug: downloads mip 0 of an NxN texture (bpp bytes/texel) to a raw file, row-major, row = z.
void DumpTexture(md::GpuDeviceHandle dev, SDL_GPUTexture* tex, int N, Uint32 bpp, const char* path, const char* what) {
    const Uint32 bytes = (Uint32)N * (Uint32)N * bpp;
    SDL_GPUTransferBufferCreateInfo tbi{};
    tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tbi.size  = bytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &tbi);
    md::GpuCommandBufferHandle dcmd = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(dcmd);
    SDL_GPUTextureRegion reg{};
    reg.texture = tex; reg.w = (Uint32)N; reg.h = (Uint32)N; reg.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = tb; dst.pixels_per_row = (Uint32)N; dst.rows_per_layer = (Uint32)N;
    SDL_DownloadFromGPUTexture(cp, &reg, &dst);
    SDL_EndGPUCopyPass(cp);
    md::GpuFenceHandle dfence = md::GpuDevice::Get().SubmitAndAcquireFence(dcmd);
    if (dfence) { md::GpuDevice::Get().WaitForFence(dfence); md::GpuDevice::Get().ReleaseFence(dfence); }
    if (void* mp = SDL_MapGPUTransferBuffer(dev, tb, false)) {
        if (FILE* f = fopen(path, "wb")) { fwrite(mp, 1, bytes, f); fclose(f); }
        SDL_UnmapGPUTransferBuffer(dev, tb);
        fprintf(stderr, "[TerrainWorldHeightmap] %s texture dumped: %s (%u bytes)\n", what, path, bytes);
    }
    SDL_ReleaseGPUTransferBuffer(dev, tb);
}
// Field order matches shaders/terrain_worldmap_normal_bake.comp's
// NormalBakeUBO exactly (std140).
struct NormalBakeUBO {
    float world_params[4]; // x=worldExtent_m, y=resTexels, z=heightRange_m, w=heightMin_m
    float mode_params[4];  // x = MD_NORMAL_BAKE mode: 0 one-sided forward difference, 1 central difference, 2 Sobel 3x3, 3 Kenshi fan (default)
};
// Kenshi's real world is a fixed 64x64 zone grid (documented in
// terrain_gen.h's own "Terrain Atlas API" comment) -- not derived from
// any runtime state, safe to hardcode same as that header already does.
constexpr int kWorldZones = 64;

// Maps a world-grid sample index (0..kWorldZones*TERRAIN_GRID) to (zone
// index, local col/row 0..TERRAIN_GRID) -- zones share their boundary
// vertex (zone Z's col=TERRAIN_GRID == zone Z+1's col=0), so only the
// very last global sample needs the "clamp into the last zone's last
// col" special case. Same convention TerrainQuadtreeRenderer::
// s_sample_and_pack (terrain_quadtree_renderer.cpp) already uses for a
// windowed region, generalised here to the whole world at once.
void SampleIndexToZone(int gi, int& zi, int& local) {
    zi    = gi / TERRAIN_GRID;
    local = gi % TERRAIN_GRID;
    if (zi >= kWorldZones) { zi = kWorldZones - 1; local = TERRAIN_GRID; }
}
} // namespace

bool TerrainWorldHeightmap::Init(md::GpuDeviceHandle dev) {
    if (!TerrainAtlas_Loaded()) {
        fprintf(stderr, "[TerrainWorldHeightmap] TerrainAtlas not loaded\n");
        return false;
    }

    const int N = kWorldZones * TERRAIN_GRID + 1; // 8193
    world_extent_ = (float)kWorldZones * CHUNK_SIZE;
    res_ = N;

    // Transient CPU buffers -- freed after upload, not stored on the
    // instance (unlike the old windowed system, this only ever runs
    // once, so there is no need to keep scratch storage resident).
    float* h_tmp = (float*)malloc(sizeof(float) * (size_t)N * (size_t)N);
    if (!h_tmp) {
        fprintf(stderr, "[TerrainWorldHeightmap] h_tmp alloc failed (%dx%d)\n", N, N);
        return false;
    }

    float hmin = 1e9f, hmax = -1e9f;
    for (int row = 0; row < N; ++row) {
        if ((row & 1023) == 1023) md::LoadTick("world heightmap rows");
        int zzi, lrow; SampleIndexToZone(row, zzi, lrow);
        for (int col = 0; col < N; ++col) {
            int zxi, lcol; SampleIndexToZone(col, zxi, lcol);
            float h = TerrainAtlas_GetHeight(zxi, zzi, lcol, lrow);
            h_tmp[(size_t)row * N + col] = h;
            if (h < hmin) hmin = h;
            if (h > hmax) hmax = h;
        }
    }
    float range = hmax - hmin;
    if (range < 1.f) range = 1.f;
    height_min_ = hmin;
    height_max_ = hmin + range;

    // Pack as raw uint16 -- R16_UNORM, direct/lossless, no byte-split
    // packing (see header doc comment for why this differs from the old
    // windowed system's RGBA8 R+G-byte hack).
    uint16_t* h16 = (uint16_t*)malloc(sizeof(uint16_t) * (size_t)N * (size_t)N);
    if (!h16) {
        free(h_tmp);
        fprintf(stderr, "[TerrainWorldHeightmap] h16 alloc failed (%dx%d)\n", N, N);
        return false;
    }
    for (size_t i = 0; i < (size_t)N * (size_t)N; ++i) {
        if ((i & ((1u << 23) - 1)) == ((1u << 23) - 1)) md::LoadTick("world heightmap packing");
        float norm = (h_tmp[i] - hmin) / range;
        uint32_t v = (uint32_t)(norm * 65535.f + 0.5f);
        if (v > 65535u) v = 65535u;
        h16[i] = (uint16_t)v;
    }
    free(h_tmp);

    // #398 mip-chain removal (2026-08-23): this texture is ALWAYS sampled
    // at explicit textureLod(..., 0.0) in the live vertex shader path
    // (terrain_quadtree.vert's SampleHeightFrac/SampleNormal) -- geomorph's
    // "coarse" sample is a resample at a DIFFERENT WORLD POSITION on this
    // same LOD 0, not a different mip level. The one reader that COULD use
    // mip>0 (TerrainVtPageCache's page-fill compute, via TH_SampleHeightFrac's
    // explicit lod param) was provably dead in every exercised path (VT
    // cache disabled 2026-08-09) and the class itself was deleted entirely
    // in БОРГ-TERRAIN-2 (2026-09-13). Full mip chain was previously
    // floor(log2(N))+1 (14 levels for N=8193) -- ~44MB of never-sampled
    // GPU memory. If VT paging is ever revived, restore that formula here.
    const uint32_t kNumLevels = 1;
    GpuSamplerDesc tex_sdesc;
    tex_sdesc.min_filter = GpuSamplerDesc::Filter::LINEAR; // mipmap_mode moot with 1 level
    tex_sdesc.mag_filter = GpuSamplerDesc::Filter::LINEAR;
    tex_sdesc.wrap_s     = GpuSamplerDesc::Wrap::CLAMP_TO_EDGE;
    tex_sdesc.wrap_t     = GpuSamplerDesc::Wrap::CLAMP_TO_EDGE;
    tex_sdesc.gen_mipmap = false; // -> CreateSDLSampler's max_lod=0, matches kNumLevels=1
    // COLOR_TARGET usage (added internally by InitRenderTarget) is required
    // by SDL_GenerateMipmapsForGPUTexture even though this texture is never
    // bound as an actual pipeline color attachment anywhere -- matches
    // GpuTexture::InitFromMemory's own gen_mipmap path, same requirement.
    if (!tex_.InitRenderTarget(N, N, tex_sdesc, SDL_GPU_TEXTUREFORMAT_R16_UNORM)) {
        fprintf(stderr, "[TerrainWorldHeightmap] SDL_CreateGPUTexture(R16_UNORM, %dx%d) failed: %s\n",
                N, N, SDL_GetError());
        free(h16);
        return false;
    }
    if (!tex_.SDLSampler()) {
        fprintf(stderr, "[TerrainWorldHeightmap] sampler create failed: %s\n", SDL_GetError());
        free(h16);
        tex_.Shutdown();
        return false;
    }

    SDL_GPUTransferBufferCreateInfo tbi{};
    tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbi.size  = (Uint32)((size_t)N * (size_t)N * sizeof(uint16_t));
    SDL_GPUTransferBuffer* tb = GpuCreateTransferBuffer(dev, &tbi);
    if (!tb) {
        fprintf(stderr, "[TerrainWorldHeightmap] transfer buffer create failed: %s\n", SDL_GetError());
        free(h16);
        tex_.Shutdown();
        return false;
    }
    void* ptr = GpuMapTransfer(tb, false);
    if (ptr) memcpy(ptr, h16, (size_t)N * (size_t)N * sizeof(uint16_t));
    GpuUnmapTransfer(tb);
    free(h16);

    md::GpuCommandBufferHandle cmd = md::GpuDevice::Get().AcquireCommandBuffer();
    GpuCopyPass cp;
    cp.Begin(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row   = (Uint32)N;
    src.rows_per_layer   = (Uint32)N;
    SDL_GPUTextureRegion dst{};
    dst.texture = tex_.SDLTexture();
    dst.w = (Uint32)N; dst.h = (Uint32)N; dst.d = 1;
    cp.UploadTexture(src, dst, false);
    cp.End();
    // #398: no SDL_GenerateMipmapsForGPUTexture call -- single level only,
    // see kNumLevels=1's doc comment above.
    md::GpuDevice::Get().Submit(cmd);
    md::LoadTick("world heightmap upload");
    GpuReleaseTransferBuffer(dev, tb);

    fprintf(stderr, "[TerrainWorldHeightmap] ready: %dx%d R16_UNORM, %u mips, height=[%.2f,%.2f]m, extent=%.1fm\n",
            N, N, kNumLevels, height_min_, height_max_, world_extent_);
    if (const char* hp = std::getenv("MD_HEIGHT_DUMP"))  // debug: raw R16_UNORM height texture, N*N*2 bytes
        DumpTexture(dev, tex_.SDLTexture(), N, 2u, hp, "height");

    // Full-variant Phase 3 (serene-pondering-teapot.md): bake the
    // world-wide normal texture now, once, right after the height texture
    // is ready -- same "one-time startup cost" class as everything above,
    // not a per-frame or per-window operation.
    //
    // 2026-08-29 (task #556 falsification test, docs/research/
    // OGRE_NEXT_TERRA_NORMAL_MIP_DEEPSEEK_RESEARCH.md): this texture briefly
    // got a real mip chain (14 levels) so a coarse/distant node's vertices
    // could sample a pre-filtered normal instead of one raw native texel --
    // meant to fix "cliff speckle" undersampling on coarse mesh tiers.
    //
    // Removed 2026-09-23 (this session's bake/live terrain-shading
    // discrepancy review, unrelated task -- found while investigating a
    // different bug): #556 predates TERRAIN_FLAT_LOD_PLAN.md's fixed-depth
    // quadtree migration (БОРГ-TERRAIN-1). Under kFlatLodDepth (terrain_
    // quadtree.cpp), every node's texelSize is provably identical to this
    // texture's native texel size -- confirmed across all three live draw
    // paths that read this texture (terrain_quadtree.vert's 3 pipelines,
    // terrain_quadtree_batched.vert's real DrawBatched call in game/src/
    // render/npc_render_frame_prep.cpp, terrain_quadtree_boundary.vert's
    // editor wireframe) -- so the LOD #556 introduced was mathematically
    // always 0, and mip levels 1-13 (~45MB) were never sampled by anything.
    // Back to a single level, same pattern tex_ (the height texture) itself
    // already uses since #398 -- see that field's own doc comment above.
    const Uint32 normal_num_levels = 1;
    {
        GpuSamplerDesc normal_sdesc;
        normal_sdesc.min_filter = GpuSamplerDesc::Filter::LINEAR;
        normal_sdesc.mag_filter = GpuSamplerDesc::Filter::LINEAR;
        normal_sdesc.wrap_s     = GpuSamplerDesc::Wrap::CLAMP_TO_EDGE;
        normal_sdesc.wrap_t     = GpuSamplerDesc::Wrap::CLAMP_TO_EDGE;
        normal_sdesc.gen_mipmap = false; // -> CreateSDLSampler's max_lod=0, matches normal_num_levels=1
        const SDL_GPUTextureUsageFlags normal_usage =
            SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE
            | SDL_GPU_TEXTUREUSAGE_SAMPLER
            | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET; // required by SDL_GenerateMipmapsForGPUTexture below, same as tex_'s own (now-unused) mip path
        if (!normal_tex_.InitCompute(N, N, SDL_GPU_TEXTUREFORMAT_R8G8_SNORM,
                                      normal_usage, normal_num_levels, normal_sdesc)) {
            fprintf(stderr, "[TerrainWorldHeightmap] normal texture create failed: %s\n", SDL_GetError());
            tex_.Shutdown();
            return false;
        }
        if (!normal_tex_.SDLSampler()) {
            fprintf(stderr, "[TerrainWorldHeightmap] normal sampler create failed: %s\n", SDL_GetError());
            normal_tex_.Shutdown();
            tex_.Shutdown();
            return false;
        }

        GpuComputePipeline bake_pipeline;
        GpuComputePipeline::Desc pd{};
        pd.glsl_path           = "shaders/terrain_worldmap_normal_bake.comp";
        pd.num_uniform_buffers = 1;
        pd.num_samplers        = 1;
        pd.num_readwrite_storage_textures = 1;
        pd.threadcount_x = 8; pd.threadcount_y = 8; pd.threadcount_z = 1;
        if (!bake_pipeline.Create(pd)) {
            fprintf(stderr, "[TerrainWorldHeightmap] normal bake compute pipeline create failed\n");
            normal_tex_.Shutdown();
            tex_.Shutdown();
            return false;
        }

        md::GpuCommandBufferHandle bcmd = SDL_AcquireGPUCommandBuffer(dev);
        GpuComputePass::StorageBindings sb;
        sb.cmd = bcmd;
        sb.rw_textures[0] = { normal_tex_.SDLTexture(), false };
        sb.num_rw_textures = 1;

        GpuComputePass pass;
        pass.Begin(&bake_pipeline, sb);
        if (pass.SDLPass()) {
            SDL_GPUTextureSamplerBinding samp{};
            samp.texture = tex_.SDLTexture();
            samp.sampler = tex_.SDLSampler();
            pass.BindSamplers(0, &samp, 1);

            NormalBakeUBO nubo{};
            nubo.world_params[0] = world_extent_;
            nubo.world_params[1] = (float)N;
            nubo.world_params[2] = height_max_ - height_min_;
            nubo.world_params[3] = height_min_;
            // Debug/A-B switch (Kenshi divergence fix, docs/TERRAIN_SURFACE_PLAN_2026-10-02.md): the bake runs once at load, so an
            // environment variable at start is enough. 0 = as before (one-sided forward difference, half-texel shifted),
            // 1 = central difference, 2 = Sobel 3x3, 3 = Kenshi 6-neighbour triangle fan (docs/research/KENSHI_TERRAIN_NORMAL_RE.md).
            // Default 3 (Kenshi formula, verified over the full map); 0 = the previous bake.
            {
                const char* m = std::getenv("MD_NORMAL_BAKE");
                int mode = (m && m[0] >= '0' && m[0] <= '3') ? (m[0] - '0') : 3;
                nubo.mode_params[0] = (float)mode;
                fprintf(stderr, "[TerrainWorldHeightmap] normal bake mode %d (MD_NORMAL_BAKE: 0 forward, 1 central, 2 Sobel 3x3, 3 Kenshi fan)\n", mode);
            }
            pass.PushUniforms(0, &nubo, sizeof(nubo));

            uint32_t g = (uint32_t)((N + 7) / 8);
            pass.Dispatch(g, g, 1);
            pass.End();
            // normal_num_levels=1 (see this texture's doc comment above) --
            // no SDL_GenerateMipmapsForGPUTexture call, single level only,
            // same as tex_'s own (#398) pattern.
        } else {
            fprintf(stderr, "[TerrainWorldHeightmap] normal bake SDL_BeginGPUComputePass failed: %s\n", SDL_GetError());
        }
        md::GpuFenceHandle fence = md::GpuDevice::Get().SubmitAndAcquireFence(bcmd);
        if (fence) {
            md::GpuDevice::Get().WaitForFence(fence);
            md::LoadTick("world normal bake");
            md::GpuDevice::Get().ReleaseFence(fence);
        }
        bake_pipeline.Destroy();

        // Debug (verification against a CPU reference): MD_NORMAL_BAKE_DUMP=<file> writes the raw R8G8_SNORM texture (N*N*2 bytes, row = z).
        if (const char* dump_path = std::getenv("MD_NORMAL_BAKE_DUMP"))
            DumpTexture(dev, normal_tex_.SDLTexture(), N, 2u, dump_path, "normal");

        fprintf(stderr, "[TerrainWorldHeightmap] normal bake done: %dx%d RG8_SNORM, %u mips\n", N, N, normal_num_levels);
    }

    return true;
}

void TerrainWorldHeightmap::Shutdown(md::GpuDeviceHandle dev) {
    (void)dev;
    normal_tex_.Shutdown();
    tex_.Shutdown();
}
