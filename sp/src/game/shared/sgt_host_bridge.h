#pragma once
#include <stddef.h>
#include "sgt_api.h"

struct GhSoundscapeKey;

// Module-local typed adapters. No SDK-owned object is transferred to the addon.
void GhOptimizeBridge_Initialize(void* engineClient, void* engineServer, void* fileSystem, void* materialSystem);
void GhOptimizeBridge_Shutdown();
bool GhOptimizeBridge_Attached();
// The actual verified provider's module, independent of its disk filename.
// Main thread only; no retained reference is transferred to the caller.
void* GhOptimizeBridge_ProviderModule();
// The attached provider's API table (const SGT_API*), or NULL; read only.
const void* GhOptimizeBridge_ProviderApi();
// client.dll: where the autoload looks for the sibling sourceoptimizetool.dll (UTF-8, "" before
// it looked); always "" in server.dll.
const char* GhOptimizeBridge_SiblingPath();
void GhOptimizeBridge_LegacyChanged(unsigned setting);
void GhOptimizeBridge_HostEvent(unsigned phase, const char* map, bool dedicated, int maxClients, void* context = NULL);
void GhOptimizeBridge_PreEvidence(unsigned phase = SGT_PHASE_PRE_EVIDENCE, void* context = NULL);
bool GhOptimizeBridge_GetFeature(unsigned setting, SGT_FeatureState& state);
void GhOptimizeBridge_SetMaterialsPublisher(void (*publish)(bool));
bool GhOptimizeBridge_MaterialsApplied();

bool GhOptimizeBridge_SoundscapeEnabled();
bool GhOptimizeBridge_SoundscapeKeep(const GhSoundscapeKey& key);
void GhOptimizeBridge_SoundscapeRemember(const GhSoundscapeKey& key);
void GhOptimizeBridge_SoundscapeForget();
