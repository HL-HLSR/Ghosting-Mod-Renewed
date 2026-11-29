// How many ticks LiveSplit's game time gains per finished load, measured from what the game already has: the
// mirror worker's samples of LiveSplit's game time (gh_lsmirror.cpp) against the game's own count of played ticks
// (BlaTimer::FrameUpdate, every tick the player is in the game; no load cost of ours in it). Inside one stretch of
// play the two advance together, so LiveSplit's ticks minus the played ticks is a constant C; across a load C steps
// by what LiveSplit (SourceSplit) added for that load. One step is good to about a tick (SourceSplit reads the
// game every few milliseconds, the pipe answer is a little late); the mean over a run's loads is good to a tenth.
// Lab calibration 2026-11-29 (final-lab n3_measure.py, SourceSplit 3.3.4.6, 32 loads a run): its "ticks per finished
// load" 0, 1, 2 give a step of -0.50, 0.66 .. 0.84, 1.78 at 300 fps and -1.64, -0.53 .. -0.73 at 60 fps: the game's
// count of played ticks begins about one host frame before SourceSplit's session does, and a frame holds 0.33 ticks
// at 300 fps and 1.67 at 60. So the ticks one host frame holds (played ticks / host frames, sampled in play) are
// added: Corrected() says about 0.0, 1.0 .. 1.2, 2.1 for the three settings at both frame rates.
// Pure: tools\run_clock\ls_loadticks_tests.cpp. Nothing is refused on this; it goes into the run package.
#ifndef GH_LS_LOADTICKS_H
#define GH_LS_LOADTICKS_H
#include <math.h>

namespace GhLsLoadTicks {

const double kSettleSeconds = 0.5;	// a stretch's first samples are left out: LiveSplit catches up after a load
const int kMinSamples = 8;			// a stretch with fewer says nothing (a quickload burst)
const int kListMax = 256;

struct State {
	// the stretch of play now sampled
	unsigned loads;			// the game's count of finished loads when it began
	double began;			// seconds (the worker's clock)
	double sum;
	int n;
	// the last stretch that had enough samples
	bool havePrev;
	double prevC;
	unsigned prevLoads;
	// the result
	int loadsSeen, measured;
	double total, totalSq;
	int listed;
	float list[kListMax];
	// host frames against played ticks, between samples of one stretch
	bool haveLast;
	int lastFrame, lastPlayed;
	double frames, framePlayed;

	State() { Reset(0, 0.0); }
	void Reset(unsigned loadsNow, double now) {
		loads = loadsNow; began = now; sum = 0.0; n = 0;
		havePrev = false; prevC = 0.0; prevLoads = 0;
		loadsSeen = measured = 0; total = totalSq = 0.0; listed = 0;
		haveLast = false; lastFrame = lastPlayed = 0; frames = framePlayed = 0.0;
	}
	void Close() {		// the stretch ends: with enough samples its C is compared with the stretch before
		if (n >= kMinSamples) {
			const double c = sum / n;
			if (havePrev && loads > prevLoads) {
				const int k = (int)(loads - prevLoads);		// loads between the two stretches (a burst: several)
				const double each = (c - prevC) / k;
				for (int i = 0; i < k; ++i) {
					++measured;
					total += each;
					totalSq += each * each;
					if (listed < kListMax) list[listed++] = (float)each;
				}
			}
			havePrev = true;
			prevC = c;
			prevLoads = loads;
		}
		sum = 0.0;
		n = 0;
	}
	// One sample. lsTicks: LiveSplit's game time in ticks. played: the game's played ticks. loadsNow: finished
	// loads so far. inPlay: no level load is open. now: seconds. frame: the host's frame count.
	void Sample(double lsTicks, int played, unsigned loadsNow, bool inPlay, double now, int frame) {
		if (loadsNow != loads) {
			Close();
			loadsSeen += (int)(loadsNow - loads);
			loads = loadsNow;
			began = now;
		}
		if (!inPlay || now - began < kSettleSeconds) {
			haveLast = false;
			return;
		}
		sum += lsTicks - played;
		++n;
		if (haveLast && frame > lastFrame && played >= lastPlayed) {
			frames += frame - lastFrame;
			framePlayed += played - lastPlayed;
		}
		haveLast = true;
		lastFrame = frame;
		lastPlayed = played;
	}
	double TicksPerFrame() const { return frames > 0.0 ? framePlayed / frames : 0.0; }
	// The measured ticks per load with the frame the two clocks' beginnings are apart added (see the head).
	double Corrected() const { return Mean() + TicksPerFrame(); }
	double Mean() const { return measured ? total / measured : 0.0; }
	double Spread() const {		// standard deviation of the measured loads
		if (measured < 2) return 0.0;
		const double m = total / measured, v = totalSq / measured - m * m;
		return v > 0.0 ? sqrt(v) : 0.0;
	}
};

}

#endif
