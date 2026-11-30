// Licensed under the MIT License
#pragma once
#include <d3d9.h>

// The implicit single-sample floating depth surface used for reverse Z.
inline constexpr D3DFORMAT orbitalDepthFormat = D3DFMT_D32F_LOCKABLE;
IDirect3D9* CreateOrbitalD3D();
HRESULT CreateOrbitalDevice(IDirect3D9& api, D3DPRESENT_PARAMETERS& presentation,
                            int requestedSamples, DWORD flags, IDirect3DDevice9** device);
