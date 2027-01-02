#include <monkey_dust/nav/nav_world.h>
#include <monkey_dust/nav/navtile.h>
#include <monkey_dust/platform/md_log.h>
#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace md::nav {
namespace {
constexpr int kMaxTiles = 64;
constexpr double kUnloadS = 20.0;
constexpr uint32_t kCacheMagic = 0x3154564eu;   // "NVT1"
double NowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string CacheDir() {
    const char* xdg = std::getenv("XDG_CACHE_HOME"); const char* home = std::getenv("HOME");
    std::string base = xdg && *xdg ? xdg : (home ? std::string(home) + "/.cache" : std::string("."));
    return base + "/monkey_dust/navtiles-v1";
}
struct CacheHead { uint32_t magic; int32_t size; uint64_t src_size; int64_t src_mtime; };
}  // namespace

NavWorld& NavWorld::Get() { static NavWorld w; return w; }

void NavWorld::SetEnabled(bool on, const std::string& kenshi_dir) {
    if (on == enabled_) return;
    if (!on) { Shutdown(); return; }
    dir_ = kenshi_dir;
    nav_ = dtAllocNavMesh();
    dtNavMeshParams p; std::memset(&p, 0, sizeof p);
    p.tileWidth = navtile::kZoneMetres; p.tileHeight = navtile::kZoneMetres; p.maxTiles = kMaxTiles; p.maxPolys = 1 << 16;
    if (!nav_ || dtStatusFailed(nav_->init(&p))) { MD_LOG(MD_LOG_WARNING, "[NavWorld] navmesh init failed"); dtFreeNavMesh(nav_); nav_ = nullptr; return; }
    query_ = dtAllocNavMeshQuery(); query_->init(nav_, 65535);
    sliced_ = dtAllocNavMeshQuery(); sliced_->init(nav_, 65535);
    stop_ = false; stats_ = Stats{};
    worker_ = std::thread([this] { WorkerMain(); });
    enabled_ = true;
}

void NavWorld::Shutdown() {
    if (worker_.joinable()) { { std::lock_guard<std::mutex> lk(mu_); stop_ = true; } cv_.notify_all(); worker_.join(); }
    results_.clear(); requests_.clear(); pending_.clear(); live_.clear();
    if (query_) { dtFreeNavMeshQuery(query_); query_ = nullptr; }
    if (sliced_) { dtFreeNavMeshQuery(sliced_); sliced_ = nullptr; }
    DropSearches();
    if (nav_) { dtFreeNavMesh(nav_); nav_ = nullptr; }
    enabled_ = false; stats_ = Stats{};
}

void NavWorld::WorkerMain() {
    for (;;) {
        std::pair<int, int> t;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [this] { return stop_ || !requests_.empty(); });
            if (stop_) return;
            t = requests_.front(); requests_.pop_front();
        }
        const auto t0 = std::chrono::steady_clock::now();
        Built b{t.first, t.second, 0, false, false, 0.0, 0.0}; unsigned char* data = nullptr; int dsz = 0;
        char name[96]; std::snprintf(name, sizeof name, "/data/newland/land/navtiles/tile%d.%d.hkt", t.first, t.second);
        const std::string src = dir_ + name; char cname[64]; std::snprintf(cname, sizeof cname, "/tile%d.%d.bin", t.first, t.second);
        const std::string cache = CacheDir() + cname;
        std::error_code ec; const uint64_t ssz = std::filesystem::exists(src, ec) ? (uint64_t)std::filesystem::file_size(src, ec) : 0;
        const int64_t smt = ssz ? (int64_t)std::filesystem::last_write_time(src, ec).time_since_epoch().count() : 0;
        if (ssz) {
            std::ifstream in(cache, std::ios::binary); CacheHead h{};
            if (in && in.read((char*)&h, sizeof h) && h.magic == kCacheMagic && h.src_size == ssz && h.src_mtime == smt && h.size >= 0) {
                if (h.size == 0) { b.from_cache = true; }
                else if (unsigned char* d = (unsigned char*)dtAlloc((size_t)h.size, DT_ALLOC_PERM)) {
                    if (in.read((char*)d, h.size)) { data = d; dsz = h.size; b.from_cache = true; } else dtFree(d);
                }
            }
            if (!b.from_cache) {
                std::vector<navtile::Section> secs; std::string err;
                if (!navtile::LoadTile(dir_, t.first, t.second, secs, err)) MD_LOG(MD_LOG_WARNING, "[NavWorld] tile %d.%d: %s", t.first, t.second, err.c_str());
                else {
                    for (const navtile::Section& s : secs) {
                        if (s.building) continue;
                        int np = 0;
                        if (!navtile::BuildTileData(s, t.first, t.second, &data, &dsz, &np, nullptr, err)) { MD_LOG(MD_LOG_WARNING, "[NavWorld] tile %d.%d build: %s", t.first, t.second, err.c_str()); data = nullptr; dsz = 0; }
                        break;   // the ground section is the first
                    }
                    std::filesystem::create_directories(CacheDir(), ec);
                    std::ofstream out(cache, std::ios::binary | std::ios::trunc); CacheHead hh{kCacheMagic, dsz, ssz, smt};
                    out.write((const char*)&hh, sizeof hh); if (dsz) out.write((const char*)data, dsz);
                }
            }
        }
        b.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        b.empty = data == nullptr;
        if (data) {
            const auto a0 = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> nl(nav_mu_);
            dtTileRef ref = 0;
            if (dtStatusFailed(nav_->addTile(data, dsz, DT_TILE_FREE_DATA, 0, &ref))) { dtFree(data); b.empty = true; MD_LOG(MD_LOG_WARNING, "[NavWorld] addTile %d.%d failed", b.x, b.y); }
            else b.ref = ref;
            b.add_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a0).count();
        }
        std::lock_guard<std::mutex> lk(mu_);
        results_.push_back(b);
    }
}

