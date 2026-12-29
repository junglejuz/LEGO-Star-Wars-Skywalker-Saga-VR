// vrcore D3D12 test host (Phase C, 2026-12-09). Stands in for a D3D12 game: loads the mod's stand-in DLL from its own folder
// (argument 2, default version.dll), creates a D3D12 device, direct queue and flip swapchain, clears each back buffer through a
// command list (so the game queue gets seen), presents, resizes once halfway, presents again.
//   host.exe [seconds=30] [standin.dll]. Exit code 0 = every call succeeded.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <cmath>
#include <cstdio>

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

struct Gpu {
    ID3D12Device* dev{}; ID3D12CommandQueue* q{}; IDXGISwapChain3* sc{}; ID3D12DescriptorHeap* heap{};
    ID3D12CommandAllocator* alloc[2]{}; ID3D12GraphicsCommandList* cl{}; ID3D12Fence* fence{}; UINT64 value{}; HANDLE ev{};
    ID3D12Resource* bb[2]{}; UINT rtvStep{};
    void wait() { q->Signal(fence, ++value); if (fence->GetCompletedValue() < value) { fence->SetEventOnCompletion(value, ev); WaitForSingleObject(ev, 5000); } }
    void views() {
        for (UINT i = 0; i < 2; ++i) {
            sc->GetBuffer(i, IID_PPV_ARGS(&bb[i]));
            D3D12_CPU_DESCRIPTOR_HANDLE hnd = heap->GetCPUDescriptorHandleForHeapStart(); hnd.ptr += i * rtvStep;
            dev->CreateRenderTargetView(bb[i], nullptr, hnd);
        }
    }
    void drop() { for (auto*& b : bb) if (b) { b->Release(); b = nullptr; } }
};

int wmain(int argc, wchar_t** argv) {
    const int seconds = argc > 1 ? _wtoi(argv[1]) : 30;
    const wchar_t* standin = argc > 2 ? argv[2] : L"version.dll";
    wchar_t full[MAX_PATH]{}; GetModuleFileNameW(nullptr, full, MAX_PATH);   // full path: Windows may already hold a
    if (wchar_t* sl = wcsrchr(full, L'\\')) { sl[1] = 0; wcscat_s(full, standin); }  // system copy of this name (version.dll)
    HMODULE p = LoadLibraryW(full);
    wchar_t loaded[MAX_PATH]{}; if (p) GetModuleFileNameW(p, loaded, MAX_PATH);
    wprintf(L"%ls loaded from %ls\n", standin, p ? loaded : L"(failed)");
    Sleep(1500);   // the core installs its D3D12 hooks on its own thread
    WNDCLASSW wc{}; wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"vrcore_d3d12_host";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowW(wc.lpszClassName, L"vrcore d3d12 host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 1296, 759, nullptr, nullptr, wc.hInstance, nullptr);
    Gpu g;
    HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.dev));
    if (FAILED(hr)) { printf("FAIL D3D12CreateDevice 0x%08lx\n", hr); return 3; }
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    g.dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.q));
    IDXGIFactory4* f = nullptr; CreateDXGIFactory1(IID_PPV_ARGS(&f));
    DXGI_SWAP_CHAIN_DESC1 sd{}; sd.Width = 1280; sd.Height = 720; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1* sc1 = nullptr;
    hr = f->CreateSwapChainForHwnd(g.q, wnd, &sd, nullptr, nullptr, &sc1);
    printf("CreateSwapChainForHwnd 0x%08lx\n", hr);
    if (FAILED(hr)) return 3;
    sc1->QueryInterface(IID_PPV_ARGS(&g.sc)); sc1->Release(); f->Release();
    D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 2;
    g.dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g.heap));
    g.rtvStep = g.dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (auto*& a : g.alloc) g.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
    g.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc[0], nullptr, IID_PPV_ARGS(&g.cl)); g.cl->Close();
    g.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence)); g.ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g.views();
    int fails = 0, frames = 0; bool resized = false; UINT w = 1280;
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < ULONGLONG(seconds) * 1000) {
        MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (!resized && GetTickCount64() - start > ULONGLONG(seconds) * 500) {
            g.wait(); g.drop();
            w = 1600;
            hr = g.sc->ResizeBuffers(0, 1600, 900, DXGI_FORMAT_UNKNOWN, 0);
            printf("ResizeBuffers 1600x900 0x%08lx\n", hr);
            if (FAILED(hr)) ++fails;
            g.views(); resized = true;
        }
        const UINT i = g.sc->GetCurrentBackBufferIndex();
        g.wait();   // simple: one frame in flight
        g.alloc[i]->Reset(); g.cl->Reset(g.alloc[i], nullptr);
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = g.bb[i];
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT; b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        g.cl->ResourceBarrier(1, &b);
        D3D12_CPU_DESCRIPTOR_HANDLE hnd = g.heap->GetCPUDescriptorHandleForHeapStart(); hnd.ptr += i * g.rtvStep;
        const float t = (GetTickCount64() - start) / 1000.f;
        const float c[4] = {0.5f + 0.5f * sinf(t), 0.5f + 0.5f * sinf(t * 1.3f), 0.63f, 1};
        g.cl->ClearRenderTargetView(hnd, c, 0, nullptr);
        const float white[4] = {1, 1, 1, 1};
        D3D12_RECT r{LONG(100 + (frames * 4) % (w - 300)), 200, LONG(300 + (frames * 4) % (w - 300)), 400};
        g.cl->ClearRenderTargetView(hnd, white, 1, &r);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        g.cl->ResourceBarrier(1, &b);
        g.cl->Close();
        ID3D12CommandList* lists[] = {g.cl};
        g.q->ExecuteCommandLists(1, lists);
        hr = g.sc->Present(1, 0);
        if (FAILED(hr) && ++fails < 5) printf("Present 0x%08lx\n", hr);
        ++frames;
    }
    g.wait();
    printf("frames %d in %d s, failures %d\n", frames, seconds, fails);
    g.drop(); g.sc->Release(); g.q->Release(); g.dev->Release();
    DestroyWindow(wnd);
    return fails ? 4 : 0;
}
