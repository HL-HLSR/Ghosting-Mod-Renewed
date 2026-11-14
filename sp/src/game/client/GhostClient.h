#ifndef GHOSTCLIENT_H
#define GHOSTCLIENT_H

void InstallGhostBindHook();

// Restores the vtables InstallGhostBindHook redirected. Must run before this
// DLL unloads: bind, unbind, quit, exit and the demo commands belong to the
// engine, and it outlives us.
void RemoveGhostBindHook();

#endif
