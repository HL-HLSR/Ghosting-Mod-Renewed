#pragma once

// The tag -truehl1 runners wear: "<gh_name> [GoldSrc]". It rides in the announced
// session name (GhostOnlineEngine::sessionName, server.dll), so no protocol
// change is needed and every host relays it. Chat and the host's roster and race
// messages show it on every client. The in-game player list (it carries the race
// status column too) shows it whole only on updated clients: GhostHud.cpp
// (client.dll) keeps the tag when it cuts names for width, while builds from
// before that cut every name at 12 bytes, tag included.
//
// A tagged name is at most 28 bytes, the NAME_MAX_LENGTH the host's own config
// recommends, so even such a host keeps it whole (a cut name would not equal
// the one we announced, and the mod's exact "is this me" compares would fail).
// The tag always fits: gh_name gives way (18 bytes are left for it). Without
// -truehl1 the name is gh_name, untouched (up to 31 bytes, as before).
#define GH_GOLDSRC_TAG " [GoldSrc]"
