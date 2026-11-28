#pragma once

struct IDirect3DDevice9;

namespace dxvk_livesplit_overlay {

void OnPresent(IDirect3DDevice9* device);
void OnBeforeReset(IDirect3DDevice9* device);

} // namespace dxvk_livesplit_overlay
