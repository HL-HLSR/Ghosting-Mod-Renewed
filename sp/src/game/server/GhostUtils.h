#pragma once
#include "cbase.h"
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#include <sstream>
#include "filesystem.h"
#include "runline.h"
#include "Color.h"
#include "tier1/utlbuffer.h"
#include "gh_input_validation.h"
#include "gh_demo_paths.h"


class GhostUtils {
public:
	// The colour cvar parser (getColor, with splitByDelimeter/fixInts) lived
	// here; GhParseColorCvar in GhostEngine.cpp is now the only one, so the
	// two can no longer disagree on what "R G B" means.

	struct GhostData {
		unsigned char version;
		unsigned char game;
		unsigned char trailLength;
		unsigned char trailRed;
		unsigned char trailGreen;
		unsigned char trailBlue;
		unsigned char ghostRed;
		unsigned char ghostGreen;
		unsigned char ghostBlue;
		unsigned char firstByte;
		float finalTime;
		CUtlVector<RunLine> RunData;
		// The runner's own keys for the actions this run records. Read by every
		// build, not just the verifier - see BLOCK_DISPLAY_BINDS in runline.h.
		// Empty for runs recorded before the block existed, and for online
		// ghosts, which have no file at all.
		CUtlVector<GhostDisplayBind> displayBinds;

		GhostData() : version(0), game(0), trailLength(0), trailRed(0), trailGreen(0), trailBlue(0), ghostRed(0), ghostGreen(0), ghostBlue(0), firstByte(0), finalTime(0.0f) {};

		GhostData(const GhostData& other) {
			firstByte = other.firstByte;
			version = other.version;
			game = other.game;
			ghostRed = other.ghostRed;
			ghostGreen = other.ghostGreen;
			ghostBlue = other.ghostBlue;
			trailLength = other.trailLength;
			trailRed = other.trailRed;
			trailGreen = other.trailGreen;
			trailBlue = other.trailBlue;
			RunData = other.RunData;
			finalTime = other.finalTime;
			displayBinds = other.displayBinds;
		};

		GhostData& operator=(const GhostData& other) {
			firstByte = other.firstByte;
			version = other.version;
			game = other.game;
			ghostRed = other.ghostRed;
			ghostGreen = other.ghostGreen;
			ghostBlue = other.ghostBlue;
			trailLength = other.trailLength;
			trailRed = other.trailRed;
			trailGreen = other.trailGreen;
			trailBlue = other.trailBlue;
			RunData = other.RunData;
			finalTime = other.finalTime;
			displayBinds = other.displayBinds;
			return *this;
		};
	};

	static bool readHeader(IFileSystem* fs, FileHandle_t file, GhostData* data) {
        unsigned char header[10];
        if (!data || fs->Read(header, sizeof(header), file) != sizeof(header)) return false;
        if (header[0] != 0xAF || header[1] < 0x02 || header[1] > GHOST_RUN_VERSION || header[2] != 0x00) {
            Warning("Unsupported or malformed run header.\n");
            return false;
        }
        data->firstByte = header[0]; data->version = header[1]; data->game = header[2];
        data->ghostRed = header[3]; data->ghostGreen = header[4]; data->ghostBlue = header[5];
        data->trailRed = header[6]; data->trailGreen = header[7]; data->trailBlue = header[8];
        data->trailLength = header[9];
        return true;
    }

	// Buffered sequential reader for the frame loop in openRun. readLine used
	// to make one IFileSystem::Read per field - about 17 per frame, so an
	// hour-long ghost cost ~3M engine filesystem calls on the main thread, in
	// gh_play / gh_load / gh_spectate and the autoplay precache. This makes
	// one 16 KB read per few hundred frames. The handle runs ahead of the
	// logical position: Tell() is the logical one, and openRun seeks the
	// handle back to it before the tail readers (which use the handle) start.
	// Lives on openRun's stack - main thread only, from command handlers.
	struct RunReadCursor {
		IFileSystem* fs;
		FileHandle_t f;
		unsigned int base;	// file offset of buf[0]
		unsigned int size;	// file size at open
		int pos, len;
		unsigned char buf[16 * 1024];

