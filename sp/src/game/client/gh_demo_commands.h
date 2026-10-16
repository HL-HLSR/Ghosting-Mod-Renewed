#pragma once

// Execute a single native command now. ExecuteClientCmd can defer execution
// when called from inside Cbuf_Execute, allowing an old stop to kill the next
// save/load segment. Dispatch keeps the native callback and installed hooks.
static bool GhDemoDispatch(const char* text) {
    if (!ThreadInMainThread()) return false;
    CCommand args;
    if (!args.Tokenize(text) || !args.ArgC()) return false;
    ConCommand* command = g_pCVar->FindCommand(args.Arg(0));
    if (!command) return false;
    command->Dispatch(args);
    return true;
}
