#pragma once
// Panel look "Brick Galaxy": the shared kit's layout (as in every sibling mod), our own drawing only - no game or film artwork.
//  ground     deep space, slow drifting stars, two far suns; a few long light streaks as if about to jump
//  foot       a row of bricks with studs in the classic colours
//  selection  a blade of blue light with a white core; accents in opening-crawl yellow
//  watermark  a hairline 2 x 4 brick floating inside a ringed planet
#include "vr_panel_kit.hpp"
#include <cstdio>
namespace mod::theme {
using namespace vrpanel;
inline void studs(ImDrawList* dl, float x0, float x1, float y, float h) {
    static const int c[6][3] = {{196, 40, 36}, {242, 205, 55}, {0, 112, 184}, {75, 151, 74}, {218, 133, 65}, {161, 165, 162}};
    const float w = h * 1.9f; int k = 0;
    for (float x = x0; x + 2 * w <= x1 + 1; ++k) {
        const int n = 2 + int(hash01(k * 31 + 5) * 3); const float bw = w * n > x1 - x ? x1 - x : w * n; const int* q = c[int(hash01(k * 17 + 3) * 5.99f)];
        for (float s = x + w * .5f; s < x + bw - w * .3f; s += w) {                       // studs, lit from the upper left
            dl->AddRectFilled(ImVec2(s - w * .28f, y - h * .24f), ImVec2(s + w * .28f, y + 1), rgba(q[0], q[1], q[2], 205), 2.f, ImDrawFlags_RoundCornersTop);
            dl->AddLine(ImVec2(s - w * .22f, y - h * .20f), ImVec2(s + w * .10f, y - h * .20f), rgba(255, 255, 255, 120), 1.3f);
        }
        dl->AddRectFilledMultiColor(ImVec2(x + .7f, y), ImVec2(x + bw - .7f, y + h), rgba(q[0], q[1], q[2], 215), rgba(q[0], q[1], q[2], 215), rgba(q[0] * 6 / 10, q[1] * 6 / 10, q[2] * 6 / 10, 215), rgba(q[0] * 6 / 10, q[1] * 6 / 10, q[2] * 6 / 10, 215));
        dl->AddLine(ImVec2(x + 1, y + .7f), ImVec2(x + bw - 1, y + .7f), rgba(255, 255, 255, 90), 1.f); x += bw;
    }
}
inline void backdrop_space(ImDrawList* dl, ImVec2 p, ImVec2 s, double t) {
    const ImVec2 a(p.x + s.x * .80f, p.y + s.y * .20f), b(p.x + s.x * .22f, p.y + s.y * .86f);
    for (int k = 0; k < 54; ++k) dl->AddCircleFilled(a, s.x * .56f * (1.f - k / 57.f), rgba(36, 74, 150, 1), 96);       // nebula glow
    for (int k = 0; k < 40; ++k) dl->AddCircleFilled(b, s.x * .44f * (1.f - k / 43.f), rgba(120, 40, 96, 1), 72);
    for (int k = 0; k < 9; ++k) { dl->AddCircleFilled(a, 30.f - k * 2.6f, rgba(255, 214, 150, 9 + k * 3), 40); dl->AddCircleFilled(ImVec2(a.x + 74, a.y + 42), 19.f - k * 1.6f, rgba(255, 140, 90, 9 + k * 3), 36); }
    for (uint32_t i = 0; i < 230; ++i) {                                                    // three depths of stars
        const float u = hash01(i * 5 + 1), v = hash01(i * 5 + 2), w = hash01(i * 5 + 3); const int d = i % 3;
        const float x = p.x + float(std::fmod(double(u) * s.x - t * (1.2 + d * 2.4) + s.x * 64, double(s.x))), y = p.y + v * (s.y - 40);
        const float tw = .65f + .35f * std::sin(float(t) * (.6f + w) + i); const int al = int((60 + 55 * d + 60 * w) * tw);
        dl->AddCircleFilled(ImVec2(x, y), .6f + .5f * d + .5f * w, i % 11 == 0 ? rgba(160, 200, 255, al) : i % 13 == 0 ? rgba(255, 220, 170, al) : rgba(255, 255, 255, al), 8);
    }
    const ImVec2 c(p.x + s.x * .56f, p.y + s.y * .46f);                                      // light streaks from one far point
    for (uint32_t i = 0; i < 26; ++i) {
        const float an = 6.2831853f * hash01(i * 9 + 4), ph = float(std::fmod(t * (.05 + .05 * hash01(i * 9 + 5)) + hash01(i * 9 + 6), 1.0));
        const float r0 = s.x * (.30f + .55f * ph * ph), r1 = r0 + s.x * (.02f + .12f * ph); const int al = int(46 * std::sin(3.14159f * ph));
        dl->PushClipRect(p, ImVec2(p.x + s.x, p.y + s.y), true);
        dl->AddLine(ImVec2(c.x + std::cos(an) * r0, c.y + std::sin(an) * r0), ImVec2(c.x + std::cos(an) * r1, c.y + std::sin(an) * r1), rgba(150, 196, 255, al), 1.4f);
        dl->PopClipRect();
    }
    studs(dl, p.x + 14, p.x + s.x - 14, p.y + s.y - 20, 9);
}
inline void crest(ImDrawList* dl, ImVec2 c, float r, int a) {
    const ImU32 g = col(kGold, a), g2 = col(kGold, a / 2);
    dl->AddCircle(c, r * .78f, g, 120, 1.3f); dl->AddCircle(c, r * .74f, g2, 120, 1.f);
    ImVec2 ring[65]; for (int k = 0; k < 3; ++k) { const float e = 1.f + k * .06f;             // tilted ring, broken where it passes behind
        for (int i = 0; i < 65; ++i) { const float q = 3.14159f * i / 64.f, x = std::cos(q) * r * e * 1.12f, y = std::sin(q) * r * .26f * e; ring[i] = ImVec2(c.x + x * .94f - y * .34f, c.y + x * .34f + y * .94f); }
        dl->AddPolyline(ring, 65, k ? g2 : g, 0, 1.2f); }
    const float u = r * .105f; auto iso = [&](float x, float y, float z) { return ImVec2(c.x + (x - y) * u * .87f - u * .9f, c.y + (x + y) * u * .5f - z * u - u * 1.2f); };
    const ImVec2 top[4] = {iso(0, 0, 1.2f), iso(4, 0, 1.2f), iso(4, 2, 1.2f), iso(0, 2, 1.2f)}; dl->AddPolyline(top, 4, g, ImDrawFlags_Closed, 1.5f);
    const ImVec2 side[5] = {iso(0, 2, 1.2f), iso(0, 2, 0), iso(4, 2, 0), iso(4, 0, 0), iso(4, 0, 1.2f)}; dl->AddPolyline(side, 5, g, 0, 1.5f); dl->AddLine(iso(4, 2, 1.2f), iso(4, 2, 0), g, 1.3f);
    for (int x = 0; x < 4; ++x) for (int y = 0; y < 2; ++y) { ImVec2 e[25]; for (int z = 0; z < 2; ++z) { for (int i = 0; i < 25; ++i) { const float q = 6.2831853f * i / 24.f; e[i] = iso(x + .5f + .3f * std::cos(q), y + .5f + .3f * std::sin(q), 1.2f + .22f * z); } dl->AddPolyline(e, 25, z ? g : g2, 0, 1.1f); } }
}
inline const char* have(const char* a, const char* b) { FILE* f = nullptr; if (!fopen_s(&f, a, "rb") && f) { fclose(f); return a; } return b; }
inline void apply(ImGuiIO& io) {
    Look& l = L();
    const int top[3]{4, 6, 16}, low[3]{12, 14, 34}, card[3]{7, 10, 24}, text[3]{240, 244, 250}, dim[3]{158, 170, 196}, hair[3]{120, 150, 210}, gold[3]{255, 221, 45}, dk[3]{166, 128, 18}, glow[3]{28, 92, 196};
    for (int i = 0; i < 3; ++i) { l.bgTop[i] = top[i]; l.bgLow[i] = low[i]; l.card[i] = card[i]; l.text[i] = text[i]; l.dim[i] = dim[i]; l.hair[i] = hair[i]; l.accent[i] = gold[i]; l.accentDk[i] = dk[i]; l.glow[i] = glow[i]; }
    l.faceFile = "C:\\Windows\\Fonts\\bahnschrift.ttf"; l.displayFile = have("C:\\Windows\\Fonts\\framd.ttf", "C:\\Windows\\Fonts\\arialbd.ttf");
    l.titleTrack = 9.f; l.navTrack = .8f; l.corner = 12.f; l.cardAlpha = 205; l.selectStyle = 1; l.boxedNav = true; l.handle = 1;
    l.backdrop = &backdrop_space; l.watermark = &crest; vrpanel::apply(io);
}
}