		RunReadCursor(IFileSystem* s, FileHandle_t h) : fs(s), f(h), base(s->Tell(h)), size(s->Size(h)), pos(0), len(0) {}

		// False on a short read: the file ended (or failed) inside the request.
		bool Read(void* out, int n) {
			unsigned char* d = (unsigned char*)out;
			while (n > 0) {
				if (pos == len) {
					base += len;
					pos = 0;
					len = fs->Read(buf, (int)sizeof(buf), f);
					if (len <= 0) { len = 0; return false; }
				}
				const int take = Min(n, len - pos);
				memcpy(d, buf + pos, take);
				pos += take; d += take; n -= take;
			}
			return true;
		}
		unsigned int Tell() const { return base + pos; }
		bool AtEnd() const { return Tell() >= size; }
	};

	// `truncated` is set when the frame came up short because the FILE ended -
	// a recording that was never closed - as opposed to bad content.
	static RunLine readLine(RunReadCursor& in, unsigned char version = 0x02, bool* valid = NULL, bool* truncated = NULL) {
		struct RunLine l;
		memset(&l, 0, sizeof(l));
		if (valid) *valid = false;
		if (truncated) *truncated = false;
		auto readExact = [&in, truncated](void* out, int bytes) -> bool {
			if (in.Read(out, bytes)) return true;
			if (truncated) *truncated = true;
			return false;
		};
		// Stats default to "unknown" - only v0x05+ files carry them.
		l.hp = l.armor = l.clip = l.ammo = -1;
		// Standing eye height - only v0x07+ files carry the real (duck) value.
		l.eyeZ = 64;
		// Map and player name.
		//
		// The length is one byte out of the file, so it reaches 255 while
		// l.map and l.name are char[32] (runline.h). This used to Q_strcpy -
		// which is strcpy - straight into them, so any .run claiming a longer
		// name wrote off the end of a stack struct, on every gh_play, gh_load
		// and gh_spectate. The lengths were also uninitialised and every Read
		// return was discarded, so a truncated file copied whatever the stack
		// happened to hold.
		//
		// Read into a fixed buffer and Q_strncpy out of it. That also retires
		// the new[]/delete[] pair this did per sample - fifty allocations a
		// second of recorded run, for two short strings.
		char mapName[256];
		char playerName[256];
		unsigned char mapNameLength = 0;
		unsigned char nameLength = 0;

		if (!readExact(&mapNameLength, sizeof(mapNameLength))) return l;
		if (mapNameLength > 0 && !readExact(mapName, mapNameLength)) return l;
		mapName[mapNameLength] = 0;

		if (!readExact(&nameLength, sizeof(nameLength))) return l;
		if (nameLength > 0 && !readExact(playerName, nameLength)) return l;
		playerName[nameLength] = 0;

		Q_strncpy(l.map, mapName, sizeof(l.map));
		Q_strncpy(l.name, playerName, sizeof(l.name));
		if (!readExact(&l.tim, sizeof(l.tim))) return l;//time
		if (!readExact(&l.x, sizeof(l.x))) return l;//x
		if (!readExact(&l.y, sizeof(l.y))) return l;//y
		if (!readExact(&l.z, sizeof(l.z))) return l;//z
		if (!readExact(&l.yaw, sizeof(l.yaw))) return l;//yaw
		if (version >= 0x04) {
			if (!readExact(&l.pitch, sizeof(l.pitch))) return l;//view pitch
			if (!readExact(&l.weapon, sizeof(l.weapon))) return l;//weapon id
		}
		if (version >= 0x05) {
			if (!readExact(&l.hp, sizeof(l.hp))) return l;//health
			if (!readExact(&l.armor, sizeof(l.armor))) return l;//suit armor
			if (!readExact(&l.clip, sizeof(l.clip))) return l;//weapon clip (-1 = melee/no clip)
			if (!readExact(&l.ammo, sizeof(l.ammo))) return l;//reserve ammo (-1 = none)
		}
		if (version >= 0x06) {
			// +use held prop: byte model length (0 = holding nothing), then the
			// model path + world position/angles.
			unsigned char heldLen = 0;
			if (!readExact(&heldLen, sizeof(heldLen))) return l;
			if (heldLen > 0) {
				char tmp[256];	// heldLen <= 255
				if (!readExact(tmp, heldLen)) return l;
				tmp[heldLen] = 0;
				// All six floats are read BEFORE the name is judged, so the
				// stream stays aligned whatever the name turns out to be.
				float held[6];
				if (!readExact(held, sizeof(held))) return l;
				// An odd prop name - backslashes from propdata gibs, a path
				// older recorders cut at 63 chars - used to throw away the
				// whole run. Now only the prop mirror is dropped for this frame.
				if (!memchr(tmp, 0, heldLen) && GhInput::NormalizeModelPath(tmp, l.heldModel, sizeof(l.heldModel)) && l.heldModel[0]) {
					l.heldX = held[0]; l.heldY = held[1]; l.heldZ = held[2];
					l.heldPitch = held[3]; l.heldYaw = held[4]; l.heldRoll = held[5];
				} else {
					l.heldModel[0] = 0;
				}
			}
		}
		if (version >= 0x07) {
			if (!readExact(&l.eyeZ, sizeof(l.eyeZ))) return l;//eye height (duck state)
		}
		if (version >= 0x03) {
			if (!readExact(&l.paused, sizeof(l.paused))) return l;//paused
		}
		// Written after `paused`, so it is read after it too - the order in the
		// file is what matters here, not the version numbers.
		if (version >= 0x09) {
			if (!readExact(&l.keys, sizeof(l.keys))) return l;//keys held, 32 bits
		} else if (version >= 0x08) {
			// v0x08 wrote a short. Reading four bytes into it would eat the next
			// frame's map-name length and take the whole stream with it.
			unsigned short k16 = 0;
			if (!readExact(&k16, sizeof(k16))) return l;
			l.keys = k16;
		}
        // The DONE sentinel's `tim` is BlaTimer TICKS (100/s at the mod's 0.010
        // interval), not seconds, so the frame bound of 1e6 would reject every
        // finished run longer than 2h46m. 1e9 is still finite, and SaneNumber
        // still turns away NaN/Inf.
        const bool isDoneSentinel = Q_stricmp(l.map, "DONE") == 0;
        if (!GhInput::SaneNumber(l.tim, isDoneSentinel ? 1.0e9f : 1000000.0f) || l.tim < 0) return l;
        const float numbers[] = { l.x, l.y, l.z, l.yaw, l.pitch,
            l.heldX, l.heldY, l.heldZ, l.heldPitch, l.heldYaw, l.heldRoll };
        for (int i = 0; i < ARRAYSIZE(numbers); ++i)
            if (!GhInput::SaneNumber(numbers[i])) return l;
        // Empty map/name fields are delta encoding: reuse the previous frame.
        // Validate an actual map change without rejecting continuation frames.
        // (heldModel needs no check here: it is either "" or came out of
        // NormalizeModelPath above.)
        if (l.map[0] && !GhInput::SafeIdentifier(l.map, 31)) return l;
        if (valid) *valid = true;
        return l;
    }

