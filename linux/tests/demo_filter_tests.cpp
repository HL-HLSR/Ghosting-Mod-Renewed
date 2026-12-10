// The demo command filter's pure part (2026-12-11): the name a recorded console command is judged by.
// The very header client.so compiles (gh_demo_viewer_state.h). Run: linux/tests/run_tests.sh
#include <stdio.h>
#include <string.h>

#include "gh_demo_viewer_state.h"

static int g_failed = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static bool Judged(const char* name, const char* first, const char* expected) {
	return !strcmp(GhViewer::JudgedName(name, first), expected);
}

int main() {
	// The four engine commands that set a cvar by name are judged by that cvar, in any letter case.
	CHECK(Judged("incrementvar", "gh_demo_allow_commands", "gh_demo_allow_commands"));
	CHECK(Judged("toggle", "gh_demo_allow_commands", "gh_demo_allow_commands"));
	CHECK(Judged("multvar", "gh_demo_allow_commands", "gh_demo_allow_commands"));
	CHECK(Judged("setinfo", "gh_name", "gh_name"));
	CHECK(Judged("IncrementVar", "GH_DEMO_ALLOW_COMMANDS", "GH_DEMO_ALLOW_COMMANDS"));
	CHECK(Judged("toggle", "cl_showpos", "cl_showpos"));
	// Every other command is judged by its own name, whatever its argument is.
	CHECK(Judged("echo", "gh_demo_allow_commands", "echo"));
	CHECK(Judged("toggles", "gh_demo_allow_commands", "toggles"));
	CHECK(Judged("togg", "gh_demo_allow_commands", "togg"));
	CHECK(Judged("gh_name", "x", "gh_name"));
	// A setter without an argument sets nothing.
	CHECK(Judged("toggle", "", "toggle"));
	CHECK(Judged("incrementvar", NULL, "incrementvar"));

	// One recorded text is cut into commands first (NextCommand), so the setter is found behind a ';' too.
	const char* text = "echo hi; incrementvar gh_demo_allow_commands 0 1 1";
	char part[128];
	CHECK(GhViewer::NextCommand(text, part, sizeof(part)) && !strcmp(part, "echo hi"));
	CHECK(GhViewer::NextCommand(text, part, sizeof(part)) && !strcmp(part, " incrementvar gh_demo_allow_commands 0 1 1"));
	CHECK(!GhViewer::NextCommand(text, part, sizeof(part)));

	printf("demo_filter_tests: %d checks, %d failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
