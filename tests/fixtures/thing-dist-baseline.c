// Frozen from upstream's R_ThingWithinDist (src/r_things.cpp as it was at 778d9c3ac): the distance is computed first, with
// R_PointToDist, whatever limit_dist and the thing's flags are. It is the pre-change text, kept so the test compares the
// production R_ThingWithinDist with it; only the function's name is changed.

boolean OriginalR_ThingWithinDist (mobj_t *thing, fixed_t limit_dist)
{
	const fixed_t dist = R_PointToDist(thing->x, thing->y);

	if (limit_dist)
	{
		// MF_DRAWFROMFARAWAY: visible from any distance
		if (!(thing->flags & MF_DRAWFROMFARAWAY) && dist > limit_dist)
		{
			return false;
		}
	}

	return true;
}