	static OnlineRunLine createLine(const char* name, const char* map, float vx, float vy, float vz, float x, float y, float z, float pitch = 0.0f, float yaw = 0.0f, unsigned char weapon = 0) {
		struct OnlineRunLine l;
		Q_strncpy(l.name, name, sizeof(l.name));
		Q_strncpy(l.map, map, sizeof(l.map));
		l.velX = vx;
		l.velY = vy;
		l.velZ = vz;
		l.locX = x;
		l.locY = y;
		l.locZ = z;
		l.pitch = pitch;
		l.yaw = yaw;
		l.paused = 0;
		l.weapon = weapon;
		l.hp = l.armor = l.clip = l.ammo = -1.0f;	// filled by the sender (gameinterface)
		l.heldModel[0] = 0;							// filled by the sender (gameinterface)
		l.heldX = l.heldY = l.heldZ = 0.0f;
		l.heldPitch = l.heldYaw = l.heldRoll = 0.0f;
		l.eyeZ = 64.0f;								// filled by the sender (gameinterface)
		l.keys = 0.0f;								// filled by the sender (gameinterface)
		return l;
	}

	// Walks the plain TLV stream that follows the DONE sentinel looking for
	// BLOCK_DISPLAY_BINDS, skipping every other block by its declared length -
	// the same rule that lets an older build read a newer file. Leaves the read
	// position wherever it stopped; the caller restores it.
	static void readDisplayBinds(IFileSystem* fs, FileHandle_t myFile, GhostData* data)
	{
		while (!fs->EndOfFile(myFile))
		{
			unsigned char type = 0;
			if (fs->Read(&type, sizeof(type), myFile) != sizeof(type))
				return;
			if (type == BLOCK_END)
				return;

			int blockLen = 0;
			if (!readBlockLength(fs, myFile, &blockLen, data->version >= 0x0A))
				return;
			if (type != BLOCK_DISPLAY_BINDS)
			{
				fs->Seek(myFile, blockLen, FILESYSTEM_SEEK_CURRENT);
				continue;
			}

			CUtlBuffer block;
			block.EnsureCapacity(blockLen);
			if (blockLen && fs->Read(block.Base(), blockLen, myFile) != blockLen) return;
			block.SeekPut(CUtlBuffer::SEEK_HEAD, blockLen);
			const unsigned char count = block.GetUnsignedChar();
			CUtlVector<GhostDisplayBind> parsed;
			for (int i = 0; i < count && block.IsValid(); ++i) {
				GhostDisplayBind e;
				// A key that claims more bytes than the block holds is a
				// malformed block: keep nothing (see readLenStr).
				if (!readStr8(block, e.key, (int)sizeof(e.key))) return;
				e.bit = data->version >= 0x09 ? block.GetUnsignedInt() : block.GetUnsignedShort();
				if (e.key[0] && e.bit && parsed.Count() < GH_DISPLAY_BIND_MAX)
					parsed.AddToTail(e);
			}
			if (block.IsValid()) data->displayBinds.AddVectorToTail(parsed);
			return;
		}
	}

