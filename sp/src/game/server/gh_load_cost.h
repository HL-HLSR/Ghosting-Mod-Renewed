// What a load costs the run clock (owner 2026-11-29): every FINISHED load during a run - a save load and a level
// change alike - adds one tick. Hard-wired: no cvar, no way to switch it off. It is SourceSplit's own rule for this
// game ("ticks to add to IGT per finished load", locked at 1 for the game folders ghostingmod, episodic and ep2),
// counted the way SourceSplit counts it: once when the player is fully in the game again after a load. A load that
// another load interrupts before the player is in gives nothing; the load that starts a run gives nothing (the run
// is not running yet). Pure: tools\run_clock\load_cost_tests.cpp. The ghost clock has its own tick per load and is
// not this.
#ifndef GH_LOAD_COST_H
#define GH_LOAD_COST_H

namespace GhLoadCost {

const int kTicksEach = 1;

struct Count {
	int saveLoads, mapChanges;
	Count() : saveLoads(0), mapChanges(0) {}
	int Loads() const { return saveLoads + mapChanges; }
	int Ticks() const { return Loads() * kTicksEach; }
};

// The client is fully in the game (BlaTimer::OnClientReady). running: the run clock runs. loadOpen: a level load
// was open (set when a level goes down, cleared here: several loads in a row are one). saveLoad: this level was
// brought up by a save load, else by a level change. Returns the ticks to add to the run clock.
inline int Finished(Count& count, bool running, bool loadOpen, bool saveLoad) {
	if (!running || !loadOpen)
		return 0;
	++(saveLoad ? count.saveLoads : count.mapChanges);
	return kTicksEach;
}

}

#endif