void NavWorld::Tick(float cam_x, float cam_z) {
    if (!enabled_) return;
    const double now = NowS();
    struct TickTimer { double t0; double& mx; ~TickTimer() { mx = std::max(mx, (NowS() - t0) * 1000.0); } } tick_timer{now, stats_.max_tick_ms};
    const int cx = navtile::TileOf(cam_x), cz = navtile::TileOf(cam_z);
    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
        const int x = cx + dx, z = cz + dz;
        if (x < 0 || z < 0 || x >= navtile::kTiles || z >= navtile::kTiles) continue;
        bool known = false;
        for (Live& l : live_) if (l.x == x && l.y == z) { l.last_wanted_s = now; known = true; break; }
        if (known) continue;
        for (auto& p : pending_) if (p.first == x && p.second == z) { known = true; break; }
        if (known) continue;
        pending_.emplace_back(x, z);
        { std::lock_guard<std::mutex> lk(mu_); requests_.emplace_back(x, z); }
        cv_.notify_one();
    }
    Built b{}; bool have = false;
    { std::lock_guard<std::mutex> lk(mu_); if (!results_.empty()) { b = results_.front(); results_.erase(results_.begin()); have = true; } }
    if (have) {
        pending_.erase(std::remove(pending_.begin(), pending_.end(), std::make_pair(b.x, b.y)), pending_.end());
        stats_.last_worker_ms = b.ms; stats_.max_worker_ms = std::max(stats_.max_worker_ms, b.ms); if (b.from_cache) ++stats_.cache_hits;
        live_.push_back(Live{b.x, b.y, b.ref, now, b.empty}); ++stats_.loaded_total;
        stats_.last_add_ms = b.add_ms; stats_.max_add_ms = std::max(stats_.max_add_ms, b.add_ms);
    }
    for (size_t i = 0; i < live_.size(); ++i) {
        if (now - live_[i].last_wanted_s <= kUnloadS) continue;
        if (live_[i].ref) {
            std::unique_lock<std::mutex> nl(nav_mu_, std::try_to_lock);
            if (!nl.owns_lock()) break;   // the worker is adding a tile: next frame
            unsigned char* d = nullptr; int sz = 0; nav_->removeTile(live_[i].ref, &d, &sz); if (d) dtFree(d);
        }
        live_.erase(live_.begin() + (long)i); ++stats_.unloaded_total; break;
    }
    int n = 0; for (const Live& l : live_) if (l.ref) ++n;
    stats_.tiles_live = n; stats_.tiles_requested = (int)pending_.size();
}

namespace {
// both searches: the same filter, ends and straight path. The filter is static because a search in parts keeps its address.
const dtQueryFilter& WalkFilter() {
    static const dtQueryFilter f = [] { dtQueryFilter v; v.setIncludeFlags(1); v.setExcludeFlags(0); return v; }();
    return f;
}
bool FindEnds(const dtNavMeshQuery& q, const float* a, const float* b, dtPolyRef& ra, dtPolyRef& rb, float* pa, float* pb) {
    // The caller gives no height, so «nearest» in three dimensions from height 0 would take a lower polygon up to the box width away over the one at the
    // position itself: look right under the position first, and only without a polygon there within 20 m.
    ra = 0; rb = 0;
    for (const float half : {1.f, 20.f}) {
        const float ext[3] = {half, 600.f, half};
        if (!ra) q.findNearestPoly(a, ext, &WalkFilter(), &ra, pa);
        if (!rb) q.findNearestPoly(b, ext, &WalkFilter(), &rb, pb);
    }
    return ra && rb;
}
bool Straight(const dtNavMeshQuery& q, const dtPolyRef* path, int np, dtPolyRef rb, const float* pa, const float* pb, float* out, int max_pts, int* n_pts, bool* complete) {
    if (np <= 0) return false;
    static unsigned char fl[256]; static dtPolyRef pr[256]; static float sp[256 * 3];
    int ns = 0; q.findStraightPath(pa, pb, path, np, sp, fl, pr, &ns, std::min(max_pts, 256));
    for (int i = 0; i < ns * 3; ++i) out[i] = sp[i];
    *n_pts = ns; if (complete) *complete = path[np - 1] == rb;
    return ns > 0;
}
constexpr int kMaxPathPolys = 2048;
}  // namespace

