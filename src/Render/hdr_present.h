// native_hdr: the window shown in HDR (Windows, renderer native).
//
// The SDK's presenter draws the picture and ImGui into an 8-bit swap chain, and
// neither can be told otherwise. So its swap chain is replaced with one that
// hands it 8-bit textures of the same kind, and at Present turns the finished
// window into scRGB (shaders/hdr.hlsl's PSHdrOutput) in the real, 16-bit
// floating point one.
#pragma once

struct IDXGIFactory2;
struct ID3D12Device;

namespace band3::render::hdr {

// Replaces the swap chains `factory` makes for a window from now on. One that
// can't be made is left as the presenter asked for it, and logged.
void Install(IDXGIFactory2* factory, ID3D12Device* device);

// The window is on a display in HDR, so highlights show. Any thread.
bool Showing();

}  // namespace band3::render::hdr
