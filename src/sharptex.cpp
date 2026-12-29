// Method: Luma Framework (sampler twins with a mip bias), as in our Arkham Knight and Batman City mods.
#include "sharptex.hpp"
#include "settings.hpp"
#include "core/gfx/frame_inspector.h"
#include "core/util/log.h"
#include <d3d11.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
namespace mod::sharptex {
namespace {
struct Twin { ID3D11SamplerState* t; };
std::unordered_map<ID3D11SamplerState*, Twin> g_twin;   // the game's -> ours (nullptr = stays the game's); drawing thread only
std::unordered_map<ID3D11SamplerState*, bool> g_mine; bool g_on = false; float g_bias = 0; unsigned n_swaps = 0, n_made = 0;
ID3D11SamplerState* twin(ID3D11SamplerState* s) {
    if (auto i = g_twin.find(s); i != g_twin.end()) return i->second.t ? i->second.t : s; if (g_mine.count(s) || g_twin.size() > 400) return s;
    D3D11_SAMPLER_DESC d{}; s->GetDesc(&d); const bool aniso = d.Filter == D3D11_FILTER_ANISOTROPIC, lin = d.Filter == D3D11_FILTER_MIN_MAG_MIP_LINEAR || d.Filter == D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    auto rep = [](D3D11_TEXTURE_ADDRESS_MODE a) { return a == D3D11_TEXTURE_ADDRESS_WRAP || a == D3D11_TEXTURE_ADDRESS_MIRROR; };
    ID3D11SamplerState* t = nullptr;
    if ((aniso || (lin && (rep(d.AddressU) || rep(d.AddressV)))) && d.MaxLOD > 0) {            // surfaces; full-screen steps clamp and keep theirs
        D3D11_SAMPLER_DESC b = d; b.MipLODBias = std::clamp(d.MipLODBias + g_bias, -8.f, 8.f); if (aniso) b.MaxAnisotropy = 16;
        ID3D11Device* dev = nullptr; s->GetDevice(&dev); if (FAILED(dev->CreateSamplerState(&b, &t))) t = nullptr; dev->Release(); if (t) { g_mine[t] = true; ++n_made; }
    }
    if (g_twin.size() < 40) BVR_LOG("[textures] sampler %zu: filter %X x%u bias %.2f lod %.0f..%.0f edges %d %d%s", g_twin.size(), unsigned(d.Filter), d.MaxAnisotropy, d.MipLODBias, d.MinLOD, d.MaxLOD, int(d.AddressU), int(d.AddressV), t ? " -> sharper" : "");
    s->AddRef(); g_twin[s] = {t}; return t ? t : s;
}
bool tap(ID3D11SamplerState** v, unsigned n) {
    if (!g_on) return false; bool any = false; for (unsigned i = 0; i < n; ++i) if (v[i]) if (auto* t = twin(v[i]); t != v[i]) { v[i] = t; any = true; } if (any) ++n_swaps; return any;
}
}
void install() { bvr::frame_inspector::set_sampler_tap(&tap); }
void scale(float s) {
    const int how = opt::sharpTex.i(); const float b = how && s > .05f && s < 1.5f ? std::round((std::log2((std::min)(s, 1.f)) - (how == 2 ? 1.f : 0.f)) * 20) / 20 : 0; if (b == g_bias) return;
    g_bias = b; for (auto& i : g_twin) { i.first->Release(); if (i.second.t) i.second.t->Release(); } g_twin.clear(); g_mine.clear(); BVR_LOG("[textures] picked %.2f steps sharper", -b);
}
void begin() { g_on = g_bias < 0; }
void end() { g_on = false; }
void line(char* b, size_t n) { snprintf(b, n, "sharper textures %d: bias %.2f, %u samplers, %u swaps", opt::sharpTex.i(), g_bias, n_made, n_swaps); }
}
