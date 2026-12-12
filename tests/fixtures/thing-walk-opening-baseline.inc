	if (g_tm.thing == NULL || P_MobjWasRemoved(g_tm.thing) == true)
		return BMIT_STOP; // func just popped our g_tm.thing, cannot continue.

	// Ignore... things.
	if (thing == NULL || P_MobjWasRemoved(thing) == true)
		return BMIT_CONTINUE;

	// don't clip against self
	if (thing == g_tm.thing)
		return BMIT_CONTINUE;

	// [ZE]: Skip most things before the spectator, hitlag, flag, and respawn tests below, which read three more of the
	// thing's cache lines. This only skips a thing that upstream's distance test further down skips too, and those tests
	// only read and only skip, so the same things are skipped; every other thing still meets upstream's own test.
	if (P_ThingSurelyOutOfReach(thing))
		return BMIT_CONTINUE;

	// Ignore spectators
	if ((g_tm.thing->player && g_tm.thing->player->spectator)
	|| (thing->player && thing->player->spectator))
		return BMIT_CONTINUE;

	// Ignore the collision if BOTH things are in hitlag.
	if (P_MobjIsFrozen(thing) && P_MobjIsFrozen(g_tm.thing))
		return BMIT_CONTINUE;

	if ((thing->flags & MF_NOCLIPTHING) || !(thing->flags & (MF_SOLID|MF_SPECIAL|MF_PAIN|MF_SHOOTABLE|MF_SPRING)))
		return BMIT_CONTINUE;
