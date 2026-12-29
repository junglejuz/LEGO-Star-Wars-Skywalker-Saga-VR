#include "game/game_api.h"
#include "managed9.h"
#include "device9_forward.h"
#include <atomic>
#include <array>
#include <vector>
#include <string>
#include <unordered_map>
#include <algorithm>
#include <cstring>
#include <type_traits>
#include <chrono>
#include <cstdio>
#include <windows.h>
#include "core/util/log.h"
#include "core/util/wait_ledger.h"
namespace bvr::aa::managed9 {
namespace {
std::atomic<unsigned> g_startShadowK{1};   // vrcore: ShadowDetail at device creation (game's saved setting)
// R1 (2026-11-20): Brotherhood may lock MANAGED buffers with DISCARD / NOOVERWRITE and from worker threads. Retail
// D3D9 ignores those flags on managed buffers; the old facade refused them (D3DERR_INVALIDCALL) and refused a draw
// while any thread held a lock. Counters + live switches (aa m9 lenient on|off, dyntwins on|off) to prove it.
std::atomic<bool> lenient{true},dynamicTwins{false};
struct Stats{std::atomic<uint64_t> flagLocks{},flagRefused{},nested{},busyRefused{},crossThread{},uploadLocked{},uploadRefused{},
 bufUploads{},bufBytes{},bufMicros{},texUploads{},texMicros{},syncFail{},drawFail{},createdVB[4]{},createdIB[4]{},dynVB{},dynIB{};} stats;
std::atomic<DWORD> drawThread{};std::atomic<unsigned> failLogs{};
SRWLOCK mapLock=SRWLOCK_INIT;
struct Shared{Shared(){AcquireSRWLockShared(&mapLock);}~Shared(){ReleaseSRWLockShared(&mapLock);}};
struct Exclusive{Exclusive(){AcquireSRWLockExclusive(&mapLock);}~Exclusive(){ReleaseSRWLockExclusive(&mapLock);}};
uint64_t micros(){return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
// R24 OCCVIS (JJ 2026-11-20: T-poses + missing feet AO only in the band the RIGHT eye alone sees; the centred lens fixes both):
// the culling never reads the camera or the renderer's camera copy (R23 watches: only shader-constant uploads), so the suspect
// is GPU OCCLUSION QUERIES (playbook FAIL-STR-025): on the update (left) frame a character outside the left eye's picture draws
// 0 pixels -> "hidden" -> not animated. Occlusion queries are wrapped: counts per frame eye, and `aa acb occ <mode>`:
// 0 off, 1 = a zero answer for a query issued in a LEFT frame reads as visible, 2 = in any stereo frame.
std::atomic<int> frameEye{0}, occMode{0}; std::atomic<uint64_t> cxAddWrites{};
std::atomic<unsigned> shadowShaders{};
std::atomic<uint64_t> occCreated{}, occIssued[3]{}, occZero[3]{}, occForced{}, eventQueries{}, occAlternating{};
// D10 OCCTAG (JJ 2026-11-22: lantern glows through buildings / flickering / wrong depth, LEFT eye only): mode 3 forces a left-frame
// zero to visible when the same query OBJECT's last right answer saw pixels - if the game hands query objects to different lights each
// frame, that forces random glows on. Each query notes the pixel shader of the first draw between Begin and End (hash cached with the
// shader HELD, so a freed address is never reused) and its draw / primitive count. `aa m9 occ probe` = 4 s table per (issue eye, PS);
// `aa m9 occ keep <ps>` = queries drawn with that PS are never forced (acbvr.ini OccKeep, comma list).
// D5g: who writes c129 - (start register, count) histogram + last value per kind, logged in status.
struct CxKind { UINT r{}, n{}; uint64_t count{}; float last[4]{}; }; CxKind cxKinds[8]; unsigned cxKindN{};
void note_cx_write(UINT r, UINT n, const float* v) { for (unsigned i = 0; i < cxKindN; ++i) if (cxKinds[i].r == r && cxKinds[i].n == n) { ++cxKinds[i].count; if (v) memcpy(cxKinds[i].last, v, 16); return; }
 if (cxKindN < 8) { auto& k = cxKinds[cxKindN++]; k.r = r; k.n = n; k.count = 1; if (v) memcpy(k.last, v, 16); } }
class OccQuery;
std::atomic<OccQuery*> openQuery{};
std::atomic<bool> occTag{false};
std::unordered_map<IDirect3DPixelShader9*, std::pair<ComPtr<IDirect3DPixelShader9>, uint64_t>> occPsCache;
std::vector<uint64_t> occKeep; std::atomic<uint64_t> occKept{}; std::string occIni;
struct OccProbeRow { uint64_t issues{}, zero{}, forced{}, kept{}, answerSum{}, prims{}, draws{}, untagged{}; };
std::unordered_map<uint64_t, OccProbeRow> occProbe[3]; uint64_t occProbeUntil{}; bool occProbing{};
uint64_t occ_ps_hash(IDirect3DPixelShader9* ps) {
 if (!ps) return 0; auto it = occPsCache.find(ps); if (it != occPsCache.end()) return it->second.second;
 UINT n{}; uint64_t h = 0;
 if (SUCCEEDED(ps->GetFunction(nullptr, &n)) && n >= 8 && n <= 262144 && !(n % 4)) { std::vector<unsigned char> b(n);
  if (SUCCEEDED(ps->GetFunction(b.data(), &n))) { h = 1469598103934665603ull; for (auto c : b) { h ^= c; h *= 1099511628211ull; } } }
 occPsCache.emplace(ps, std::make_pair(ComPtr<IDirect3DPixelShader9>(ps), h)); return h;
}
void occ_probe_dump() {
 occProbing = false; static const char* en[3] = {"L", "flat", "R"};
 for (int e = 0; e < 3; ++e) { std::vector<std::pair<uint64_t, OccProbeRow>> v(occProbe[e].begin(), occProbe[e].end());
  std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.issues > b.second.issues; });
  for (size_t i = 0; i < v.size() && i < 16; ++i) { const auto& r = v[i].second;
   BVR_LOG("[aa occprobe] eye %s PS %016llx: answers %llu zero %llu forced %llu kept %llu | mean pixels %.0f | draws/query %.1f prims/query %.1f%s",
    en[e], (unsigned long long)v[i].first, r.issues, r.zero, r.forced, r.kept, r.issues ? double(r.answerSum) / r.issues : 0.,
    r.issues ? double(r.draws) / r.issues : 0., r.issues ? double(r.prims) / r.issues : 0., r.untagged ? " (no draw seen)" : ""); }
  occProbe[e].clear(); }
 BVR_LOG("[aa occprobe] done (keep list %zu shader(s), kept so far %llu)", occKeep.size(), occKept.load());
}
class OccQuery final : public IDirect3DQuery9 {
 std::atomic<ULONG> refs{1}; ComPtr<IDirect3DQuery9> realQ; IDirect3DDevice9* owner; int eye{}, prevIssueEye{}; bool rightSaw{};
 uint64_t ps{}; unsigned draws{}, prims{}; bool answered{true};
public:
 void note_draw(IDirect3DDevice9* real, UINT c) { if (!draws++ && occTag.load(std::memory_order_relaxed)) { ComPtr<IDirect3DPixelShader9> p; if (SUCCEEDED(real->GetPixelShader(&p))) ps = occ_ps_hash(p.Get()); } prims += c; }
 OccQuery(IDirect3DQuery9* q, IDirect3DDevice9* d) : realQ(q), owner(d) { ++occCreated; }
 HRESULT WINAPI QueryInterface(REFIID riid, void** out) override {
  if (!out) return E_POINTER;
  if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DQuery9)) { *out = this; AddRef(); return S_OK; }
  return realQ->QueryInterface(riid, out);
 }
 ULONG WINAPI AddRef() override { return ++refs; }
 ULONG WINAPI Release() override { const ULONG r = --refs; if (!r) delete this; return r; }
 HRESULT WINAPI GetDevice(IDirect3DDevice9** d) override { if (!d) return D3DERR_INVALIDCALL; *d = owner; owner->AddRef(); return D3D_OK; }
 D3DQUERYTYPE WINAPI GetType() override { return realQ->GetType(); }
 DWORD WINAPI GetDataSize() override { return realQ->GetDataSize(); }
 HRESULT WINAPI Issue(DWORD flags) override {
  if (flags & D3DISSUE_BEGIN) { ps = 0; draws = prims = 0; openQuery.store(this, std::memory_order_relaxed); }
  if (flags & D3DISSUE_END) { OccQuery* self = this; openQuery.compare_exchange_strong(self, nullptr); answered = false; prevIssueEye = eye; eye = frameEye.load(std::memory_order_relaxed); ++occIssued[eye < 0 ? 0 : eye > 0 ? 2 : 1]; if (eye != 0 && prevIssueEye == -eye) ++occAlternating; }
  return realQ->Issue(flags);
 }
 HRESULT WINAPI GetData(void* data, DWORD size, DWORD flags) override {
  const bool timed = ::bvr::waits::on(); const double t0 = timed ? ::bvr::waits::now_ms() : 0;
  const HRESULT hr = realQ->GetData(data, size, flags);
  if (timed) ::bvr::waits::wait(::bvr::waits::kOccGetData, ::bvr::waits::now_ms() - t0, hr == S_FALSE);
  if (hr == S_OK && data && size >= 4 && eye > 0) rightSaw = *static_cast<DWORD*>(data) != 0;   // P1 OCCVIS3: what the RIGHT eye saw last
  const bool first = hr == S_OK && data && size >= 4 && !answered; if (first) answered = true;
  const DWORD raw = hr == S_OK && data && size >= 4 ? *static_cast<DWORD*>(data) : 0;
  bool forcedNow = false, keptNow = false;
  if (hr == S_OK && data && size >= 4 && *static_cast<DWORD*>(data) == 0) {
   ++occZero[eye < 0 ? 0 : eye > 0 ? 2 : 1];
   const int m = occMode.load(std::memory_order_relaxed);
   const bool wouldForce = (m == 1 && eye < 0) || (m == 2 && eye != 0) || (m == 3 && eye < 0 && rightSaw);
   if (wouldForce && ps && !occKeep.empty() && std::find(occKeep.begin(), occKeep.end(), ps) != occKeep.end()) { keptNow = true; if (first) ++occKept; }
   else if (wouldForce) { *static_cast<DWORD*>(data) = 1000; ++occForced; forcedNow = true; }
  }
  if (first && occProbing) {
   auto& r = occProbe[eye < 0 ? 0 : eye > 0 ? 2 : 1][ps]; ++r.issues; r.answerSum += raw; r.draws += draws; r.prims += prims;
   if (!raw) ++r.zero; if (forcedNow) ++r.forced; if (keptNow) ++r.kept; if (!draws) ++r.untagged;
   if (::GetTickCount64() > occProbeUntil) occ_probe_dump();
  }
  // mode 3 (P1, 2026-11-20): mode 1 drew every truly hidden object too (right frame 16 -> 12 ms with it off). Force a LEFT-frame
  // zero to visible only when this query object's last RIGHT-frame answer saw pixels (valid if objects keep their query: see
  // the alternating counter in [aa occ]).
  return hr;
 }
};
// P1 PERF: event queries are how a D3D9 game usually waits for the GPU (frame limiting / resource reuse). Same transparent
// wrapper shape as OccQuery; only GetData is timed.
class EventQuery final : public IDirect3DQuery9 {
 std::atomic<ULONG> refs{1}; ComPtr<IDirect3DQuery9> realQ; IDirect3DDevice9* owner;
public:
 EventQuery(IDirect3DQuery9* q, IDirect3DDevice9* d) : realQ(q), owner(d) {}
 HRESULT WINAPI QueryInterface(REFIID riid, void** out) override {
  if (!out) return E_POINTER;
  if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DQuery9)) { *out = this; AddRef(); return S_OK; }
  return realQ->QueryInterface(riid, out);
 }
 ULONG WINAPI AddRef() override { return ++refs; }
 ULONG WINAPI Release() override { const ULONG r = --refs; if (!r) delete this; return r; }
 HRESULT WINAPI GetDevice(IDirect3DDevice9** d) override { if (!d) return D3DERR_INVALIDCALL; *d = owner; owner->AddRef(); return D3D_OK; }
 D3DQUERYTYPE WINAPI GetType() override { return realQ->GetType(); }
 DWORD WINAPI GetDataSize() override { return realQ->GetDataSize(); }
 HRESULT WINAPI Issue(DWORD flags) override { return realQ->Issue(flags); }
 HRESULT WINAPI GetData(void* data, DWORD size, DWORD flags) override {
  if (!::bvr::waits::on()) return realQ->GetData(data, size, flags);
  const double t0 = ::bvr::waits::now_ms(); const HRESULT hr = realQ->GetData(data, size, flags);
  ::bvr::waits::wait(::bvr::waits::kEventGetData, ::bvr::waits::now_ms() - t0, hr == S_FALSE);
  return hr;
 }
};
class Device;
struct Resource {
 Device* device; DWORD usage; std::atomic<bool> dirty{true};
 Resource(Device*,DWORD); virtual ~Resource();
 virtual IUnknown* object()=0; virtual IUnknown* gpu()=0;
 virtual HRESULT upload()=0; virtual void retain()=0; virtual void drop()=0;
 virtual DWORD lod() const {return 0;}
 virtual bool copy_bytes(UINT,UINT,void*) const {return false;}
 void changed();
};
class Surface;
std::unordered_map<IDirect3DDevice9*,Device*> devices;
std::unordered_map<IDirect3DSurface9*,Surface*> surfaces;
std::unordered_map<IDirect3DSurface9*,Surface*> nativeSurfaces;
class Device final : public DeviceForward {
 std::atomic<ULONG> refs{1}; unsigned children{}; bool clearing{};
public:
 ComPtr<IDirect3DDevice9Ex> ex;
 ComPtr<IDirect3D9> factory;
 ComPtr<IDirect3DStateBlock9> initialState;
 // D7 SHADOWRES (JJ 2026-11-22: "sharper bands everywhere"): the game's sun-shadow atlas (4:1 render target, 4096x1024 at the
 // game's setting) and its depth partner are created k x bigger each way at creation (acbvr.ini ShadowDetail 1..4, read once:
 // takes effect at game start). While that atlas is the bound target, the game's viewports / scissors / clear rects are scaled
 // x k and GetViewport returns what it asked for. Readers sample in 0..1 coordinates (unchanged). Lesson SKVR2 SR2: check that
 // EVERY caster pass follows (character shadows) before making it a default.
 // v2 (2026-11-22, after v1 broke the engine's render-target pool: 127 atlas creations a second + flickering lights): the game's
 // atlas stays EXACTLY as asked (pool lookups by size match again); a k x bigger TWIN is made beside it and swapped in at every
 // bind (render target, depth, texture). Same for 4:1 depth textures / surfaces (v1 left the depth small = invalid D3D9 pair).
 // The game's object is held (AddRef) so its address cannot be reused; pairs whose game object only we still hold are pruned.
 // LIVE (JJ 2026-11-22 "build it now"): every game 4:1 atlas / depth is tracked even at 1x; a slider change rebuilds the twins at
 // the new size on the render thread (apply_pending at the next SetRenderTarget while no twin is bound). k 1 = no twins.
 struct Twin { ComPtr<IUnknown> gameObj; ComPtr<IUnknown> bigHold; IDirect3DBaseTexture9* bigTex{}; IDirect3DSurface9* bigNative{}; IDirect3DSurface9* gameSurf{}; IDirect3DBaseTexture9* gameTex{};
  D3DFORMAT fmt{}; D3DMULTISAMPLE_TYPE ms{}; DWORD msq{}; BOOL discard{}; };
 std::vector<Twin> twins; std::unordered_map<IDirect3DSurface9*,IDirect3DSurface9*> bigOfSurf, gameOfSurf; std::unordered_map<IDirect3DBaseTexture9*,IDirect3DBaseTexture9*> bigOfTex, gameOfTex;
 bool shadowBound{}; UINT shadowK{1}; UINT maxK{4}; /* JJ 2026-11-22: "3 is the maximum necessary"; 2026-11-23 radial bands: 4 = the GPU limit (4 x 4096 = 16384) allowed */ bool shadowKRead{}; D3DVIEWPORT9 askedVp{}; bool makingTwin{}; std::atomic<UINT> pendingK{0};
 unsigned shadowVps{}, shadowClears{}, twinsMade{}, twinsPruned{};
 IDirect3DSurface9* big_surf(IDirect3DSurface9* s){if(!s||bigOfSurf.empty())return s;auto i=bigOfSurf.find(s);return i==bigOfSurf.end()?s:i->second;}
 IDirect3DBaseTexture9* big_tex(IDirect3DBaseTexture9* t){if(!t||bigOfTex.empty())return t;auto i=bigOfTex.find(t);return i==bigOfTex.end()?t:i->second;}
 void unmap(Twin& w){if(w.bigNative){bigOfSurf.erase(w.gameSurf);gameOfSurf.erase(w.bigNative);}if(w.gameTex&&w.bigTex){bigOfTex.erase(w.gameTex);gameOfTex.erase(w.bigTex);}
  w.bigHold.Reset();w.bigTex=nullptr;w.bigNative=nullptr;}
 void prune_twins(){
  for(size_t i=0;i<twins.size();){auto& w=twins[i];w.gameObj->AddRef();const ULONG n=w.gameObj->Release();   // n == 1: only our hold is left
   if(n<=1){unmap(w);twins.erase(twins.begin()+i);++twinsPruned;}else ++i;}}
 bool make_big(Twin& w,UINT k){   // the k x copy of one tracked game object; false = refused (game size used)
  if(k<=1)return true;
  if(w.gameTex){D3DSURFACE_DESC d{};if(FAILED(w.gameSurf->GetDesc(&d)))return false;ComPtr<IDirect3DTexture9> big;ComPtr<IDirect3DSurface9> bs;
   if(FAILED(real->CreateTexture(d.Width*k,d.Height*k,1,d.Usage,d.Format,d.Pool,&big,nullptr))||FAILED(big->GetSurfaceLevel(0,&bs)))return false;
   w.bigHold=big;w.bigTex=big.Get();w.bigNative=bs.Get();bigOfTex[w.gameTex]=w.bigTex;gameOfTex[w.bigTex]=w.gameTex;}
  else{D3DSURFACE_DESC d{};if(FAILED(w.gameSurf->GetDesc(&d)))return false;ComPtr<IDirect3DSurface9> big;makingTwin=true;
   const auto hb=CreateDepthStencilSurface(d.Width*k,d.Height*k,w.fmt,w.ms,w.msq,w.discard,&big,nullptr);makingTwin=false;if(FAILED(hb)||!big)return false;
   w.bigHold=big;w.bigNative=native_surface(big.Get());}
  bigOfSurf[w.gameSurf]=w.bigNative;gameOfSurf[w.bigNative]=w.gameSurf;return true;}
 void track(IUnknown* game,IDirect3DSurface9* gs,IDirect3DBaseTexture9* gt,const char* what,UINT w0,UINT h0,D3DFORMAT f,D3DMULTISAMPLE_TYPE ms=D3DMULTISAMPLE_NONE,DWORD msq=0,BOOL disc=FALSE){
  prune_twins();Twin w;w.gameObj=game;w.gameSurf=gs;w.gameTex=gt;w.fmt=f;w.ms=ms;w.msq=msq;w.discard=disc;const UINT k=shadow_k();const bool ok=make_big(w,k);
  twins.push_back(std::move(w));++twinsMade;
  if(twinsMade<=8||twinsMade%50==0)BVR_LOG("[d3d9 shadowres] %s %ux%u fmt %d tracked, detail x%u%s (tracked %u, pruned %u, live %u)",what,w0,h0,int(f),k,ok?"":" - copy REFUSED, game size",twinsMade,twinsPruned,unsigned(twins.size()));}
 void apply_pending(){
  const UINT k=pendingK.exchange(0);if(!k||k==shadowK)return;prune_twins();
  for(auto& w:twins)unmap(w);shadowK=k;unsigned made=0,refused=0;for(auto& w:twins){if(k>1){if(make_big(w,k))++made;else ++refused;}}
  BVR_LOG("[d3d9 shadowres] LIVE: shadow detail x%u - %u copies rebuilt, %u refused (tracked %u)",k,made,refused,unsigned(twins.size()));}
 static bool shadow_size(UINT w,UINT h){return w>=1024&&w==4*h;}
 UINT shadow_k(){
  if(!shadowKRead){shadowKRead=true;   // vrcore: start value handed over by the game (set_start_shadow_detail); ACBVR read it from a broken ini path
   shadowK=std::clamp<UINT>(g_startShadowK.load(),1,4);D3DCAPS9 c{};
   if(SUCCEEDED(real->GetDeviceCaps(&c)))while(maxK>1&&4096*maxK>c.MaxTextureWidth)--maxK;shadowK=std::min(shadowK,maxK);
   BVR_LOG("[d3d9 shadowres] shadow detail x%u (max x%u, max texture width %lu)",shadowK,maxK,c.MaxTextureWidth);}
  return shadowK;}
 void request_k(UINT k){shadow_k();pendingK=std::clamp<UINT>(k,1,maxK);}
 HRESULT WINAPI SetViewport(const D3DVIEWPORT9* v) override {
  if(!shadowBound||!v)return real->SetViewport(v);askedVp=*v;D3DVIEWPORT9 s=*v;s.X*=shadowK;s.Y*=shadowK;s.Width*=shadowK;s.Height*=shadowK;
  if(shadowVps++<12)BVR_LOG("[d3d9 shadowres] viewport %lu,%lu %lux%lu -> %lu,%lu %lux%lu",v->X,v->Y,v->Width,v->Height,s.X,s.Y,s.Width,s.Height);return real->SetViewport(&s);}
 HRESULT WINAPI GetViewport(D3DVIEWPORT9* v) override {if(shadowBound&&v){*v=askedVp;return S_OK;}return real->GetViewport(v);}
 HRESULT WINAPI SetScissorRect(const RECT* r) override {if(!shadowBound||!r)return real->SetScissorRect(r);RECT s{LONG(r->left*shadowK),LONG(r->top*shadowK),LONG(r->right*shadowK),LONG(r->bottom*shadowK)};return real->SetScissorRect(&s);}
 HRESULT WINAPI Clear(DWORD n,const D3DRECT* r,DWORD f,D3DCOLOR c,float z,DWORD s) override {
  if(!shadowBound||!n||!r)return real->Clear(n,r,f,c,z,s);std::vector<D3DRECT> q(r,r+n);for(auto& x:q){x.x1*=shadowK;x.y1*=shadowK;x.x2*=shadowK;x.y2*=shadowK;}
  ++shadowClears;return real->Clear(n,q.data(),f,c,z,s);}
 std::unordered_map<IUnknown*,Resource*> logical,gpuObjects;
 std::array<ComPtr<IUnknown>,21> textures{}; std::array<DWORD,21> samplerLod{},samplerMip{};
 std::array<ComPtr<IUnknown>,16> streams{}; ComPtr<IUnknown> indices,depth;
 bool dirtyBound{}, recording{}; std::vector<ComPtr<IUnknown>> recorded;
 std::array<DWORD,21> recordedLod{},recordedMip{};std::array<bool,21> lodRecorded{},mipRecorded{};
 explicit Device(IDirect3DDevice9Ex* d):ex(d) {real=d;devices[this]=this;d->CreateStateBlock(D3DSBT_ALL,&initialState);}
 ~Device(){devices.erase(this);}
 // R28 SHADOWSCAN (JJ: far sun shadows switch sharp / soft as the head turns; not a screen pass -> inside the material shaders):
 // log every pixel shader whose constant table names g_ShadowCascadesRangesMin (the cascade selection), with its FNV-1a hash
 // (same hash as the fxstep / psdump tools) so one can be dumped with `aa psdump <hash>`.
 HRESULT WINAPI CreatePixelShader(CONST DWORD* fn, IDirect3DPixelShader9** out) override {
  const HRESULT hr = real->CreatePixelShader(fn, out);
  if (SUCCEEDED(hr) && fn) {
   size_t n = 1; while (n < 65536 && fn[n] != 0x0000FFFF) { const DWORD t = fn[n]; n += (t & 0xFFFF) == 0xFFFE ? 1 + ((t >> 16) & 0x7FFF) : 1 + ((t >> 24) & 0xF); }
   const size_t bytes = (n + 1) * 4;   // token walk (comment blocks may hold 0x0000FFFF), same length as GetFunction
   const char* b = reinterpret_cast<const char*>(fn); static const char key[] = "g_ShadowCascadesRangesMin";
   bool hit = false; for (size_t i = 0; i + sizeof key - 1 <= bytes && !hit; ++i) hit = !memcmp(b + i, key, sizeof key - 1);
   if (hit) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < bytes; ++i) { h ^= static_cast<unsigned char>(b[i]); h *= 1099511628211ull; }
    const unsigned k = ++shadowShaders; if (k <= 40) BVR_LOG("[aa shadowscan] pixel shader %016llx uses the shadow cascade ranges (%zu bytes, #%u)", (unsigned long long)h, bytes, k); }
  }
  return hr;
 }
 // D5f HUDCX: count game writes covering PS c129 (the Scaleform colour-transform ADD register) so the HUD lane can tell whether the
 // game set it during the HUD or a scene shader left it there (purple / white HUD, 2026-11-23).
 HRESULT WINAPI SetPixelShaderConstantF(UINT r, const float* v, UINT n) override { if (r <= 129 && r + n > 129) { cxAddWrites.fetch_add(1, std::memory_order_relaxed); note_cx_write(r, n, v ? v + (129 - r) * 4 : nullptr); } return real->SetPixelShaderConstantF(r, v, n); }
 HRESULT WINAPI CreateQuery(D3DQUERYTYPE type, IDirect3DQuery9** out) override {
  const HRESULT hr = real->CreateQuery(type, out);
  if (SUCCEEDED(hr) && out && *out && type == D3DQUERYTYPE_OCCLUSION) *out = new OccQuery(*out, this);   // R24 OCCVIS
  else if (SUCCEEDED(hr) && out && *out && type == D3DQUERYTYPE_EVENT) { *out = new EventQuery(*out, this); ++eventQueries; }   // P1 PERF
  return hr;
 }
 void internal_add(){++children;}
 void internal_drop(){--children;if(!children&&!refs&&!clearing)delete this;}
 Resource* find(IUnknown* r){if(!r)return nullptr;Shared g;auto i=logical.find(r);return i==logical.end()?nullptr:i->second;}
 Resource* find_gpu(IUnknown* r){if(!r)return nullptr;Shared g;auto i=gpuObjects.find(r);return i==gpuObjects.end()?nullptr:i->second;}
 template<class I> I* unwrap(I* r){if(auto* m=find(r))return static_cast<I*>(m->gpu());return r;}
 HRESULT sync(){
  drawThread=GetCurrentThreadId();
  if(!dirtyBound)return S_OK;
  auto update=[&](IUnknown* o){auto* r=find(o);return r&&r->dirty?r->upload():S_OK;};
  for(auto& t:textures){const auto h=update(t.Get());if(FAILED(h))return h;}for(auto& b:streams){const auto h=update(b.Get());if(FAILED(h))return h;}const auto h=update(indices.Get());if(FAILED(h))return h;
  for(unsigned i=0;i<textures.size();++i)if(auto* r=find(textures[i].Get())){const DWORD s=i<16?i:D3DDMAPSAMPLER+i-16;real->SetSamplerState(s,D3DSAMP_MAXMIPLEVEL,std::max(samplerLod[i],r->lod()));real->SetSamplerState(s,D3DSAMP_MIPFILTER,r->lod()&&samplerMip[i]==D3DTEXF_NONE?D3DTEXF_POINT:samplerMip[i]);}dirtyBound=false;return S_OK;
 }
 void refresh();
 void replace_auto_depth(){ComPtr<IDirect3DSurface9>s;D3DSURFACE_DESC d{};if(SUCCEEDED(real->GetDepthStencilSurface(&s))&&SUCCEEDED(s->GetDesc(&d))){ComPtr<IDirect3DSurface9> replacement;if(SUCCEEDED(CreateDepthStencilSurface(d.Width,d.Height,d.Format,d.MultiSampleType,d.MultiSampleQuality,FALSE,&replacement,nullptr)))SetDepthStencilSurface(replacement.Get());}}
 HRESULT WINAPI QueryInterface(REFIID i,void** o) override {if(!o)return E_POINTER;*o=nullptr;if(i!=__uuidof(IUnknown)&&i!=__uuidof(IDirect3DDevice9))return E_NOINTERFACE;*o=this;AddRef();return S_OK;}
 HRESULT WINAPI GetDirect3D(IDirect3D9** o) override {if(!o)return D3DERR_INVALIDCALL;if(!factory)return real->GetDirect3D(o);*o=factory.Get();(*o)->AddRef();return S_OK;}
 ULONG WINAPI AddRef() override {return ++refs;}
 ULONG WINAPI Release() override {const ULONG n=--refs;if(!n){clearing=true;for(auto& t:textures)t.Reset();for(auto& s:streams)s.Reset();indices.Reset();depth.Reset();recorded.clear();clearing=false;if(!children)delete this;}return n;}
 HRESULT WINAPI Reset(D3DPRESENT_PARAMETERS* p) override {
  // Ex Reset preserves allocations, including all CPU/GPU managed twins.
  for(auto& t:textures)t.Reset();for(auto& s:streams)s.Reset();indices.Reset();depth.Reset();recorded.clear();
  const auto h=ex->ResetEx(p,nullptr);if(SUCCEEDED(h)){if(initialState)initialState->Apply();D3DVIEWPORT9 vp{0,0,p->BackBufferWidth,p->BackBufferHeight,0,1};real->SetViewport(&vp);for(auto& [_,r]:logical)r->changed();samplerLod.fill(0);samplerMip.fill(D3DTEXF_NONE);replace_auto_depth();}return h;
 }
 HRESULT WINAPI EvictManagedResources() override {return S_OK;}
 HRESULT WINAPI CreateTexture(UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,IDirect3DTexture9**,HANDLE*) override;
 HRESULT WINAPI CreateCubeTexture(UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,IDirect3DCubeTexture9**,HANDLE*) override;
 HRESULT WINAPI CreateVolumeTexture(UINT,UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,IDirect3DVolumeTexture9**,HANDLE*) override;
 HRESULT WINAPI CreateVertexBuffer(UINT,DWORD,DWORD,D3DPOOL,IDirect3DVertexBuffer9**,HANDLE*) override;
 HRESULT WINAPI CreateIndexBuffer(UINT,DWORD,D3DFORMAT,D3DPOOL,IDirect3DIndexBuffer9**,HANDLE*) override;
 HRESULT WINAPI CreateDepthStencilSurface(UINT,UINT,D3DFORMAT,D3DMULTISAMPLE_TYPE,DWORD,BOOL,IDirect3DSurface9**,HANDLE*) override;
 HRESULT WINAPI SetDepthStencilSurface(IDirect3DSurface9* s) override {const auto h=real->SetDepthStencilSurface(big_surf(native_surface(s)));if(SUCCEEDED(h))depth=s;return h;}
 HRESULT WINAPI GetDepthStencilSurface(IDirect3DSurface9** o) override {if(!o)return D3DERR_INVALIDCALL;if(depth){*o=static_cast<IDirect3DSurface9*>(depth.Get());(*o)->AddRef();return S_OK;}return real->GetDepthStencilSurface(o);}
 HRESULT WINAPI SetRenderTarget(DWORD i,IDirect3DSurface9* s) override {
  if(i==0&&!shadowBound&&pendingK.load(std::memory_order_relaxed))apply_pending();
  IDirect3DSurface9* n=native_surface(s);IDirect3DSurface9* b=big_surf(n);const auto h=real->SetRenderTarget(i,b);
  if(SUCCEEDED(h)&&i==0){shadowBound=b!=n;
   if(shadowBound){D3DSURFACE_DESC d{};n->GetDesc(&d);askedVp={0,0,d.Width,d.Height,0.f,1.f};}}   // D3D9 resets the viewport to the whole target
  return h;}
 HRESULT WINAPI GetRenderTarget(DWORD i,IDirect3DSurface9** o) override {const auto h=real->GetRenderTarget(i,o);
  if(SUCCEEDED(h)&&o&&*o&&!gameOfSurf.empty()){auto it=gameOfSurf.find(*o);if(it!=gameOfSurf.end()){(*o)->Release();*o=it->second;(*o)->AddRef();}}return h;}
 HRESULT WINAPI StretchRect(IDirect3DSurface9* a,const RECT* ar,IDirect3DSurface9* b,const RECT* br,D3DTEXTUREFILTERTYPE f) override {
  IDirect3DSurface9* na=native_surface(a);IDirect3DSurface9* nb=native_surface(b);IDirect3DSurface9* ba=big_surf(na);IDirect3DSurface9* bb=big_surf(nb);
  if(ba==na&&bb==nb)return real->StretchRect(na,ar,nb,br,f);
  RECT sa,sb;const RECT* pa=ar;const RECT* pb=br;   // a twin side: scale its rectangle by k (game coordinates -> twin coordinates)
  if(ar&&ba!=na){sa={LONG(ar->left*shadowK),LONG(ar->top*shadowK),LONG(ar->right*shadowK),LONG(ar->bottom*shadowK)};pa=&sa;}
  if(br&&bb!=nb){sb={LONG(br->left*shadowK),LONG(br->top*shadowK),LONG(br->right*shadowK),LONG(br->bottom*shadowK)};pb=&sb;}
  return real->StretchRect(ba,pa,bb,pb,f);}
 HRESULT WINAPI ColorFill(IDirect3DSurface9* s,const RECT* r,D3DCOLOR c) override {return real->ColorFill(native_surface(s),r,c);}
 HRESULT WINAPI GetRenderTargetData(IDirect3DSurface9* a,IDirect3DSurface9* b) override {
  if(!::bvr::waits::on())return real->GetRenderTargetData(native_surface(a),native_surface(b));
  const double t0=::bvr::waits::now_ms();const auto h=real->GetRenderTargetData(native_surface(a),native_surface(b));   // P1: synchronous read-back
  ::bvr::waits::wait(::bvr::waits::kRtData,::bvr::waits::now_ms()-t0,false);return h;}
 HRESULT WINAPI UpdateSurface(IDirect3DSurface9*,const RECT*,IDirect3DSurface9*,const POINT*) override;
 HRESULT WINAPI UpdateTexture(IDirect3DBaseTexture9* a,IDirect3DBaseTexture9* b) override {if(find(b))return D3DERR_INVALIDCALL;auto* m=find(a);if(m){const auto h=m->upload();if(FAILED(h))return h;}return real->UpdateTexture(unwrap(a),unwrap(b));}
 HRESULT WINAPI SetTexture(DWORD s,IDirect3DBaseTexture9* t) override;
 HRESULT WINAPI GetTexture(DWORD s,IDirect3DBaseTexture9** o) override;
 HRESULT WINAPI SetSamplerState(DWORD s,D3DSAMPLERSTATETYPE t,DWORD v) override;
 HRESULT WINAPI GetSamplerState(DWORD s,D3DSAMPLERSTATETYPE t,DWORD* v) override;
 HRESULT WINAPI SetStreamSource(UINT s,IDirect3DVertexBuffer9* b,UINT o,UINT stride) override {if(s>=16)return D3DERR_INVALIDCALL;auto* m=find(b);if(m){const auto h=m->upload();if(FAILED(h))return h;}const auto h=real->SetStreamSource(s,unwrap(b),o,stride);if(SUCCEEDED(h)){if(recording){if(b)recorded.emplace_back(b);}else streams[s]=b;}return h;}
 HRESULT WINAPI GetStreamSource(UINT s,IDirect3DVertexBuffer9** b,UINT* o,UINT* stride) override {const auto h=real->GetStreamSource(s,b,o,stride);if(SUCCEEDED(h)&&b&&*b){if(auto* gr=find_gpu(*b)){(*b)->Release();*b=static_cast<IDirect3DVertexBuffer9*>(gr->object());(*b)->AddRef();}}return h;}
 HRESULT WINAPI SetIndices(IDirect3DIndexBuffer9* b) override {auto* m=find(b);if(m){const auto h=m->upload();if(FAILED(h))return h;}const auto h=real->SetIndices(unwrap(b));if(SUCCEEDED(h)){if(recording){if(b)recorded.emplace_back(b);}else indices=b;}return h;}
 HRESULT WINAPI GetIndices(IDirect3DIndexBuffer9** b) override {const auto h=real->GetIndices(b);if(SUCCEEDED(h)&&b&&*b){if(auto* gr=find_gpu(*b)){(*b)->Release();*b=static_cast<IDirect3DIndexBuffer9*>(gr->object());(*b)->AddRef();}}return h;}
 void draw_failed(const char* what,HRESULT h,bool syncStep){(syncStep?stats.syncFail:stats.drawFail)++;if(failLogs++<12){ComPtr<IDirect3DVertexBuffer9> vb;UINT o{},st{};D3DVERTEXBUFFER_DESC d{};if(SUCCEEDED(real->GetStreamSource(0,&vb,&o,&st))&&vb)vb->GetDesc(&d);BVR_LOG("[aa m9] %s %s failed 0x%08lx; stream0 pool %u usage 0x%x bytes %u stride %u managed %u",what,syncStep?"upload":"draw",h,unsigned(d.Pool),unsigned(d.Usage),d.Size,st,find(streams[0].Get())?1u:0u);}}
 HRESULT WINAPI DrawPrimitive(D3DPRIMITIVETYPE t,UINT s,UINT c) override {if(auto* oq=openQuery.load(std::memory_order_relaxed))oq->note_draw(real.Get(),c);const auto h=sync();if(FAILED(h)){draw_failed("DrawPrimitive",h,true);return h;}const auto r=real->DrawPrimitive(t,s,c);if(FAILED(r))draw_failed("DrawPrimitive",r,false);return r;}
 HRESULT WINAPI DrawIndexedPrimitive(D3DPRIMITIVETYPE t,INT b,UINT m,UINT v,UINT s,UINT c) override {if(auto* oq=openQuery.load(std::memory_order_relaxed))oq->note_draw(real.Get(),c);const auto h=sync();if(FAILED(h)){draw_failed("DrawIndexedPrimitive",h,true);return h;}const auto r=real->DrawIndexedPrimitive(t,b,m,v,s,c);if(FAILED(r))draw_failed("DrawIndexedPrimitive",r,false);return r;}
 HRESULT WINAPI DrawPrimitiveUP(D3DPRIMITIVETYPE t,UINT c,const void* v,UINT stride) override {if(auto* oq=openQuery.load(std::memory_order_relaxed))oq->note_draw(real.Get(),c);const auto h=sync();if(FAILED(h))return h;const auto result=real->DrawPrimitiveUP(t,c,v,stride);if(SUCCEEDED(result))streams[0].Reset();return result;}
 HRESULT WINAPI DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE t,UINT m,UINT n,UINT c,const void* i,D3DFORMAT f,const void* v,UINT stride) override {if(auto* oq=openQuery.load(std::memory_order_relaxed))oq->note_draw(real.Get(),c);const auto h=sync();if(FAILED(h))return h;const auto result=real->DrawIndexedPrimitiveUP(t,m,n,c,i,f,v,stride);if(SUCCEEDED(result)){streams[0].Reset();indices.Reset();}return result;}
 HRESULT WINAPI CreateStateBlock(D3DSTATEBLOCKTYPE,IDirect3DStateBlock9**) override;
 HRESULT WINAPI BeginStateBlock() override {const auto h=real->BeginStateBlock();if(SUCCEEDED(h)){recording=true;recorded.clear();lodRecorded.fill(false);mipRecorded.fill(false);}return h;}
 HRESULT WINAPI EndStateBlock(IDirect3DStateBlock9**) override;
};
Resource::Resource(Device* d,DWORD u):device(d),usage(u){device->internal_add();}
Resource::~Resource(){device->internal_drop();}
void Resource::changed(){dirty=true;device->dirtyBound=true;}
template<class F,class I> class Managed : public F,public Resource {
 std::atomic<ULONG> refs{1};
public:
 Managed(Device* d,I* r,DWORD u):Resource(d,u){this->real=r;}
 ~Managed() {Exclusive g;device->logical.erase(object());device->gpuObjects.erase(gpu());}
 void registered(){Exclusive g;device->logical[object()]=this;device->gpuObjects[gpu()]=this;}
 IUnknown* object() override {return static_cast<I*>(this);}
 IUnknown* gpu() override {return this->real.Get();}
 void retain() override {AddRef();} void drop() override {Release();}
 HRESULT WINAPI QueryInterface(REFIID i,void** o) override {
  if(!o)return E_POINTER;*o=nullptr;
  bool yes=i==__uuidof(IUnknown)||i==__uuidof(I);
  if constexpr(std::is_base_of_v<IDirect3DResource9,I>)yes=yes||i==__uuidof(IDirect3DResource9);
  if constexpr(std::is_base_of_v<IDirect3DBaseTexture9,I>)yes=yes||i==__uuidof(IDirect3DBaseTexture9);
  if(!yes)return E_NOINTERFACE;*o=static_cast<I*>(this);AddRef();return S_OK;
 }
 ULONG WINAPI AddRef() override {return ++refs;}
 ULONG WINAPI Release() override {const auto n=--refs;if(!n)delete this;return n;}
 HRESULT WINAPI GetDevice(IDirect3DDevice9** o) override {if(!o)return D3DERR_INVALIDCALL;*o=device;device->AddRef();return S_OK;}
 void WINAPI PreLoad() override {upload();}
};
template<class F,class I> class Texture : public Managed<F,I> {
 DWORD level{};
public:
 ComPtr<I> shadow;
 Texture(Device* d,I* r,I* s,DWORD u):Managed<F,I>(d,r,u),shadow(s){this->registered();}
 DWORD lod() const override {return level;}
 DWORD WINAPI GetLOD() override {return level;}
 DWORD WINAPI SetLOD(DWORD v) override {const DWORD old=level;level=std::min(v,this->real->GetLevelCount()-1);this->device->dirtyBound=true;return old;}
 HRESULT upload() override {
  if(!this->dirty.exchange(false))return S_OK; // a concurrent Unlock after this point marks it again
  const auto at=micros();
  if constexpr(std::is_same_v<I,IDirect3DTexture9>)shadow->AddDirtyRect(nullptr);
  else if constexpr(std::is_same_v<I,IDirect3DCubeTexture9>)for(unsigned f=0;f<6;++f)shadow->AddDirtyRect(D3DCUBEMAP_FACES(f),nullptr);
  else shadow->AddDirtyBox(nullptr);
  const auto h=this->device->real->UpdateTexture(shadow.Get(),this->real.Get());
  if(SUCCEEDED(h)){if(this->usage&D3DUSAGE_AUTOGENMIPMAP)this->real->GenerateMipSubLevels();}else this->dirty=true;
  stats.texUploads++;stats.texMicros+=micros()-at;return h;
 }
 DWORD WINAPI GetLevelCount() override {return this->usage&D3DUSAGE_AUTOGENMIPMAP?1:this->real->GetLevelCount();}
 void WINAPI GenerateMipSubLevels() override {this->changed();upload();this->real->GenerateMipSubLevels();}
};
class Tex2 final : public Texture<TextureForward,IDirect3DTexture9> {
 std::vector<DWORD> locks;
public:
 Tex2(Device*d,IDirect3DTexture9*r,IDirect3DTexture9*s,DWORD u):Texture(d,r,s,u),locks(s->GetLevelCount()){}
 HRESULT WINAPI GetLevelDesc(UINT l,D3DSURFACE_DESC* o) override {const auto h=shadow->GetLevelDesc(l,o);if(SUCCEEDED(h)){o->Pool=D3DPOOL_MANAGED;o->Usage=usage;}return h;}
 HRESULT WINAPI LockRect(UINT l,D3DLOCKED_RECT* o,const RECT* r,DWORD f) override {const auto h=shadow->LockRect(l,o,r,f);if(SUCCEEDED(h)&&l<locks.size())locks[l]=f;return h;}
 HRESULT WINAPI UnlockRect(UINT l) override {const auto h=shadow->UnlockRect(l);if(SUCCEEDED(h)&&l<locks.size()&&!(locks[l]&D3DLOCK_READONLY)){shadow->AddDirtyRect(nullptr);changed();}return h;}
 HRESULT WINAPI AddDirtyRect(const RECT* r) override {const auto h=shadow->AddDirtyRect(r);if(SUCCEEDED(h))changed();return h;}
 HRESULT WINAPI GetSurfaceLevel(UINT,IDirect3DSurface9**) override;
};
class Cube final : public Texture<CubeTextureForward,IDirect3DCubeTexture9> {
 std::vector<DWORD> locks;
public:
 Cube(Device*d,IDirect3DCubeTexture9*r,IDirect3DCubeTexture9*s,DWORD u):Texture(d,r,s,u),locks(6*s->GetLevelCount()){}
 HRESULT WINAPI GetLevelDesc(UINT l,D3DSURFACE_DESC* o) override {const auto h=shadow->GetLevelDesc(l,o);if(SUCCEEDED(h)){o->Pool=D3DPOOL_MANAGED;o->Usage=usage;}return h;}
 HRESULT WINAPI LockRect(D3DCUBEMAP_FACES f,UINT l,D3DLOCKED_RECT* o,const RECT* r,DWORD flags) override {const auto h=shadow->LockRect(f,l,o,r,flags);if(SUCCEEDED(h))locks[unsigned(f)*shadow->GetLevelCount()+l]=flags;return h;}
 HRESULT WINAPI UnlockRect(D3DCUBEMAP_FACES f,UINT l) override {const auto h=shadow->UnlockRect(f,l);if(SUCCEEDED(h)&&!(locks[unsigned(f)*shadow->GetLevelCount()+l]&D3DLOCK_READONLY)){shadow->AddDirtyRect(f,nullptr);changed();}return h;}
 HRESULT WINAPI AddDirtyRect(D3DCUBEMAP_FACES f,const RECT* r) override {const auto h=shadow->AddDirtyRect(f,r);if(SUCCEEDED(h))changed();return h;}
 HRESULT WINAPI GetCubeMapSurface(D3DCUBEMAP_FACES,UINT,IDirect3DSurface9**) override;
};
class VolumeTex final : public Texture<VolumeTextureForward,IDirect3DVolumeTexture9> {
 std::vector<DWORD> locks;
public:
 VolumeTex(Device*d,IDirect3DVolumeTexture9*r,IDirect3DVolumeTexture9*s,DWORD u):Texture(d,r,s,u),locks(s->GetLevelCount()){}
 HRESULT WINAPI GetLevelDesc(UINT l,D3DVOLUME_DESC* o) override {const auto h=shadow->GetLevelDesc(l,o);if(SUCCEEDED(h)){o->Pool=D3DPOOL_MANAGED;o->Usage=usage;}return h;}
 HRESULT WINAPI LockBox(UINT l,D3DLOCKED_BOX* o,const D3DBOX* b,DWORD f) override {const auto h=shadow->LockBox(l,o,b,f);if(SUCCEEDED(h))locks[l]=f;return h;}
 HRESULT WINAPI UnlockBox(UINT l) override {const auto h=shadow->UnlockBox(l);if(SUCCEEDED(h)&&!(locks[l]&D3DLOCK_READONLY)){shadow->AddDirtyBox(nullptr);changed();}return h;}
 HRESULT WINAPI AddDirtyBox(const D3DBOX* b) override {const auto h=shadow->AddDirtyBox(b);if(SUCCEEDED(h))changed();return h;}
 HRESULT WINAPI GetVolumeLevel(UINT,IDirect3DVolume9**) override;
};
// Child surfaces lock the same CPU shadow as the parent. The parent stays alive
// while a child is held; GetContainer preserves the logical texture identity.
class Surface final : public SurfaceForward {
 std::atomic<ULONG> refs{1}; Resource* parent{}; Device* owner{}; DWORD locked{};
 ComPtr<IDirect3DSurface9> gpuSurface; ComPtr<IDirect3DTexture9> depthImage;
 D3DSURFACE_DESC desc{};
public:
 Surface(Resource* p,IDirect3DSurface9* cpu,IDirect3DSurface9* g):parent(p),gpuSurface(g){real=cpu;parent->retain();cpu->GetDesc(&desc);desc.Pool=D3DPOOL_MANAGED;desc.Usage=p->usage;surfaces[this]=this;nativeSurfaces[g]=this;}
 Surface(Device* d,IDirect3DSurface9* g,IDirect3DTexture9* t,D3DFORMAT format):owner(d),gpuSurface(g),depthImage(t){real=g;d->internal_add();g->GetDesc(&desc);desc.Format=format;surfaces[this]=this;nativeSurfaces[g]=this;}
 ~Surface(){surfaces.erase(this);nativeSurfaces.erase(gpuSurface.Get());if(parent)parent->drop();if(owner)owner->internal_drop();}
 IDirect3DSurface9* native(){return gpuSurface.Get();} IDirect3DTexture9* depth_tex(){return depthImage.Get();}
 HRESULT WINAPI QueryInterface(REFIID i,void** o) override {if(!o)return E_POINTER;*o=nullptr;if(i!=__uuidof(IUnknown)&&i!=__uuidof(IDirect3DResource9)&&i!=__uuidof(IDirect3DSurface9))return E_NOINTERFACE;*o=this;AddRef();return S_OK;}
 ULONG WINAPI AddRef() override {return ++refs;} ULONG WINAPI Release() override {const auto n=--refs;if(!n)delete this;return n;}
 HRESULT WINAPI GetDevice(IDirect3DDevice9** o) override {if(!o)return D3DERR_INVALIDCALL;*o=owner?owner:parent->device;(*o)->AddRef();return S_OK;}
 HRESULT WINAPI GetContainer(REFIID i,void** o) override {if(parent)return parent->object()->QueryInterface(i,o);return owner->QueryInterface(i,o);}
 HRESULT WINAPI GetDesc(D3DSURFACE_DESC* o) override {if(!o)return D3DERR_INVALIDCALL;*o=desc;return S_OK;}
 HRESULT WINAPI LockRect(D3DLOCKED_RECT* o,const RECT* r,DWORD f) override {const auto h=real->LockRect(o,r,f);if(SUCCEEDED(h))locked=f;return h;}
 HRESULT WINAPI UnlockRect() override {const auto h=real->UnlockRect();if(SUCCEEDED(h)&&parent&&!(locked&D3DLOCK_READONLY))parent->changed();return h;}
};
class Volume final : public VolumeForward {
 std::atomic<ULONG> refs{1}; VolumeTex* parent; DWORD flags{};
public:
 Volume(VolumeTex* p,IDirect3DVolume9* v):parent(p){real=v;p->AddRef();}
 ~Volume(){parent->Release();}
 HRESULT WINAPI QueryInterface(REFIID i,void** o) override {if(!o)return E_POINTER;*o=nullptr;if(i!=__uuidof(IUnknown)&&i!=__uuidof(IDirect3DVolume9))return E_NOINTERFACE;*o=this;AddRef();return S_OK;}
 ULONG WINAPI AddRef() override {return ++refs;} ULONG WINAPI Release() override {const auto n=--refs;if(!n)delete this;return n;}
 HRESULT WINAPI GetDevice(IDirect3DDevice9** o) override {return parent->GetDevice(o);}
 HRESULT WINAPI GetContainer(REFIID i,void** o) override {return parent->QueryInterface(i,o);}
 HRESULT WINAPI GetDesc(D3DVOLUME_DESC* o) override {const auto h=real->GetDesc(o);if(SUCCEEDED(h)){o->Pool=D3DPOOL_MANAGED;o->Usage=parent->usage;}return h;}
 HRESULT WINAPI LockBox(D3DLOCKED_BOX* o,const D3DBOX* b,DWORD f) override {const auto h=real->LockBox(o,b,f);if(SUCCEEDED(h))flags=f;return h;}
 HRESULT WINAPI UnlockBox() override {const auto h=real->UnlockBox();if(SUCCEEDED(h)&&!(flags&D3DLOCK_READONLY)){parent->shadow->AddDirtyBox(nullptr);parent->changed();}return h;}
};
HRESULT Tex2::GetSurfaceLevel(UINT l,IDirect3DSurface9** o){if(!o)return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DSurface9> c,g;auto h=shadow->GetSurfaceLevel(l,&c);if(FAILED(h))return h;h=real->GetSurfaceLevel(l,&g);if(FAILED(h))return h;auto i=nativeSurfaces.find(g.Get());if(i!=nativeSurfaces.end()){*o=i->second;(*o)->AddRef();}else *o=new Surface(this,c.Get(),g.Get());return S_OK;}
HRESULT Cube::GetCubeMapSurface(D3DCUBEMAP_FACES f,UINT l,IDirect3DSurface9** o){if(!o)return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DSurface9> c,g;auto h=shadow->GetCubeMapSurface(f,l,&c);if(FAILED(h))return h;h=real->GetCubeMapSurface(f,l,&g);if(FAILED(h))return h;auto i=nativeSurfaces.find(g.Get());if(i!=nativeSurfaces.end()){*o=i->second;(*o)->AddRef();}else *o=new Surface(this,c.Get(),g.Get());return S_OK;}
HRESULT VolumeTex::GetVolumeLevel(UINT l,IDirect3DVolume9** o){if(!o)return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DVolume9> v;const auto h=shadow->GetVolumeLevel(l,&v);if(SUCCEEDED(h))*o=new Volume(this,v.Get());return h;}
template<class F,class I> class Buffer final : public Managed<F,I> {
 std::vector<unsigned char> bytes; std::atomic<int> locks{},writers{}; bool dynamicTwin{};
public:
 Buffer(Device*d,I*r,DWORD u,UINT length,bool dyn):Managed<F,I>(d,r,u),bytes(length),dynamicTwin(dyn){this->registered();}
 bool copy_bytes(UINT at,UINT n,void* out) const override {if(!out||writers>0||at>bytes.size()||n>bytes.size()-at)return false;memcpy(out,bytes.data()+at,n);return true;}
 HRESULT WINAPI Lock(UINT o,UINT s,void** p,DWORD f) override {
  if(!p||o>bytes.size())return D3DERR_INVALIDCALL;s=s?s:UINT(bytes.size()-o);if(s>bytes.size()-o)return D3DERR_INVALIDCALL;
  const DWORD thread=GetCurrentThreadId(),drawing=drawThread;if(drawing&&thread!=drawing)stats.crossThread++;
  if(f&(D3DLOCK_DISCARD|D3DLOCK_NOOVERWRITE)){stats.flagLocks++;if(!lenient){stats.flagRefused++;return D3DERR_INVALIDCALL;}f&=~DWORD(D3DLOCK_DISCARD|D3DLOCK_NOOVERWRITE);}
  if(locks>0){stats.nested++;if(!lenient){stats.busyRefused++;return D3DERR_INVALIDCALL;}}
  ++locks;if(!(f&D3DLOCK_READONLY))++writers;*p=bytes.data()+o;return S_OK;}
 HRESULT WINAPI Unlock() override {if(locks<=0)return D3DERR_INVALIDCALL;--locks;if(writers>0){--writers;this->changed();}return S_OK;}
 HRESULT upload() override {
  if(!this->dirty)return S_OK;
  if(writers>0){stats.uploadLocked++;if(!lenient){stats.uploadRefused++;return D3DERR_INVALIDCALL;}}
  this->dirty=false; // a concurrent Unlock after this point marks it again
  const auto at=micros();void* p{};auto h=this->real->Lock(0,UINT(bytes.size()),&p,dynamicTwin?D3DLOCK_DISCARD:0);if(FAILED(h)){this->dirty=true;return h;}
  memcpy(p,bytes.data(),bytes.size());h=this->real->Unlock();if(FAILED(h))this->dirty=true;
  stats.bufUploads++;stats.bufBytes+=bytes.size();stats.bufMicros+=micros()-at;return h;}
 HRESULT WINAPI GetDesc(std::conditional_t<std::is_same_v<I,IDirect3DVertexBuffer9>,D3DVERTEXBUFFER_DESC,D3DINDEXBUFFER_DESC>* o) override {const auto h=this->real->GetDesc(o);if(SUCCEEDED(h)){o->Pool=D3DPOOL_MANAGED;o->Usage=this->usage;}return h;}
};
class State final : public StateBlockForward {
 std::atomic<ULONG> refs{1}; Device* d; std::vector<ComPtr<IUnknown>> keep;
 std::array<DWORD,21> lod{},mip{};
 std::array<bool,21> lodMask{},mipMask{};
public:
 State(Device* device,IDirect3DStateBlock9* r,D3DSTATEBLOCKTYPE type,bool recorded=false):d(device){real=r;d->internal_add();remember();for(unsigned i=0;i<21;++i)lodMask[i]=mipMask[i]=type==D3DSBT_ALL||(type==D3DSBT_PIXELSTATE?i<16:i>=16);if(recorded){lodMask=d->lodRecorded;mipMask=d->mipRecorded;for(unsigned i=0;i<21;++i){if(lodMask[i])lod[i]=d->recordedLod[i];if(mipMask[i])mip[i]=d->recordedMip[i];}}}
 ~State(){keep.clear();d->internal_drop();}
 void remember(){lod=d->samplerLod;mip=d->samplerMip;for(auto& t:d->textures)if(t)keep.push_back(t);for(auto&s:d->streams)if(s)keep.push_back(s);if(d->indices)keep.push_back(d->indices);if(d->depth)keep.push_back(d->depth);for(auto&r:d->recorded)keep.push_back(r);}
 HRESULT WINAPI QueryInterface(REFIID i,void** o) override {if(!o)return E_POINTER;*o=nullptr;if(i!=__uuidof(IUnknown)&&i!=__uuidof(IDirect3DStateBlock9))return E_NOINTERFACE;*o=this;AddRef();return S_OK;}
 ULONG WINAPI AddRef() override {return ++refs;} ULONG WINAPI Release() override {const auto n=--refs;if(!n)delete this;return n;}
 HRESULT WINAPI GetDevice(IDirect3DDevice9** o) override {if(!o)return D3DERR_INVALIDCALL;*o=d;d->AddRef();return S_OK;}
 HRESULT WINAPI Capture() override {const auto h=real->Capture();if(SUCCEEDED(h)){keep.clear();remember();}return h;}
 HRESULT WINAPI Apply() override {const auto h=real->Apply();if(SUCCEEDED(h)){d->refresh();for(unsigned i=0;i<21;++i){if(lodMask[i])d->samplerLod[i]=lod[i];if(mipMask[i])d->samplerMip[i]=mip[i];}}return h;}
};
unsigned sampler(DWORD s){return s<16?s:s>=D3DDMAPSAMPLER&&s<=D3DVERTEXTEXTURESAMPLER3?16+s-D3DDMAPSAMPLER:21;}
DWORD stage(unsigned s){return s<16?s:D3DDMAPSAMPLER+s-16;}
void Device::refresh(){for(unsigned s=0;s<textures.size();++s){ComPtr<IDirect3DBaseTexture9> t;if(SUCCEEDED(real->GetTexture(stage(s),&t))){auto* gr=find_gpu(t.Get());textures[s]=gr?gr->object():static_cast<IUnknown*>(t.Get());}}for(unsigned s=0;s<16;++s){ComPtr<IDirect3DVertexBuffer9>b;UINT o{},stride{};if(SUCCEEDED(GetStreamSource(s,&b,&o,&stride)))streams[s]=b;}ComPtr<IDirect3DIndexBuffer9>b;if(SUCCEEDED(GetIndices(&b)))indices=b;dirtyBound=true;}
HRESULT Device::SetTexture(DWORD s,IDirect3DBaseTexture9* t){const unsigned slot=sampler(s);if(slot>=textures.size())return D3DERR_INVALIDCALL;auto* m=find(t);if(m){const auto h=m->upload();if(FAILED(h))return h;}const auto h=real->SetTexture(s,big_tex(unwrap(t)));if(SUCCEEDED(h)){if(recording){if(t)recorded.emplace_back(t);}else textures[slot]=t;real->SetSamplerState(s,D3DSAMP_MAXMIPLEVEL,std::max(samplerLod[slot],m?m->lod():0));real->SetSamplerState(s,D3DSAMP_MIPFILTER,m&&m->lod()&&samplerMip[slot]==D3DTEXF_NONE?D3DTEXF_POINT:samplerMip[slot]);}return h;}
HRESULT Device::GetTexture(DWORD s,IDirect3DBaseTexture9** o){if(!o)return D3DERR_INVALIDCALL;const auto h=real->GetTexture(s,o);if(SUCCEEDED(h)&&*o){if(!gameOfTex.empty()){auto it=gameOfTex.find(*o);if(it!=gameOfTex.end()){(*o)->Release();*o=it->second;(*o)->AddRef();return h;}}if(auto* gr=find_gpu(*o)){(*o)->Release();*o=static_cast<IDirect3DBaseTexture9*>(gr->object());(*o)->AddRef();}}return h;}
HRESULT Device::SetSamplerState(DWORD s,D3DSAMPLERSTATETYPE t,DWORD v){const unsigned i=sampler(s);if((t!=D3DSAMP_MAXMIPLEVEL&&t!=D3DSAMP_MIPFILTER)||i>=textures.size())return real->SetSamplerState(s,t,v);auto* m=find(textures[i].Get());const DWORD effective=t==D3DSAMP_MAXMIPLEVEL?std::max(v,m?m->lod():0):m&&m->lod()&&v==D3DTEXF_NONE?D3DTEXF_POINT:v;const auto h=real->SetSamplerState(s,t,effective);if(SUCCEEDED(h)){if(recording){(t==D3DSAMP_MAXMIPLEVEL?recordedLod:recordedMip)[i]=v;(t==D3DSAMP_MAXMIPLEVEL?lodRecorded:mipRecorded)[i]=true;}else (t==D3DSAMP_MAXMIPLEVEL?samplerLod:samplerMip)[i]=v;}return h;}
HRESULT Device::GetSamplerState(DWORD s,D3DSAMPLERSTATETYPE t,DWORD* v){const unsigned i=sampler(s);if((t==D3DSAMP_MAXMIPLEVEL||t==D3DSAMP_MIPFILTER)&&i<textures.size()&&v){*v=(t==D3DSAMP_MAXMIPLEVEL?samplerLod:samplerMip)[i];return S_OK;}return real->GetSamplerState(s,t,v);}
bool valid_managed(DWORD u,HANDLE* h){return !(u&(D3DUSAGE_DYNAMIC|D3DUSAGE_RENDERTARGET|D3DUSAGE_DEPTHSTENCIL))&&!h;}
HRESULT Device::CreateTexture(UINT w,UINT h,UINT l,DWORD u,D3DFORMAT f,D3DPOOL p,IDirect3DTexture9** o,HANDLE* shared){
 if(p!=D3DPOOL_MANAGED&&(u&(D3DUSAGE_RENDERTARGET|D3DUSAGE_DEPTHSTENCIL))&&o&&!shared&&shadow_size(w,h)){   // D7 SHADOWRES v2 (live)
  const auto hr=real->CreateTexture(w,h,l,u,f,p,o,shared);   // the game's own, at the size it asked for
  if(FAILED(hr)||!*o)return hr;
  ComPtr<IDirect3DSurface9> gs;if(SUCCEEDED((*o)->GetSurfaceLevel(0,&gs)))track(*o,gs.Get(),*o,(u&D3DUSAGE_DEPTHSTENCIL)?"shadow depth":"shadow atlas",w,h,f);
  return hr;
 }
 if(p!=D3DPOOL_MANAGED)return real->CreateTexture(w,h,l,u,f,p,o,shared);if(!o||!valid_managed(u,shared))return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DTexture9> g,c;auto hr=real->CreateTexture(w,h,l,u,f,D3DPOOL_DEFAULT,&g,nullptr);if(FAILED(hr))return hr;hr=real->CreateTexture(w,h,u&D3DUSAGE_AUTOGENMIPMAP?1:g->GetLevelCount(),0,f,D3DPOOL_SYSTEMMEM,&c,nullptr);if(SUCCEEDED(hr))*o=new Tex2(this,g.Get(),c.Get(),u);return hr;}