	static bool openRun(const char* fileName, GhostData* ghostData) {
		if (!fileName) {
			Warning("The file name is null!\n");
			return false;
		}
		char file[256];
		// Q_strncpy: fileName arrives from a console argument, and a long one
		// would have run off this buffer.
		Q_strncpy(file, fileName, sizeof(file));
		V_SetExtension(file, ".run", sizeof(file));
		FileHandle_t myFile = filesystem->Open(file, "rb", "MOD");
		if (myFile == NULL) {
			Warning("File is null!\n");
			return false;
		}
		if (!(readHeader(filesystem, myFile, ghostData))) {
			Warning("Could not read the header!\n");
			filesystem->Close(myFile);
			return false;
		}
		ghostData->RunData.RemoveAll();
		ghostData->displayBinds.RemoveAll();
		ghostData->finalTime = 0.0f;
		// A memory bound (~200 MB of RunLine in a 32-bit process), not a
		// validity rule: frames past it are parsed but not kept, so a very
		// long run still plays its first ~5.5 hours and still reaches DONE
		// and the tail.
		const int kMaxStoredLines = 1000000;
		bool sawDone = false, warnedCap = false;
		RunReadCursor cur(filesystem, myFile);
		while (!cur.AtEnd()) {
			bool valid = false, truncated = false;
			struct RunLine l = readLine(cur, ghostData->version, &valid, &truncated);
			if (!valid) {
				// A recording the game never closed (crash, killed process)
				// stops wherever the last buffered write did, which is almost
				// never a frame boundary. Its complete frames still play, as
				// they always did - only a frame cut short by the END of the
				// file counts as that; bad content is still refused.
				bool keepPartial = truncated && ghostData->RunData.Count() > 0;
				if (keepPartial)
					break;	// reported below, with the other DONE-less case
				Warning("Malformed or truncated run file.\n");
				ghostData->RunData.RemoveAll();
				filesystem->Close(myFile);
				return false;
			}
			if (Q_stricmp("DONE", l.map) == 0) {
				ghostData->finalTime = l.tim;
				sawDone = true;
				break;
			}
			if (ghostData->RunData.Count() < kMaxStoredLines) {
				ghostData->RunData.AddToTail(l);
			} else if (!warnedCap) {
				Warning("%s is longer than %d frames; playback stops there.\n", file, kMaxStoredLines);
				warnedCap = true;
			}
		}

		if (ghostData->RunData.Count() == 0) {
			Warning("Run file is empty!\n");
			filesystem->Close(myFile);
			return false;
		}
		if (!sawDone) {
			// Cut mid-frame, or by luck exactly between two frames.
			Warning("%s ends without DONE (the recording was never closed); using its %d complete frames.\n", file, ghostData->RunData.Count());
		}

		// The runner's key layout, in plain text: it lets a spectator's key
		// panel show the keys THIS runner pressed instead of guessing from the
		// viewer's own binds.
		//
		// The cursor read ahead of the frames: put the handle back on the
		// first byte after the last frame consumed.
		const unsigned int nTailPos = cur.Tell();
		filesystem->Seek(myFile, nTailPos, FILESYSTEM_SEEK_HEAD);
		readDisplayBinds(filesystem, myFile, ghostData);
		filesystem->Seek(myFile, nTailPos, FILESYSTEM_SEEK_HEAD);

		// Every SUCCESSFUL open used to walk out of here without closing. The
		// empty-file path closed and the header-failure path did not, so the
		// leak that mattered was the ordinary one - a handle per run opened,
		// and the mod opens one on every gh_play, gh_load and gh_spectate.
		filesystem->Close(myFile);
		return true;
	}

