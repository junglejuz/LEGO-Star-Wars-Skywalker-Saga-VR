#pragma once
struct IDXGISwapChain;
namespace mod::probe {
void install();                              // constant-buffer tap
void on_present(IDXGISwapChain*);
bool command(const char* cmd, const char* args);
void ui();
}
