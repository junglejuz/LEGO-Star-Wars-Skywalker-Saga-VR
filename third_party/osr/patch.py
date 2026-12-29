# LEGO Star Wars VR's changes (1 and 2 taken from our Nioh 3 VR) to the OSR library (OFXR-Bridge, LGPL-3.0, as adapted in LARP-VR). Usage: patch.py <reference src> <copy>
import shutil, sys, os
ref, out = sys.argv[1:3]
if os.path.isdir(out): shutil.rmtree(out)
shutil.copytree(ref, out)
def sub(path, pairs):
    p = os.path.join(out, path); s = open(p, encoding='utf-8', newline='').read(); nl = '\r\n' if '\r\n' in s else '\n'
    for a, b in pairs:
        a, b = a.replace('\n', nl), b.replace('\n', nl)
        if s.count(a) != 1: sys.exit(f'{path}: {s.count(a)} x {a[:80]!r}')
        s = s.replace(a, b)
    open(p, 'w', encoding='utf-8', newline='').write(s)
# 1. SMOOTH: this eye's last picture was copied from the nearest whole pixel. As soon as the head moves, every detail landed up to half a pixel off,
#    another way every picture = the shimmer and the swimming. Read it in between the pixels, with the same sharp filter as the other eye's picture.
sub('d3d12/osr_full_warp.hlsl', [('''    const int2 i = clamp(int2(floor(uv * float2(ColorSize))), int2(0, 0), int2(ColorSize) - 1);
    return tex.Load(int3(i, 0));
''', '''    return sample_sharp(tex, uv);
''')])
# 2. the world scale is 1 (it was read from a RealVR.ini beside the game)
open(os.path.join(out, 'include/xrfg/osr_world_scale_config.hpp'), 'w', encoding='utf-8').write('''#pragma once
#include "xrfg/osr_pose_camera.hpp"
#include <filesystem>
namespace xrfg {
struct OsrGameCameraConfig { float world_scale{}; OsrProducerCameraAxes axes{OsrProducerCameraAxes::view}; };
inline OsrGameCameraConfig osr_game_camera_config_from_ini(const std::filesystem::path&) noexcept { return {1.0F, OsrProducerCameraAxes::view}; }
}
''')
# 3. NOCOCKPIT (LEGO Star Wars): everything nearer than 0.6 m counted as attached to the camera (dashboard, hands) and did not move with the world. Here the camera follows a toy figure and walls
#    stand 0.12 - 0.7 away: they froze and tore on every turn. Only what is nearer than 2 cm counts now.
sub('include/xrfg/osr_full_warp.hpp', [('kOsrFullLockedDistanceMetres = 0.6F;', 'kOsrFullLockedDistanceMetres = 0.02F;')])
# 4. MARGIN (LEGO Star Wars): our eye pictures sit off-centre on an even canvas; the empty margin is marked with depth -1. A place that falls in the other eye's margin was NOT seen by it
#    (the library took it for "seen, and the thing has moved away" and threw this eye's own last picture out there).
_load = 'nearest = max(nearest, SourceDepth.Load(int3(clamp(base + int2(dx, dy), int2(0, 0), int2(DepthSize) - 1), 0)));'
sub('d3d12/osr_full_warp.hlsl', [
 ('                    ' + _load + '\n            hidden = nearest >', '                    { const float seen = SourceDepth.Load(int3(clamp(base + int2(dx, dy), int2(0, 0), int2(DepthSize) - 1), 0)); nearest = max(nearest, seen); blank = blank || seen < 0; }\n            hidden = blank || nearest >'),
 ('                    ' + _load + '\n            not_farther = expected', '                    { const float seen = SourceDepth.Load(int3(clamp(base + int2(dx, dy), int2(0, 0), int2(DepthSize) - 1), 0)); nearest = max(nearest, seen); blank = blank || seen < 0; }\n            not_farther = blank || expected'),
 ('    bool hidden = true; // outside', '    bool blank = false; bool hidden = true; // outside'),
 ('    bool not_farther = (Flags&1024u)==0;', '    bool blank = false; bool not_farther = (Flags&1024u)==0;')])
# 5. NOLEARN (LEGO Star Wars): the library tries to learn a depth offset from the movement field and then rewrites the depth. Our depth and movement are exact; it "learned" one after a second and lost near walls.
sub('d3d12/osr_depth_convert.hlsl', [('    if (calibration.w >= float(CalibrationSupport) && isfinite(depth) &&', '    if (false && calibration.w >= float(CalibrationSupport) && isfinite(depth) &&')])
# 6. SHAPE (LEGO Star Wars): the view's width was worked out from the picture's pixel shape (square pixels). Headset pictures are not always square-pixelled: here every distance between the eyes
#    came out 12 % too small. The real width / height of the view now comes from the caller (0 = as before).
sub('adapter/abi.h', [('    float camera[16];\n};', '    float camera[16];\n    float aspect, unused;   // width / height of the VIEW (tangents), 0 = square pixels\n};'), ('static_assert(sizeof(LarpFrame)==184);', 'static_assert(sizeof(LarpFrame)==192);')])
sub('adapter/guide.hpp', [('        const double aspect = double(guide.output_width) / guide.output_height;', '        const double aspect = f.aspect > 0 ? double(f.aspect) : double(guide.output_width) / guide.output_height;')])
