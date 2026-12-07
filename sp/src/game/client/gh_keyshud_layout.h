// The full keyboard view's parts (gh_keyshud_full_nav / _numpad / _mousebuttons, gh_keyshud_mouse), in quarter keys,
// each with the gap before it: main block 0-60, navigation 60-74, numpad 74-92, mouse buttons 92-106, movement box
// 106-120. A part switched off is left out and the ones after it close up (owner 2026-12-07).
// Pure: tools\hud\keyshud_layout_tests.cpp.
#ifndef GH_KEYSHUD_LAYOUT_H
#define GH_KEYSHUD_LAYOUT_H

struct GhKbParts
{
	bool on[4];	// navigation, numpad, mouse buttons, movement box

	// Where quarter q is drawn; -1 inside a part that is off.
	int Q(int q) const
	{
		static const int edge[5] = { 60, 74, 92, 106, 120 };
		int shift = 0;
		for (int i = 0; i < 4 && q >= edge[i]; i++)
		{
			if (q < edge[i + 1])
				return on[i] ? q - shift : -1;
			if (!on[i])
				shift += edge[i + 1] - edge[i];
		}
		return q - shift;
	}

	// The whole width: 120 with every part on.
	int Quarters() const
	{
		static const int width[4] = { 14, 18, 14, 14 };
		int n = 60;
		for (int i = 0; i < 4; i++)
			n += on[i] ? width[i] : 0;
		return n;
	}
};

#endif
