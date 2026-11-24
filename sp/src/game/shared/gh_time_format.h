#pragma once
// The run time as every consumer shows it (HUD, .run, the run package, the LiveSplit block): whole run
// ticks quantised like SourceSplit/LiveSplit (one tick = round(interval * 1e7) * 100 ns, milliseconds
// truncated), so one tick count gives one millisecond value everywhere. At 0.010 every tick is 10 ms.
// No printf: the game projects define _snprintf away, and the private module includes this too.

inline long long GhRunTimeMs(long long ticks, float interval)
{
	const long long tick100ns = (long long)((double)interval * 1e7 + 0.5);
	return ticks > 0 && tick100ns > 0 ? ticks * tick100ns / 10000 : 0;
}

// "h:mm:ss.mmm" from an hour up, else "m:ss.mmm" (49:01.790). out needs 24 bytes.
inline void GhFormatRunTimeMs(long long ms, char* out, int size)
{
	if (!out || size < 24) { if (out && size > 0) out[0] = 0; return; }
	if (ms < 0) ms = 0;
	const long long h = ms / 3600000;
	long long m = h ? ms / 60000 % 60 : ms / 60000;
	char digits[24];
	int n = 0;
	const int s = (int)(ms / 1000 % 60), f = (int)(ms % 1000);
	// right to left: .mmm, ss, :, m (or mm:h...)
	digits[n++] = (char)('0' + f % 10); digits[n++] = (char)('0' + f / 10 % 10); digits[n++] = (char)('0' + f / 100);
	digits[n++] = '.';
	digits[n++] = (char)('0' + s % 10); digits[n++] = (char)('0' + s / 10);
	digits[n++] = ':';
	if (h) {
		digits[n++] = (char)('0' + m % 10); digits[n++] = (char)('0' + m / 10);
		digits[n++] = ':';
		m = h;	// the leading number
	}
	do { digits[n++] = (char)('0' + m % 10); m /= 10; } while (m && n < 23);
	for (int i = 0; i < n; ++i) out[i] = digits[n - 1 - i];
	out[n] = 0;
}