HRESULT Device::CreateCubeTexture(UINT e,UINT l,DWORD u,D3DFORMAT f,D3DPOOL p,IDirect3DCubeTexture9** o,HANDLE* shared){if(p!=D3DPOOL_MANAGED)return real->CreateCubeTexture(e,l,u,f,p,o,shared);if(!o||!valid_managed(u,shared))return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DCubeTexture9> g,c;auto hr=real->CreateCubeTexture(e,l,u,f,D3DPOOL_DEFAULT,&g,nullptr);if(FAILED(hr))return hr;hr=real->CreateCubeTexture(e,u&D3DUSAGE_AUTOGENMIPMAP?1:g->GetLevelCount(),0,f,D3DPOOL_SYSTEMMEM,&c,nullptr);if(SUCCEEDED(hr))*o=new Cube(this,g.Get(),c.Get(),u);return hr;}
HRESULT Device::CreateVolumeTexture(UINT w,UINT h,UINT depth,UINT l,DWORD u,D3DFORMAT f,D3DPOOL p,IDirect3DVolumeTexture9** o,HANDLE* shared){if(p!=D3DPOOL_MANAGED)return real->CreateVolumeTexture(w,h,depth,l,u,f,p,o,shared);if(!o||!valid_managed(u,shared))return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DVolumeTexture9> g,c;auto hr=real->CreateVolumeTexture(w,h,depth,l,u,f,D3DPOOL_DEFAULT,&g,nullptr);if(FAILED(hr))return hr;hr=real->CreateVolumeTexture(w,h,depth,g->GetLevelCount(),0,f,D3DPOOL_SYSTEMMEM,&c,nullptr);if(SUCCEEDED(hr))*o=new VolumeTex(this,g.Get(),c.Get(),u);return hr;}
HRESULT Device::CreateVertexBuffer(UINT n,DWORD u,DWORD f,D3DPOOL p,IDirect3DVertexBuffer9** o,HANDLE* shared){stats.createdVB[p&3]++;if(u&D3DUSAGE_DYNAMIC)stats.dynVB++;if(p!=D3DPOOL_MANAGED)return real->CreateVertexBuffer(n,u,f,p,o,shared);if(!o||!valid_managed(u,shared))return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DVertexBuffer9> g;const bool dyn=dynamicTwins;const auto h=real->CreateVertexBuffer(n,dyn?(u|D3DUSAGE_DYNAMIC|D3DUSAGE_WRITEONLY):u,f,D3DPOOL_DEFAULT,&g,nullptr);if(SUCCEEDED(h))*o=new Buffer<VertexBufferForward,IDirect3DVertexBuffer9>(this,g.Get(),u,n,dyn);return h;}
HRESULT Device::CreateIndexBuffer(UINT n,DWORD u,D3DFORMAT f,D3DPOOL p,IDirect3DIndexBuffer9** o,HANDLE* shared){stats.createdIB[p&3]++;if(u&D3DUSAGE_DYNAMIC)stats.dynIB++;if(p!=D3DPOOL_MANAGED)return real->CreateIndexBuffer(n,u,f,p,o,shared);if(!o||!valid_managed(u,shared))return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DIndexBuffer9> g;const bool dyn=dynamicTwins;const auto h=real->CreateIndexBuffer(n,dyn?(u|D3DUSAGE_DYNAMIC|D3DUSAGE_WRITEONLY):u,f,D3DPOOL_DEFAULT,&g,nullptr);if(SUCCEEDED(h))*o=new Buffer<IndexBufferForward,IDirect3DIndexBuffer9>(this,g.Get(),u,n,dyn);return h;}
HRESULT Device::CreateDepthStencilSurface(UINT w,UINT h,D3DFORMAT f,D3DMULTISAMPLE_TYPE m,DWORD q,BOOL discard,IDirect3DSurface9** o,HANDLE* shared){
 if(!shared&&!makingTwin&&o&&shadow_size(w,h)){   // D7 v2 (live): a 4:1 depth SURFACE is tracked too (depth must cover the twin atlas)
  makingTwin=true;const auto hr=CreateDepthStencilSurface(w,h,f,m,q,discard,o,shared);makingTwin=false;
  if(SUCCEEDED(hr)&&*o)track(*o,native_surface(*o),nullptr,"shadow depth surface",w,h,f,m,q,discard);
  return hr;}
 if(o&&!shared&&m==D3DMULTISAMPLE_NONE&&(f==D3DFMT_D24S8||f==D3DFMT_D24X8)){
  ComPtr<IDirect3DTexture9> t;ComPtr<IDirect3DSurface9>s;const auto hr=real->CreateTexture(w,h,1,D3DUSAGE_DEPTHSTENCIL,D3DFORMAT(MAKEFOURCC('I','N','T','Z')),D3DPOOL_DEFAULT,&t,nullptr);
  if(SUCCEEDED(hr)&&SUCCEEDED(t->GetSurfaceLevel(0,&s))){*o=new Surface(this,s.Get(),t.Get(),f);return S_OK;}
 }
 return real->CreateDepthStencilSurface(w,h,f,m,q,discard,o,shared);
}
UINT row_bytes(D3DFORMAT f,UINT w){
 if(f==D3DFMT_DXT1)return ((w+3)/4)*8;
 if(f==D3DFMT_DXT2||f==D3DFMT_DXT3||f==D3DFMT_DXT4||f==D3DFMT_DXT5)return ((w+3)/4)*16;
 switch(f){
 case D3DFMT_A8:case D3DFMT_L8:case D3DFMT_P8:return w;
 case D3DFMT_R5G6B5:case D3DFMT_A1R5G5B5:case D3DFMT_X1R5G5B5:case D3DFMT_A4R4G4B4:case D3DFMT_A8L8:case D3DFMT_L16:case D3DFMT_R16F:case D3DFMT_V8U8:return w*2;
 case D3DFMT_A8R8G8B8:case D3DFMT_X8R8G8B8:case D3DFMT_A8B8G8R8:case D3DFMT_X8B8G8R8:case D3DFMT_G16R16:case D3DFMT_R32F:case D3DFMT_G16R16F:case D3DFMT_A2R10G10B10:case D3DFMT_A2B10G10R10:case D3DFMT_Q8W8V8U8:case D3DFMT_V16U16:return w*4;
 case D3DFMT_A16B16G16R16:case D3DFMT_A16B16G16R16F:case D3DFMT_G32R32F:return w*8;
 case D3DFMT_A32B32G32R32F:return w*16;
 default:return 0;}
}
HRESULT Device::UpdateSurface(IDirect3DSurface9* a,const RECT* ar,IDirect3DSurface9* b,const POINT* point){
 auto i=surfaces.find(b);if(i!=surfaces.end()){
  D3DSURFACE_DESC d{};b->GetDesc(&d);if(d.Pool==D3DPOOL_MANAGED){
   if(!a)return D3DERR_INVALIDCALL;D3DSURFACE_DESC s{};a->GetDesc(&s);if(s.Format!=d.Format)return D3DERR_INVALIDCALL;
   const RECT r=ar?*ar:RECT{0,0,LONG(s.Width),LONG(s.Height)};const POINT at=point?*point:POINT{};const RECT to{at.x,at.y,at.x+r.right-r.left,at.y+r.bottom-r.top};
   if(r.left<0||r.top<0||r.right<=r.left||r.bottom<=r.top||r.right>LONG(s.Width)||r.bottom>LONG(s.Height)||at.x<0||at.y<0||to.right>LONG(d.Width)||to.bottom>LONG(d.Height))return D3DERR_INVALIDCALL;
   const UINT bytes=row_bytes(s.Format,r.right-r.left);if(!bytes)return D3DERR_INVALIDCALL;const bool bc=s.Format>=D3DFMT_DXT1&&s.Format<=D3DFMT_DXT5;const UINT rows=bc?(r.bottom-r.top+3)/4:r.bottom-r.top;
   D3DLOCKED_RECT src{},dst{};auto h=a->LockRect(&src,&r,D3DLOCK_READONLY);if(FAILED(h))return h;h=b->LockRect(&dst,&to,0);
   if(SUCCEEDED(h)){for(UINT y=0;y<rows;++y)memcpy(static_cast<BYTE*>(dst.pBits)+y*dst.Pitch,static_cast<BYTE*>(src.pBits)+y*src.Pitch,bytes);b->UnlockRect();}a->UnlockRect();return h;
  }
 }
 return real->UpdateSurface(native_surface(a),ar,native_surface(b),point);
}

