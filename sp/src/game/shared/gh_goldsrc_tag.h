#pragma once

// The tag -truehl1 runners wear in the player list, in the race table and in
// chat: "<gh_name> [GoldSrc]". It rides in the announced session name
// (GhostOnlineEngine::sessionName, server.dll), so every host and older client
// shows it with no protocol change; client.dll reads it back to keep the tag
// whole in the player list (GhostHud.cpp), where names are cut for width.
//
// The host keeps at most 31 bytes of a name, so the whole tag always fits and
// gh_name gives way (21 bytes are left for it). Without -truehl1 the name is
// gh_name, untouched.
#define GH_GOLDSRC_TAG " [GoldSrc]"
