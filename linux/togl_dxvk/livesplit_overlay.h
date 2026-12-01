#pragma once

struct IDirect3DDevice9;

namespace dxvk_livesplit_overlay {

void OnPresent(IDirect3DDevice9* device);
void OnBeforeReset(IDirect3DDevice9* device);

#ifdef LIVESPLIT_OVERLAY_TESTS
// Tests: starts the worker without a device; true when it runs.
bool StartForTests();
#endif

} // namespace dxvk_livesplit_overlay
