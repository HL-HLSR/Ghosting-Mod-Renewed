// How many ticks LiveSplit's game time gains per finished SAVE load, measured from what the game already has: the
// mirror worker's samples of LiveSplit's game time (gh_lsmirror.cpp) against the game's own count of played ticks
// (BlaTimer::FrameUpdate, every tick the player is in the game; no load cost of ours in it). Inside one stretch of
// play the two advance together, so LiveSplit's ticks minus the played ticks is a constant C; across a load C steps
// by what LiveSplit (SourceSplit) added for that load, less the ticks of the one host frame by which the game's
// count begins before SourceSplit's session does after a save load (0.33 ticks at 300 fps, 1.67 at 60). So a load's
// estimate is its step + the ticks a host frame held in the stretch of play after it.
// Lab calibration 2026-11-29 (final-lab n3_measure.py, SourceSplit 3.3.4.6, 30 save loads a run, 60 .. 999 fps):
// SourceSplit's "ticks per finished load" 0, 1, 2 read -0.08 .. 0.01, 0.89 .. 1.06, 1.95 .. 1.97.
// What is NOT measured, so that an honest run never reads wrong:
//  - a level change: its step lacks most of that frame (24 changes at 60 fps: step 0.37, not -0.6);
//  - several loads between two good stretches of play (a quickload burst);
//  - a load whose frames held more than kMaxFrameTicks ticks (under 50 fps: not calibrated);
//  - anything across a moment LiveSplit's game time stood still or went back while the game played (its timer idle,
//    paused, reset, LiveSplit restarted): the chain of stretches is dropped there.
// Only samples taken while the game ran at its normal pace count, for C and for the frame pace: cutsceneless maps
// fast-forward at host_timescale 10 for minutes - ten times the ticks a frame, and LiveSplit's reading runs ticks
// behind there (lab, 60 fps, 2 s of timescale 10 after every load: the spread went from 0.6 to 2.05 with them in).
// Pure: tools\run_clock\ls_loadticks_tests.cpp. Nothing is refused on this; it goes into the run package.
#ifndef GH_LS_LOADTICKS_H
#define GH_LS_LOADTICKS_H
#include <math.h>

namespace GhLsLoadTicks {

const double kSettleSeconds = 0.5;	// a stretch's first samples are left out: LiveSplit catches up after a load
const int kMinSamples = 8;			// a stretch with fewer says nothing (a quickload burst)
const int kListMax = 256;
const double kMaxFrameTicks = 2.0;	// see the head
const int kStoodTicks = 5;			// played ticks between two samples from which LiveSplit must have moved too

struct State {
	double tickRate;		// ticks a second at the normal pace
	// the stretch of play now sampled
	unsigned loads, saveLoads;	// the game's counts of finished loads / save loads when it began
	double began;			// seconds (the worker's clock)
	double sum;
	int n;
	double sFrames, sFramePlayed;	// host frames and the played ticks in them, at the normal pace
	bool haveLast;			// the sample before this one was of this stretch
	int lastFrame, lastPlayed;
	double lastNow;
	// the last counted sample of the run (across stretches): did LiveSplit move since?
	bool haveLs;
	double lsLast;
	int lsPlayed;
	// the last stretch that had enough samples
	bool havePrev;
	double prevC;
	unsigned prevLoads, prevSaveLoads;
	// the result
	int loadsSeen, measured, dropped;
	double total, totalSq;
	int listed;
	float list[kListMax];
	double frames, framePlayed;	// the run's, at the normal pace (information)