	static unsigned char readU8(IFileSystem* fs, FileHandle_t f) {
		unsigned char v = 0;
		fs->Read(&v, 1, f);
		return v;
	}
	static unsigned short readU16LE(IFileSystem* fs, FileHandle_t f) {
		unsigned char b[2];
		if (fs->Read(b, 2, f) != 2) return 0;
		return b[0] | (b[1] << 8);
	}
    static bool readBlockLength(IFileSystem* fs, FileHandle_t file, int* length, bool extendedLengths = true) {
        unsigned char size[4] = { 0 };
        if (fs->Read(size, 2, file) != 2) return false;
        unsigned int value = size[0] | (size[1] << 8);
        if (value == 65535 && extendedLengths) {
            if (fs->Read(size, 4, file) != 4) return false;
            value = (unsigned int)size[0] | ((unsigned int)size[1] << 8) |
                ((unsigned int)size[2] << 16) | ((unsigned int)size[3] << 24);
        }
        const unsigned int position = fs->Tell(file), total = fs->Size(file);
        if (value > 4 * 1024 * 1024 || position > total || value > total - position) return false;
        *length = (int)value;
        return true;
    }

	static float readF32(IFileSystem* fs, FileHandle_t f) {
		float v = 0;
		fs->Read(&v, 4, f);
		return v;
	}

