static boolean FrozenPrefilter(const mobj_t *thing)
{
	const INT64 blockdist = (INT64)thing->radius + g_tm.thing->radius;
	const INT64 dx = (INT64)thing->x - g_tm.x;
	const INT64 dy = (INT64)thing->y - g_tm.y;

	if (blockdist > INT32_MAX || blockdist < INT32_MIN
		|| dx <= INT32_MIN || dx > INT32_MAX || dy <= INT32_MIN || dy > INT32_MAX)
		return false; // Leave it to upstream's own test.

	return (dx < 0 ? -dx : dx) >= blockdist || (dy < 0 ? -dy : dy) >= blockdist;
}
