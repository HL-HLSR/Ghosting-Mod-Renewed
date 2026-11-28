// The size of a func_smokevolume particle grid, the pure half of C_FuncSmokeVolume (no engine types, unit
// tested by tools/saveload_lab/smoke_grid_tests.cpp). A player's crash on d1_eli_01 had the grid -7 x -12 x 3:
// the product 252 looks fine, but FillVolume's x loop never runs, so Update walked 252 unfilled records and
// followed a garbage trade index. Each size must be valid on its own; the product alone proves nothing.
#ifndef GH_SMOKE_GRID_H
#define GH_SMOKE_GRID_H

// Far above any map's volume, and small enough that the record array cannot overflow its size in bytes.
const int kGhSmokeGridMaxCells = 1 << 20;

// One size of the grid, truncated as the stock code does. False when the size cannot be a size at all.
inline bool GhSmokeGrid_Count( float size, float spacing, int &count )
{
	// Written so that a NaN fails too.
	if ( !( size >= 0.0f ) || !( spacing > 0.0f ) )
		return false;

	const float cells = 0.5f + size / spacing;
	if ( !( cells < (float)kGhSmokeGridMaxCells ) )
		return false;

	count = (int)cells;
	return true;
}

// False leaves x, y and z untouched: the bounds are not usable (yet).
inline bool GhSmokeGrid_Compute( float sizeX, float sizeY, float sizeZ, float spacing, int &x, int &y, int &z )
{
	int cx, cy, cz;
	if ( !GhSmokeGrid_Count( sizeX, spacing, cx ) || !GhSmokeGrid_Count( sizeY, spacing, cy ) || !GhSmokeGrid_Count( sizeZ, spacing, cz ) )
		return false;

	const long long total = (long long)cx * cy * cz;
	if ( total > kGhSmokeGridMaxCells )
		return false;

	x = cx;
	y = cy;
	z = cz;
	return true;
}

#endif // GH_SMOKE_GRID_H
