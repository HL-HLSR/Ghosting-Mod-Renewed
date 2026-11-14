#pragma once

// Highest .run frame layout this build can write and read. Every optional field
// in GhostUtils::readLine is gated on `version >= N`, which makes older files
// readable forever - but says nothing about newer ones, so readHeader turns a
// higher number away rather than parsing it with the wrong layout.
//   0x03 + paused          0x06 + held prop block
//   0x04 + pitch, weapon   0x07 + eye height (duck state)
//   0x05 + hp/armor/clip/ammo
//   0x08 + keys held, 16 bits (GhostKeyBit_t, game/shared/ghost_keys.h)
//   0x09   keys widened to 32 bits, for the weapon-slot keys
//   0x0A   TLV length 0xffff is followed by a 32-bit LE length (large metadata)
#define GHOST_RUN_VERSION 0x0A
// Written unless a tail block needs the 0x0A extended length; frames are the
// same, so builds that read up to 0x09 still load ordinary runs.
#define GHOST_RUN_VERSION_COMPAT 0x09

// Tail metadata block types (written after DONE sentinel). The verification
// module (gh_verify_api.h) writes its private blocks between the public ones.
enum GhostTailBlockType {
	BLOCK_MOD_VERSION	= 0x09,
	BLOCK_ENCRYPTED_META	= 0x0C,	// the private evidence block of runs made with the verification module
	// The runner's own keys for the actions a run records, in PLAIN TEXT and
	// outside the encrypted blob on purpose. A run stores what was done, never
	// which key did it, so without this a spectator's key panel can only light
	// the keys THEIR OWN binds put those actions on. This is a display detail
	// that belongs to everybody watching, not evidence for a verifier - and
	// reading it must not require the ability to decrypt the rest of the tail.
	BLOCK_DISPLAY_BINDS	= 0x24,
	BLOCK_DEMO_PLAYLIST  = 0x28, // public display index, compared with encrypted evidence by verifier
	BLOCK_END		= 0xFF,
};

#define MAX_BIND_KEY 32
#define MAX_BIND_CMD 256
#define MAX_CVAR_NAME 64
#define MAX_CVAR_VALUE 256
#define MAX_CHEAT_CMD 256
#define MAX_MAP_NAME 32
#define SHA256_HEX_LEN 65	// 64 hex chars + null
#define MAX_MODULE_PATH 260	// Windows MAX_PATH
#define MAX_ALIAS_BODY 512	// alias body can hold a whole script line
#define MAX_CFG_NAME 64
#define MAX_TAMPER_WHAT 64
#define MAX_TAMPER_DETAIL 192
#define MAX_PERSONA_NAME 128	// Steam persona: 32 chars max, up to 4 UTF-8 bytes each
#define MAX_VERSION_STR 32
#define MAX_EMU_ARTIFACTS 256

// The entry structs below are filled field by field by both the recorder
// and the verification module's reader. The constructors are a second line
// of defence: an entry a reader gives up on half-way must never carry stack
// bytes into a report.
struct GhostBindEntry {
	char key[MAX_BIND_KEY];
	char command[MAX_BIND_CMD];

	GhostBindEntry() { key[0] = 0; command[0] = 0; }
};

struct GhostPluginEntry {
	char name[64];
	char description[512];
	char sha256[SHA256_HEX_LEN];	// SHA-256 of the module file (empty if not hashed)

	// Authenticode state of the module file:
	//   0 = signature missing or broken  -> the file was modified
	//   1 = validly signed by Valve      -> original
	//   2 = could not be checked         -> never held against anyone
	//   3 = validly signed, but NOT by Valve (third-party dll living in bin/)
	//   4 = signed, but the chain ends in an untrusted / self-made root - weigh
	//       it against the file's SHA-256 (one command self-signs a swapped DLL)
	// Readers must accept any byte here: treat values they do not know as 2.
	// Filled on the background hash worker, so it costs nothing on the main thread.
	unsigned char sigState;

	GhostPluginEntry() { name[0] = 0; description[0] = 0; sha256[0] = 0; sigState = 2; }
};

struct GhostDemoFile {
    char file[160];
    char map[32];
    float start, end;       // run clock when the segment opened / closed
    uint64 size;
    unsigned char closed;
    char sha256[SHA256_HEX_LEN];
    unsigned startTick, endTick; // engine host_tickcount at open / close
    int headerTicks;             // recorded ticks from the native header
};

struct GhostDemoIssue {
    float timestamp;
    char map[32];
    char detail[160];
};
// Demo issues one run keeps: the recorder stops collecting here and the
// reader refuses a run with more, so the two can never disagree.
#define GH_DEMO_MAX_ISSUES 4096

struct GhostRunMetadata {
    CUtlVector<GhostDemoFile> demoFiles;
    CUtlVector<GhostDemoIssue> demoIssues;
    char demoRunName[65];
    char demoFirstMap[32];
    bool demoIncomplete;
    bool hasDemoChain;
    unsigned char demoRunId[16], demoLastMac[16];
    unsigned demoRecords;
	CUtlVector<GhostBindEntry> binds;
	// The run's length on the mod's own clock (BlaTimer ticks * interval), for
	// the public playlist; -1 until the run ends.
	float finalLocalSeconds;
	char modVersion[64];

