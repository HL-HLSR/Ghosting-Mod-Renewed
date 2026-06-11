#include "GhostRun.h"
#include "runline.h"
//#include "OnlineGhostRun.h"
#pragma once
class GhostEngine {

public:
	GhostEngine() {
	};
	//gets the singleton Engine instance
	static GhostEngine* getEngine();
	CUtlVector<GhostRun*> ghosts;
	//CUtlVector<OnlineGhostRun*> onlineGhosts;
	static GhostEngine* instance;
	static float flPlayTime;
	static unsigned char ghostRed;
	static unsigned char ghostGreen;
	static unsigned char ghostBlue;
	static unsigned char trailRed;
	static unsigned char trailGreen;
	static unsigned char trailBlue;
	static unsigned char trailLength;
	static float GetPlayTime();
	bool isActive();
	//convars
	void initVars();
	bool shouldDrawTrails();
	bool shouldAutoRecord();
	unsigned char getTrailLength();
	unsigned char getGhostColorRed();
	unsigned char getGhostColorGreen();
	unsigned char getGhostColorBlue();
	unsigned char getTrailColorRed();
	unsigned char getTrailColorGreen();
	unsigned char getTrailColorBlue();
	void EndRun(GhostRun*);
	void StartRun(const char*, bool);
	void ResetGhosts(void);
	void restartAllGhosts(void);
	void playAllGhosts();
	void transferGhostData(void);

	
	GhostRun* getRun(GhostEntity*);
	void stopAllRuns();	

};