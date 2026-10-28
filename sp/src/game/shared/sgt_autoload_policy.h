#ifndef SGT_AUTOLOAD_POLICY_H
#define SGT_AUTOLOAD_POLICY_H
#include <stddef.h>
#include <stdint.h>
namespace sgt { namespace autoload {
enum Action { kNoAction, kQueuePluginLoad, kExecAutoloadConfig };
enum State { kInitial, kWaitingReady, kWaitingReadyInGame, kQueuedAwaitingAttach,
    kQueuedLateAwaitingAttach, kComplete, kCompleteLate, kDisabled, kMissingFile,
    kManualProvider, kForeignCanonical, kTimedOut };
struct Inputs {
    bool enabled, filePresent, clientReady, serverReady, sameOwnerThread;
    bool providerAttached, knownForeignCanonical, gameActive;
    uint64_t timeMs;
    Inputs() : enabled(true), filePresent(false), clientReady(false),
        serverReady(false), sameOwnerThread(false), providerAttached(false),
        knownForeignCanonical(false), gameActive(false), timeMs(0) {}
};
class Policy {
public:
    // One policy per client-process startup, stepped only by the owner main
    // thread. Actions are returned once: the caller dispatches them; there is
    // deliberately no retry, engine access, module loading, I/O or allocation.
    explicit Policy(uint64_t timeoutMs = 15000) : state_(kInitial),
        timeoutMs_(timeoutMs), startMs_(0), lastMs_(0), started_(false), late_(false) {}
    Action Step(const Inputs& input) {
        if (state_ >= kComplete) return kNoAction;
        if (!input.enabled) { state_ = kDisabled; return kNoAction; }
        if (input.knownForeignCanonical) { state_ = kForeignCanonical; return kNoAction; }
        if (!input.filePresent) { state_ = kMissingFile; return kNoAction; }
        if (!started_) {
            started_ = true;
            startMs_ = lastMs_ = input.timeMs;
        }
        if (input.timeMs < lastMs_ || input.timeMs - startMs_ >= timeoutMs_) {
            state_ = kTimedOut;
            return kNoAction;
        }
        lastMs_ = input.timeMs;
        late_ = late_ || input.gameActive;
        const bool queued = state_ == kQueuedAwaitingAttach || state_ == kQueuedLateAwaitingAttach;
        if (input.providerAttached && !queued) {
            state_ = kManualProvider;
            return kNoAction;
        }
        const bool ready = input.clientReady && input.serverReady && input.sameOwnerThread;
        if (queued) {
            state_ = late_ ? kQueuedLateAwaitingAttach : kQueuedAwaitingAttach;
            if (input.providerAttached && ready) {
                state_ = late_ ? kCompleteLate : kComplete;
                return kExecAutoloadConfig;
            }
            return kNoAction;
        }
        if (!ready) {
            state_ = late_ ? kWaitingReadyInGame : kWaitingReady;
            return kNoAction;
        }
        // A late label is diagnostic only. It never grants native hooks a
        // fresh-menu qualification; existing native startup guards still own it.
        state_ = late_ ? kQueuedLateAwaitingAttach : kQueuedAwaitingAttach;
        return kQueuePluginLoad;
    }
    State GetState() const { return state_; }
    bool WasLateStart() const { return late_; }
private:
    State state_;
    uint64_t timeoutMs_, startMs_, lastMs_;
    bool started_, late_;
};
inline bool IsPathSeparator(wchar_t value) { return value == L'\\' || value == L'/'; }
inline bool PathBaseEquals(const wchar_t* base, size_t length, const wchar_t* wanted) {
    for (size_t i = 0; i != length; ++i) {
        if (!wanted[i]) return false;
        wchar_t value = base[i];
        if (value >= L'a' && value <= L'z') value -= L'a' - L'A';
        if (value != wanted[i]) return false;
    }
    return wanted[length] == 0;
}
inline bool IsReservedPathSegment(const wchar_t* segment, size_t length) {
    size_t baseLength = 0;
    while (baseLength < length && segment[baseLength] != L'.') ++baseLength;
    while (baseLength && segment[baseLength-1] == L' ') --baseLength;
    if (PathBaseEquals(segment, baseLength, L"CON") ||
        PathBaseEquals(segment, baseLength, L"PRN") ||
        PathBaseEquals(segment, baseLength, L"AUX") ||
        PathBaseEquals(segment, baseLength, L"NUL") ||
        PathBaseEquals(segment, baseLength, L"CONIN$") ||
        PathBaseEquals(segment, baseLength, L"CONOUT$")) return true;
    if (baseLength != 4) return false;
    const unsigned digit = static_cast<unsigned>(segment[3]);
    const bool deviceDigit = (digit >= '1' && digit <= '9') ||
        digit == 0xb9 || digit == 0xb2 || digit == 0xb3;
    return deviceDigit && (PathBaseEquals(segment, 3, L"COM") || PathBaseEquals(segment, 3, L"LPT"));
}
// pathCapacity is the readable wchar_t bound, including a terminating NUL.
// Only ordinary local drive-absolute paths are accepted. The caller resolves
// the actual loaded client.dll directory and verifies that exact sibling file.
// This helper neither canonicalizes paths nor verifies module/file identity.
inline bool BuildPluginLoadCommand(const wchar_t* path, size_t pathCapacity,
    char* output, size_t outputCapacity) {
    if (output && outputCapacity) output[0] = 0;
    if (!path || !output || !outputCapacity || !pathCapacity) return false;
    const size_t maximumPathChars = 32768;
    const size_t scanCapacity = pathCapacity < maximumPathChars ? pathCapacity : maximumPathChars;
    size_t length = 0;
    while (length < scanCapacity && path[length]) ++length;
    if (length == scanCapacity || length < 4) return false;
    const bool driveLetter = (path[0] >= L'A' && path[0] <= L'Z') ||
        (path[0] >= L'a' && path[0] <= L'z');
    if (!driveLetter || path[1] != L':' || !IsPathSeparator(path[2])) return false;
    size_t segmentStart = 3;
    size_t utf8Bytes = 0;
    for (size_t i = 0; i < length; ++i) {
        const unsigned value = static_cast<unsigned>(path[i]);
        if (value < 32 || value == 127 || value == '"' || value == ';' ||
            value == '<' || value == '>' || value == '|' || value == '?' || value == '*' ||
            (value == ':' && i != 1)) return false;
        if (i >= 3 && IsPathSeparator(path[i])) {
            if (i == segmentStart || path[i-1] == L'.' || path[i-1] == L' ') return false;
            if (IsReservedPathSegment(path+segmentStart, i-segmentStart)) return false;
            segmentStart = i + 1;
        }
        if (value >= 0xd800 && value <= 0xdbff) {
            if (i+1 >= length) return false;
            const unsigned next = static_cast<unsigned>(path[i+1]);
            if (next < 0xdc00 || next > 0xdfff) return false;
            ++i;
            utf8Bytes += 4;
        } else if ((value >= 0xdc00 && value <= 0xdfff) || value > 0xffff) {
            return false;
        } else {
            utf8Bytes += value < 0x80 ? 1 : (value < 0x800 ? 2 : 3);
        }
    }
    if (segmentStart == length || path[length-1] == L'.' || path[length-1] == L' ') return false;
    if (IsReservedPathSegment(path+segmentStart, length-segmentStart)) return false;
    // 13 prefix bytes, one closing quote and one terminating NUL. All counts
    // are bounded above by 32767 UTF16 units, so additions cannot overflow.
    if (utf8Bytes + 15 > outputCapacity) return false;
    static const char prefix[] = "plugin_load \"";
    size_t used = 0;
    for (; used < sizeof(prefix)-1; ++used) output[used] = prefix[used];
    for (size_t i = 0; i < length; ++i) {
        unsigned value = static_cast<unsigned>(path[i]);
        if (value >= 0xd800 && value <= 0xdbff) {
            const unsigned next = static_cast<unsigned>(path[++i]);
            value = 0x10000 + ((value-0xd800) << 10) + (next-0xdc00);
        }
        if (value < 0x80) output[used++] = static_cast<char>(value);
        else if (value < 0x800) {
            output[used++] = static_cast<char>(0xc0 | (value >> 6));
            output[used++] = static_cast<char>(0x80 | (value & 0x3f));
        } else if (value < 0x10000) {
            output[used++] = static_cast<char>(0xe0 | (value >> 12));
            output[used++] = static_cast<char>(0x80 | ((value >> 6) & 0x3f));
            output[used++] = static_cast<char>(0x80 | (value & 0x3f));
        } else {
            output[used++] = static_cast<char>(0xf0 | (value >> 18));
            output[used++] = static_cast<char>(0x80 | ((value >> 12) & 0x3f));
            output[used++] = static_cast<char>(0x80 | ((value >> 6) & 0x3f));
            output[used++] = static_cast<char>(0x80 | (value & 0x3f));
        }
    }
    output[used++] = '"';
    output[used] = 0;
    return true;
}
} }
#endif