	GhostRunMetadata() : finalLocalSeconds(-1.0f) { demoRunName[0] = demoFirstMap[0] = 0; demoIncomplete = false; hasDemoChain = false; memset(demoRunId, 0, sizeof(demoRunId)); memset(demoLastMac, 0, sizeof(demoLastMac)); demoRecords = 0; modVersion[0] = 0; }
};

// One entry of BLOCK_DISPLAY_BINDS: an engine key name ("w", "MWHEELDOWN") and
// the single GhostKeyBit_t it produced for this runner.
#define GH_DISPLAY_BIND_KEYLEN 24
#define GH_DISPLAY_BIND_MAX    48	// generous: several keys may share one action

struct GhostDisplayBind {
	char key[GH_DISPLAY_BIND_KEYLEN];
	// 16 bits on disk in v0x08, 32 from v0x09 - the weapon-slot keys pushed the
	// mask past a short, and this field carries the same values.
	unsigned int bit;

	GhostDisplayBind() { key[0] = 0; bit = 0; }
};

struct RunLine {
		char map[32];
		char name[32];
		float tim;
		float x;
		float y;
		float z;
		float yaw;	// Model yaw. The body stays yaw-only (pitching it would tilt the model).
		float pitch;	// View pitch (format v0x04+; 0 in older runs). Used by first-person spectate.
	unsigned char weapon;	// Active weapon id, see ghost_weapons.h (v0x04+; 0 in older runs).
	// Player stats for the first-person spectator HUD (v0x05+; -1 = unknown /
	// not applicable - old runs, melee clip, weapons without reserve ammo).
	short hp;
	short armor;
	short clip;
	short ammo;
	// +use held prop mirror (v0x06+): model of the prop_physics the player was
	// carrying this frame ("" = nothing) and its world position/angles.
	char heldModel[64];
	float heldX, heldY, heldZ;
	float heldPitch, heldYaw, heldRoll;
	// Eye height over the origin (v0x07+; 64 in older runs). Follows the duck
	// transition, so a first-person spectator's camera crouches too.
	unsigned char eyeZ;
	unsigned char paused;	// 1 = game was paused during this frame
	// Keys held this frame (v0x08+; 0 in older runs), GhostKeyBit_t in
	// game/shared/ghost_keys.h. Drives the key panel while spectating in first
	// person. Written last, so its version gate in GhostUtils::readLine sits
	// after the one for `paused`. 16 bits on disk in v0x08, 32 from v0x09 -
	// the weapon-slot keys pushed the mask past a short.
	unsigned int keys;

	RunLine& operator=(const RunLine& other) {
			Q_strcpy(map, other.map);
			Q_strcpy(name, other.name);
			tim = other.tim;
			x = other.x;
			y = other.y;
			z = other.z;
			yaw = other.yaw;
			pitch = other.pitch;
			weapon = other.weapon;
			hp = other.hp;
			armor = other.armor;
			clip = other.clip;
			ammo = other.ammo;
			Q_strcpy(heldModel, other.heldModel);
			heldX = other.heldX; heldY = other.heldY; heldZ = other.heldZ;
			heldPitch = other.heldPitch; heldYaw = other.heldYaw; heldRoll = other.heldRoll;
			eyeZ = other.eyeZ;
			paused = other.paused;
			keys = other.keys;
			return *this;
		};
};

struct OnlineRunLine {
	char map[32];
	char name[32];
	float velX;
	float velY;
	float velZ;
	float locX;
	float locY;
	float locZ;
	float pitch;	// view pitch (EyeAngles().x)
	float yaw;	// view yaw (EyeAngles().y)
	unsigned char paused;	// 1 = sender's game was paused this frame (freeze the ghost, show status)
	unsigned char weapon;	// sender's active weapon id, see ghost_weapons.h (0 when absent/unknown)
	// Sender's stats for the first-person spectator HUD. Floats because the whole
	// wire protocol is float-based (node relays them as-is); -1 = unknown/none.
	float hp;
	float armor;
	float clip;
	float ammo;
	// +use held prop mirror: model ("" = nothing) + world position/angles.
	char heldModel[64];
	float heldX, heldY, heldZ;
	float heldPitch, heldYaw, heldRoll;
	// Sender's eye height over the origin (follows the duck transition); 64
	// when absent so old senders/hosts keep the standing camera.
	float eyeZ;
	// Keys the sender was holding, GhostKeyBit_t (game/shared/ghost_keys.h).
	// Float like every other optional stat on this protocol; 0 when the sender
	// or the host predates it.
	float keys;

	OnlineRunLine& operator=(const OnlineRunLine& other) {
			Q_strcpy(map, other.map);
			Q_strcpy(name, other.name);
			velX = other.velX;
			velY = other.velY;
			velZ = other.velZ;
			locX = other.locX;
			locY = other.locY;
			locZ = other.locZ;
			pitch = other.pitch;
			yaw = other.yaw;
			paused = other.paused;
			weapon = other.weapon;
			hp = other.hp;
			armor = other.armor;
			clip = other.clip;
			ammo = other.ammo;
			Q_strcpy(heldModel, other.heldModel);
			heldX = other.heldX; heldY = other.heldY; heldZ = other.heldZ;
			heldPitch = other.heldPitch; heldYaw = other.heldYaw; heldRoll = other.heldRoll;
			eyeZ = other.eyeZ;
			keys = other.keys;
			return *this;
		};

};
