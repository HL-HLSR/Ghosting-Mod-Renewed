#pragma once
namespace sgt { namespace demo_clock {
// No SDK interface or host callback is retained by the resident native thunk.
// 0: no native engine (offline ABI host); 1: armed; -1: refused exact guard.
int Arm();
void Disarm();
// One diagnostic per segment; never alter the independent .run clock/oracle.
const char* ReadError();
// client.dll shutdown (main thread, after the recorder's ShutdownAddon): put the
// engine's original clock back if the slot is still ours, else pin this DLL.
void Uninstall();
}}
