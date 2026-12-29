#pragma once
#include <d3d9.h>
#include <d3d11.h>
namespace bvr::aa::native9 {
bool adopt(IDirect3DDevice9*);
ID3D11Device* device();
ID3D11DeviceContext* context();
// Shared images have no keyed mutex: transfer completes the 9 producer and
// waits for a previous 11 reader before reusing a slot. finish_reads marks
// actual consumer work, after all VR/core reads have been enqueued.
ID3D11Texture2D* colour(IDirect3DSurface9*,unsigned slot);
bool depth(IDirect3DSurface9*,ID3D11Texture2D**,ID3D11ShaderResourceView**);   // = depth_begin + depth_finish
// P2 DEPTHLATE (ACBVR 2026-11-20): begin = the native9 pack draw + its event (no CPU wait); finish = wait for that event and decode on
// D3D11. Called at the depth freeze (mid-frame) and at Present: the mid-frame GPU drain is gone.
bool depth_begin(IDirect3DSurface9*);
bool depth_finish(ID3D11Texture2D**,ID3D11ShaderResourceView**);
bool finish_reads();
// P4 OVERLAPBEGIN: colour_issue = the copy + its event, no CPU wait; wait_issued = wait for the last issued copy (no-op when none).
ID3D11Texture2D* colour_issue(IDirect3DSurface9*,unsigned slot);
bool wait_issued();
bool nowait_command(const char* onOffStatus);   // P4 NOWAIT test (verified by corner-pixel frame codes; auto-off on a stale read)
bool drain();
void reset();
void shutdown(); // Offline harness cleanup, before loader-lock teardown.
}