bool NavWorld::FindPath(float ax, float az, float bx, float bz, float* out, int max_pts, int* n_pts, bool* complete, bool* busy) {
    *n_pts = 0; if (complete) *complete = false; if (busy) *busy = false;
    if (!enabled_ || !query_ || max_pts < 2) return false;
    std::unique_lock<std::mutex> nl(nav_mu_, std::try_to_lock);
    if (!nl.owns_lock()) { if (busy) *busy = true; return false; }
    const float a[3] = {ax, 0.f, az}, b[3] = {bx, 0.f, bz};
    dtPolyRef ra, rb; float pa[3], pb[3];
    if (!FindEnds(*query_, a, b, ra, rb, pa, pb)) return false;
    static dtPolyRef path[kMaxPathPolys]; int np = 0;
    query_->findPath(ra, rb, pa, pb, &WalkFilter(), path, &np, kMaxPathPolys);
    return Straight(*query_, path, np, rb, pa, pb, out, max_pts, n_pts, complete);
}

void NavWorld::DropSearches() {
    for (Search& s : search_) s = Search{};
    path_steps_left_ = 0;
}

void NavWorld::NewPathTick(int steps) {
    ++path_tick_;
    path_steps_left_ = steps;
    for (Search& s : search_) if (s.used && s.seen + 1 < path_tick_) s = Search{};
}

bool NavWorld::FindPathSliced(float ax, float az, float bx, float bz, float* out, int max_pts, int* n_pts, bool* complete, bool* busy) {
    *n_pts = 0; if (complete) *complete = false; *busy = false;
    if (!enabled_ || !sliced_ || max_pts < 2) return false;
    std::unique_lock<std::mutex> nl(nav_mu_, std::try_to_lock);
    if (!nl.owns_lock()) { *busy = true; return false; }
    // the same search: the asker stands while it waits, so the start moves by no more than the ground snap does
    Search* s = nullptr; Search* spare = nullptr; const Search* head = nullptr;
    for (Search& e : search_) {
        if (!e.used) { if (!spare) spare = &e; continue; }
        if (std::fabs(e.a[0] - ax) < 1.f && std::fabs(e.a[1] - az) < 1.f && std::fabs(e.b[0] - bx) < 0.1f && std::fabs(e.b[1] - bz) < 0.1f) s = &e;
    }
    const float a[3] = {ax, 0.f, az}, b[3] = {bx, 0.f, bz};
    dtPolyRef ra, rb; float pa[3], pb[3];
    if (!s) {
        if (!FindEnds(*sliced_, a, b, ra, rb, pa, pb)) return false;   // no polygon: known at once, nothing to queue
        *busy = true;
        if (!spare) return false;                                      // the table is full: asked again later
        s = spare; *s = Search{{ax, az}, {bx, bz}, ++path_order_, path_tick_, true, false};
    }
    *busy = true;
    s->seen = path_tick_;
    for (const Search& e : search_) if (e.used && (!head || e.order < head->order)) head = &e;
    if (s != head || path_steps_left_ <= 0) return false;
    const float sa[3] = {s->a[0], 0.f, s->a[1]}, sb[3] = {s->b[0], 0.f, s->b[1]};
    if (!FindEnds(*sliced_, sa, sb, ra, rb, pa, pb)) { *s = Search{}; *busy = false; return false; }
    if (!s->started) {
        if (dtStatusFailed(sliced_->initSlicedFindPath(ra, rb, pa, pb, &WalkFilter()))) { *s = Search{}; *busy = false; return false; }
        s->started = true;
    }
    int done = 0;
    const dtStatus st = sliced_->updateSlicedFindPath(path_steps_left_, &done);
    path_steps_left_ -= done; path_steps_ += done;
    if (dtStatusInProgress(st)) return false;
    if (dtStatusFailed(st)) { s->started = false; return false; }   // a tile went away under the search: start it again
    static dtPolyRef path[kMaxPathPolys]; int np = 0;
    sliced_->finalizeSlicedFindPath(path, &np, kMaxPathPolys);
    *s = Search{}; *busy = false;
    return Straight(*sliced_, path, np, rb, pa, pb, out, max_pts, n_pts, complete);
}

}  // namespace md::nav