HRESULT Device::CreateStateBlock(D3DSTATEBLOCKTYPE t,IDirect3DStateBlock9** o){if(!o)return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DStateBlock9>b;const auto h=real->CreateStateBlock(t,&b);if(SUCCEEDED(h))*o=new State(this,b.Get(),t);return h;}
HRESULT Device::EndStateBlock(IDirect3DStateBlock9** o){if(!o)return D3DERR_INVALIDCALL;*o=nullptr;ComPtr<IDirect3DStateBlock9>b;const auto h=real->EndStateBlock(&b);if(SUCCEEDED(h)){recording=false;*o=new State(this,b.Get(),D3DSBT_ALL,true);recorded.clear();}return h;}
}
uint64_t cx_add_writes(){return cxAddWrites.load(std::memory_order_relaxed);}
void set_frame_eye(int e){frameEye.store(e,std::memory_order_relaxed);}
void set_shadow_detail(unsigned k){for(auto& [_,dev]:devices)if(dev)dev->request_k(k);BVR_LOG("[d3d9 shadowres] shadow detail x%u requested (applies within a frame)",k);}
void set_start_shadow_detail(unsigned k){g_startShadowK.store(std::clamp(k,1u,4u));}
void set_occ_mode(int m){occMode=m;BVR_LOG("[aa occ] mode %d (%s)",m,m==1?"zero answers of LEFT-frame queries read as visible":m==2?"zero answers of all stereo-frame queries read as visible":m==3?"LEFT-frame zero reads visible only if the RIGHT eye saw it":"off");}
void status(){
 BVR_LOG("[aa occ] occlusion queries created %llu | issued L/flat/R %llu/%llu/%llu | zero answers L/flat/R %llu/%llu/%llu | forced visible %llu (mode %d)",
  occCreated.load(),occIssued[0].load(),occIssued[1].load(),occIssued[2].load(),occZero[0].load(),occZero[1].load(),occZero[2].load(),occForced.load(),occMode.load());
 for (unsigned i = 0; i < cxKindN; ++i) BVR_LOG("[aa cx] PS c129 written by SetPixelShaderConstantF(start %u, count %u) x %llu, last c129 %.3f %.3f %.3f %.3f", cxKinds[i].r, cxKinds[i].n, cxKinds[i].count, cxKinds[i].last[0], cxKinds[i].last[1], cxKinds[i].last[2], cxKinds[i].last[3]);
 BVR_LOG("[aa occ] D10 keep list %zu shader(s), zero answers kept hidden %llu",occKeep.size(),occKept.load());
 BVR_LOG("[aa occ] event queries created by the game %llu (P1: their waits are timed in [acb perf waits]) | occlusion issues whose previous issue was the OTHER eye %llu (OCCVIS3 valid if ~= issued)",eventQueries.load(),occAlternating.load());
 auto& t=stats;
 BVR_LOG("[aa m9] lenient %u dynTwins %u | buffer locks: DISCARD/NOOVERWRITE %llu (refused %llu) nested %llu (refused %llu) other-thread %llu | uploads while locked %llu (refused %llu) | draws failed: upload %llu draw %llu",
  unsigned(lenient.load()),unsigned(dynamicTwins.load()),t.flagLocks.load(),t.flagRefused.load(),t.nested.load(),t.busyRefused.load(),t.crossThread.load(),t.uploadLocked.load(),t.uploadRefused.load(),t.syncFail.load(),t.drawFail.load());
 BVR_LOG("[aa m9] buffer uploads %llu (%.1f MiB, %.1f ms) texture uploads %llu (%.1f ms) | created VB default/managed/sysmem %llu/%llu/%llu dynamic %llu, IB %llu/%llu/%llu dynamic %llu",
  t.bufUploads.load(),t.bufBytes.load()/1048576.,t.bufMicros.load()/1000.,t.texUploads.load(),t.texMicros.load()/1000.,t.createdVB[0].load(),t.createdVB[1].load(),t.createdVB[2].load(),t.dynVB.load(),t.createdIB[0].load(),t.createdIB[1].load(),t.createdIB[2].load(),t.dynIB.load());
}
// vrcore: the occlusion keep list lives in the game's ini, in the game hand-over's section (was a fixed "ACBVR")
static const char* occ_section(){static char sec[64]{};if(!sec[0])WideCharToMultiByte(CP_UTF8,0,bvr::game::hooks().ini_section,-1,sec,sizeof sec,nullptr,nullptr);return sec;}
void set_occ_ini(const char* ini){occIni=ini?ini:"";char b[1024]{};if(!occIni.empty())GetPrivateProfileStringA(occ_section(),"OccKeep","",b,sizeof b,occIni.c_str());set_occ_keep(b);}
void set_occ_keep(const char* list){occKeep.clear();for(const char* p=list;p&&*p;){while(*p==','||*p==' ')++p;if(!*p)break;char* e{};const uint64_t h=_strtoui64(p,&e,16);if(e==p)break;if(h)occKeep.push_back(h);p=e;}occTag=!occKeep.empty()||occProbing;BVR_LOG("[aa occ] keep list: %zu pixel shader(s) never forced visible",occKeep.size());}
bool command(const char* a){
 if(!_stricmp(a,"occ probe")){occTag=true;for(auto& m:occProbe)m.clear();occProbeUntil=::GetTickCount64()+4000;occProbing=true;BVR_LOG("[aa occprobe] recording 4 s of occlusion answers by issue eye + pixel shader (mode %d)",occMode.load());return true;}
 if(!_strnicmp(a,"occ keep ",9)){const char* r=a+9;if(!_stricmp(r,"clear"))occKeep.clear();else{char* e{};const uint64_t h=_strtoui64(r,&e,16);if(h&&std::find(occKeep.begin(),occKeep.end(),h)==occKeep.end())occKeep.push_back(h);}occTag=!occKeep.empty()||occProbing;
  std::string l;for(auto h:occKeep){char b[24];sprintf_s(b,"%s%016llx",l.empty()?"":",",(unsigned long long)h);l+=b;}
  BVR_LOG("[aa occ] keep list now %zu shader(s): %s (game ini OccKeep)",occKeep.size(),l.c_str());
  if(!occIni.empty())WritePrivateProfileStringA(occ_section(),"OccKeep",l.c_str(),occIni.c_str());return true;}
 if(!_stricmp(a,"lenient on")){lenient=true;BVR_LOG("[aa m9] lenient buffer locks ON (retail D3D9 contract)");return true;}
 if(!_stricmp(a,"lenient off")){lenient=false;BVR_LOG("[aa m9] lenient buffer locks OFF (old facade: refuse DISCARD/NOOVERWRITE + busy)");return true;}
 if(!_stricmp(a,"dyntwins on")){dynamicTwins=true;BVR_LOG("[aa m9] new managed buffers get DYNAMIC GPU twins (DISCARD uploads)");return true;}
 if(!_stricmp(a,"dyntwins off")){dynamicTwins=false;BVR_LOG("[aa m9] new managed buffers get static GPU twins");return true;}
 if(!_stricmp(a,"status")){status();return true;}
 return false;
}
void configure(bool lenientOn,bool dynTwins){lenient=lenientOn;dynamicTwins=dynTwins;BVR_LOG("[aa m9] start: lenient %u dynTwins %u",unsigned(lenientOn),unsigned(dynTwins));}
bool copy_buffer(IDirect3DDevice9*d,IUnknown*object,UINT offset,UINT n,void*out){const auto i=devices.find(d);if(i==devices.end()||!object||!out||n>256*1024)return false;auto*r=i->second->find(object);return r&&r->copy_bytes(offset,n,out);}
IDirect3DDevice9* wrap(IDirect3DDevice9Ex* d,IDirect3D9* factory){if(!d)return nullptr;auto* result=new Device(d);result->factory=factory;result->replace_auto_depth();return result;}
IDirect3DDevice9Ex* native_device(IDirect3DDevice9* d){const auto i=devices.find(d);return i==devices.end()?nullptr:i->second->ex.Get();}
IDirect3DTexture9* depth_texture(IDirect3DSurface9* s){const auto i=surfaces.find(s);return i==surfaces.end()?nullptr:i->second->depth_tex();}
IDirect3DSurface9* native_surface(IDirect3DSurface9* s){const auto i=surfaces.find(s);return i==surfaces.end()?s:i->second->native();}
}
