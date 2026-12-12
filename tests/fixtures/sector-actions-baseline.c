// Frozen touching-sector dispatch before Batch 7.
void BaselineSectorActions(mobj_t *mobj, boolean continuous, boolean sectorchanged)
{
	sector_t *originalsector;

	if (mobj->subsector == NULL)
	{
		return;
	}

	originalsector = mobj->subsector->sector;

	if (mobj->player != NULL)
	{
		if (mobj->player->spectator == true)
		{
			// Ignore spectators.
			return;
		}

		if (mobj->player->pflags & PF_NOCONTEST)
		{
			// Ignore NO CONTEST.
			return;
		}
	}

	P_CheckMobj3DFloorAction(mobj, originalsector, continuous, sectorchanged);
	if TELEPORTED(mobj)	return;

	P_CheckMobjPolyobjAction(mobj, continuous, sectorchanged);
	if TELEPORTED(mobj)	return;

	P_CheckMobjSectorAction(mobj, originalsector, continuous, sectorchanged);
}