	// Length-prefixed string into a fixed buffer; whatever does not fit in
	// capacity-1 is skipped. False, with `dst` empty, when the length could
	// not be read or claims more bytes than the buffer still holds.
	//
	// The pattern this replaces - Get(dst, n); dst[n] = 0; SeekGet(excess) -
	// went wrong on exactly that input: a Get that does not fit copies
	// nothing and sets GET_OVERFLOW, and the SeekGet after it lands back
	// inside the buffer and CLEARS the flag (tier1/utlbuffer.cpp). Parsing
	// carried on misaligned, the closing IsValid() passed, and the entry kept
	// up to capacity-1 bytes of stack.
	static bool readLenStr(CUtlBuffer& b, char* dst, int capacity, int length) {
		dst[0] = 0;
		if (!b.IsValid() || length < 0 || length > b.GetBytesRemaining()) return false;
		const int keep = Min(length, capacity - 1);
		if (keep > 0) b.Get(dst, keep);
		dst[keep] = 0;
		if (length > keep) b.SeekGet(CUtlBuffer::SEEK_CURRENT, length - keep);	// bytes proven present
		return b.IsValid();
	}
	static bool readStr8(CUtlBuffer& b, char* dst, int capacity) {
		const int length = b.GetUnsignedChar();
		return readLenStr(b, dst, capacity, length);
	}
	static bool readStr16(CUtlBuffer& b, char* dst, int capacity) {
		const int length = b.GetUnsignedShort();
		return readLenStr(b, dst, capacity, length);
	}
	// u8/u16 length-prefixed string; see readLenStr.
	static bool readLengthString(CUtlBuffer& buf, char* out, int capacity, bool wide) {
		return wide ? readStr16(buf, out, capacity) : readStr8(buf, out, capacity);
	}

	static int getFileCount(const char* searchkey) {
		const int keyLen = Q_strlen(searchkey);
		int toReturn = 0;
		FileFindHandle_t findHandle = FILESYSTEM_INVALID_FIND_HANDLE; // note: FileFINDHandle
		const char *pFilename = filesystem->FindFirstEx("runs/*.run", "MOD", &findHandle );
		for (; pFilename; pFilename = filesystem->FindNext(findHandle)) {
			if (Q_strnicmp(pFilename, searchkey, keyLen) == 0 && pFilename[keyLen] == '_')
				++toReturn;
		}
		if (findHandle != FILESYSTEM_INVALID_FIND_HANDLE)
			filesystem->FindClose(findHandle);
		return toReturn; // number of entries
	}

	// runs/<name>_NNN.run, the first free number. The ".run" is appended, not
	// set with V_SetExtension: that treated a '.' in the player's name as an
	// extension and replaced everything after it, producing the same existing
	// name forever (the game hung on record). The name is made a Windows file
	// name first (GhDemoPath::RunKey); the shown gh_name is not changed.
	static void generateFileName(const char* nameKey, char* into) {
		char key[128];
		GhDemoPath::RunKey(nameKey, key, sizeof(key));
		int count = GhostUtils::getFileCount(key);
		char fileName[MAX_PATH];
		for (int attempt = 0; attempt < 100000; ++attempt) {
			++count;
			Q_snprintf(fileName, sizeof(fileName), "runs/%s_%03d.run", key, count);
			if (!filesystem->FileExists(fileName, "MOD")) break;
		}
		Q_strncpy(into, fileName, MAX_PATH);
	}