	State() { Reset(0, 0, 0.0, 100.0); }
	void Reset(unsigned loadsNow, unsigned saveLoadsNow, double now, double ticksPerSecond) {
		tickRate = ticksPerSecond > 0.0 ? ticksPerSecond : 100.0;
		loads = loadsNow; saveLoads = saveLoadsNow; began = now; sum = 0.0; n = 0;
		sFrames = sFramePlayed = 0.0; haveLast = false; lastFrame = lastPlayed = 0; lastNow = 0.0;
		haveLs = false; lsLast = 0.0; lsPlayed = 0;
		havePrev = false; prevC = 0.0; prevLoads = prevSaveLoads = 0;
		loadsSeen = measured = dropped = 0; total = totalSq = 0.0; listed = 0;
		frames = framePlayed = 0.0;
	}
	void Close() {		// the stretch ends: with enough samples its C is compared with the stretch before
		if (n >= kMinSamples) {
			const double c = sum / n;
			// exactly one load in between, a save load, and its frame pace known and calibrated
			if (havePrev && loads - prevLoads == 1 && saveLoads - prevSaveLoads == 1 && sFrames > 0.0
				&& sFramePlayed / sFrames <= kMaxFrameTicks) {
				const double each = c - prevC + sFramePlayed / sFrames;
				++measured;
				total += each;
				totalSq += each * each;
				if (listed < kListMax) list[listed++] = (float)each;
			}
			havePrev = true;
			prevC = c;
			prevLoads = loads;
			prevSaveLoads = saveLoads;
		}
		sum = 0.0;
		n = 0;
		sFrames = sFramePlayed = 0.0;
		haveLast = false;
	}
	// One sample. lsTicks: LiveSplit's game time in ticks. played: the game's played ticks. loadsNow / saveLoadsNow:
	// finished loads so far, and the save loads among them. inPlay: no level load is open. now: seconds. frame: the
	// host's frame count.
	void Sample(double lsTicks, int played, unsigned loadsNow, unsigned saveLoadsNow, bool inPlay, double now, int frame) {
		if (loadsNow != loads) {
			Close();
			loadsSeen += (int)(loadsNow - loads);
			loads = loadsNow;
			saveLoads = saveLoadsNow;
			began = now;
		}
		if (!inPlay || now - began < kSettleSeconds) {
			haveLast = false;
			return;
		}
		// The game played on and LiveSplit's game time did not (or went back): no step across this moment means
		// anything. The stretch starts again and has no stretch before it.
		if (haveLs && played - lsPlayed >= kStoodTicks && lsTicks < lsLast + 0.5) {
			sum = 0.0;
			n = 0;
			sFrames = sFramePlayed = 0.0;
			haveLast = false;
			havePrev = false;
			++dropped;
		}
		haveLs = true;
		lsLast = lsTicks;
		lsPlayed = played;
		// The sample counts when the game ran at its normal pace since the stretch's sample before it: not a
		// fast-forward (host_timescale), not a stall. A stretch's first sample only begins the measure.
		if (haveLast && played >= lastPlayed && now > lastNow) {
			const double pace = (played - lastPlayed) / ((now - lastNow) * tickRate);
			if (pace >= 0.5 && pace <= 1.5) {
				sum += lsTicks - played;
				++n;
				if (frame > lastFrame) {
					sFrames += frame - lastFrame;
					sFramePlayed += played - lastPlayed;
					frames += frame - lastFrame;
					framePlayed += played - lastPlayed;
				}
			}
		}
		haveLast = true;
		lastFrame = frame;
		lastPlayed = played;
		lastNow = now;
	}
	double TicksPerFrame() const { return frames > 0.0 ? framePlayed / frames : 0.0; }
	double Mean() const { return measured ? total / measured : 0.0; }
	double Spread() const {		// standard deviation of the measured loads
		if (measured < 2) return 0.0;
		const double m = total / measured, v = totalSq / measured - m * m;
		return v > 0.0 ? sqrt(v) : 0.0;
	}
};

// The verdict on a run's list of estimates (the module's env_json.cpp uses the same numbers; here for the test and
// the console command). The centre is a trimmed mean - a tenth of the list, at least one value, cut from each end -
// so one load gone wrong cannot move it. kNeeded estimates before anything is said. "1 tick a load" is the window
// kLow .. kHigh; "not 1" is said only when the centre is clear of the window by three standard errors (the spread
// taken as at least kSpreadFloor, the smallest a calibration run showed): in between nothing is said.
const int kNeeded = 20;
const double kLow = 0.5, kHigh = 1.5, kSpreadFloor = 0.5;

inline double Centre(const float* list, int n) {		// n >= 1; the caller's list is not changed
	float v[kListMax];
	if (n > kListMax) n = kListMax;
	for (int i = 0; i < n; ++i) {		// insertion sort: at most 256, once a run
		float x = list[i];
		int k = i;
		for (; k > 0 && v[k - 1] > x; --k) v[k] = v[k - 1];
		v[k] = x;
	}
	int cut = n >= 3 ? n / 10 : 0;
	if (n >= 3 && cut < 1) cut = 1;
	double s = 0.0;
	for (int i = cut; i < n - cut; ++i) s += v[i];
	return s / (n - 2 * cut);
}

// 1 = LiveSplit adds one tick a load, 0 = it does not, -1 = nothing is said.
inline int Verdict(const float* list, int n, double* centre) {
	if (centre) *centre = 0.0;
	if (n < 1) return -1;
	if (n > kListMax) n = kListMax;
	const double c = Centre(list, n);
	if (centre) *centre = c;
	if (n < kNeeded) return -1;
	double m = 0.0, q = 0.0;
	for (int i = 0; i < n; ++i) { m += list[i]; q += (double)list[i] * list[i]; }
	m /= n;
	double sd = q / n - m * m;
	sd = sd > 0.0 ? sqrt(sd) : 0.0;
	const double se = (sd > kSpreadFloor ? sd : kSpreadFloor) / sqrt((double)n);
	if (c >= kLow && c <= kHigh) return 1;
	return (c < kLow - 3.0 * se || c > kHigh + 3.0 * se) ? 0 : -1;
}

}

#endif