	static void formatTime(float m_flSecondsTime, bool isEndRun, char* into) {
		char m_pszString[32];
		int hours = (int)(m_flSecondsTime / 3600);
		int minutes = (int)(((m_flSecondsTime / 3600) - hours) * 60);
		int seconds = (int)(((((m_flSecondsTime / 3600) - hours) * 60) - minutes) * 60);
		if (isEndRun) {//for the filename
			if (hours > 0) {
				if (minutes > 0) {
					if (seconds > 0) {
						Q_snprintf(m_pszString, sizeof(m_pszString), "%02dh%02dm%02ds",
							hours,//hours
							minutes, //minutes
							seconds);//seconds
					} else {
						Q_snprintf(m_pszString, sizeof(m_pszString), "%02dh%02dm",
						hours,//hours
						minutes); //minutes
					}
				} else {
					if (seconds > 0) {
						Q_snprintf(m_pszString, sizeof(m_pszString), "%02dh%02ds",
							hours,//hours
							seconds);//seconds
					} else {
						Q_snprintf(m_pszString, sizeof(m_pszString), "%02dh",
						hours);//hours
					}
				}
			} else {//hours is 0
				if (minutes > 0) {
					if (seconds > 0) {
						Q_snprintf(m_pszString, sizeof(m_pszString), "%02dm%02ds",
							minutes, //minutes
							seconds);//seconds
					} else {
						Q_snprintf(m_pszString, sizeof(m_pszString), "%02dm",
						minutes); //minutes
					}
				} else {
					if (seconds > 0) {
						Q_snprintf(m_pszString, sizeof(m_pszString), "%02ds",
							seconds);//seconds
					} else {
						// True milliseconds (3 digits), not ten-thousandths.
						int millis = (int)(((((((m_flSecondsTime / 3600) - hours) * 60) - minutes) * 60) - seconds) * 1000);
						if (millis > 999) millis = 999;
						Q_snprintf(m_pszString, sizeof(m_pszString), "%03dmillis", millis);
					}
				}
			}
		} else {
			// True milliseconds (3 digits): 7ms -> 007, 45 -> 045, 123 -> 123.
			int millis = (int)(((((((m_flSecondsTime / 3600) - hours) * 60) - minutes) * 60) - seconds) * 1000);
			if (millis > 999) millis = 999;
			Q_snprintf(m_pszString, sizeof(m_pszString), "%02d:%02d:%02d.%03d",
				hours,//hours
				minutes, //minutes
				seconds,//seconds
				millis);//millis
		}
		Q_strcpy(into, m_pszString);
	}

	//the isEndRun boolean just makes it round off and use '-'s instead of ':'s
	static void getFinalTime(GhostData* toReadFrom, const char* fileName, bool isEndRun, bool loadLess, char* into) {
		char intoTime[32];
		struct GhostData gd;
		if (toReadFrom == NULL) {
			if (openRun(fileName, &gd)) {
				toReadFrom = &gd;
			} else {
				Warning("Could not open run!\n");
				return;
			}
		}
		float finalTime = 0.0f;
		if (loadLess) {
			finalTime = toReadFrom->RunData[toReadFrom->RunData.Count() - 1].tim;
		} else {
			//1 tick = .010 second
			finalTime = toReadFrom->finalTime * .010;
		}
		formatTime(finalTime, isEndRun, intoTime);
		Q_strcpy(into, intoTime);
	}


	static void listRun(const char* fileName) {
		GhostData gd;
		char file[256];
		Q_strcpy(file, "runs/");
		Q_strcat(file, fileName, 256);
		if (openRun(file, &gd)) {
			Msg("Run by: %s\n", gd.RunData[0].name);
			ConColorMsg(Color((int)gd.ghostRed, (int)gd.ghostGreen, (int)gd.ghostBlue, 255), "Ghost Color\n");
			ConColorMsg(Color((int)gd.trailRed, (int)gd.trailGreen, (int)gd.trailBlue, 255), "Trail Color\n");
			if (gd.trailLength > 0) {
				Msg("Trail length: %i seconds\n", gd.trailLength);
			} else {
				Msg("No trail recorded.\n");
			}
			Msg("\n");
			char realtime[32];
			getFinalTime(&gd, NULL, false, false, realtime);
			char loadless[32];
			getFinalTime(&gd, NULL, false, true, loadless);
			Msg("Total time (realtime): %s\n", realtime);
			Msg("Total time (loadless): %s\n", loadless);
		}
	}

};


