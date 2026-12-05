// Frozen from K_AddAttackObject through K_FindObjectsForNudging in src/k_botsearch.cpp as it was before the nudge search
// ignored things (the file had no fork changes, so this is upstream's text). K_NudgePredictionTowardsObjects walked it with
// P_BlockThingsIterator(bx, by, K_FindObjectsForNudging). Verbatim.
static struct nudgeSearch_s
{
	mobj_t *botmo;
	angle_t angle;
	fixed_t distancetocheck;

	INT64 gotoAvgX[2], gotoAvgY[2];
	UINT32 gotoObjs[2];

	INT64 avoidAvgX[2], avoidAvgY[2];
	UINT32 avoidObjs[2];
} g_nudgeSearch;

static void K_AddAttackObject(mobj_t *thing, UINT8 side, UINT8 weight)
{
	fixed_t x, y;
	angle_t a, dir;
	UINT8 i;

	I_Assert(side <= 1);

	if (weight == 0)
	{
		return;
	}

	x = thing->x;
	y = thing->y;
	a = R_PointToAngle2(g_nudgeSearch.botmo->x, g_nudgeSearch.botmo->y, x, y);

	dir = a + (side ? -ANGLE_90 : ANGLE_90);
	x += FixedMul(thing->radius, FINECOSINE(dir >> ANGLETOFINESHIFT));
	y += FixedMul(thing->radius, FINESINE(dir >> ANGLETOFINESHIFT));

	x /= mapobjectscale;
	y /= mapobjectscale;

	for (i = 0; i < weight; i++)
	{
		g_nudgeSearch.gotoAvgX[side] += x;
		g_nudgeSearch.gotoAvgY[side] += y;
		g_nudgeSearch.gotoObjs[side]++;
	}
}

/*--------------------------------------------------
	static void K_AddDodgeObject(mobj_t *thing, UINT8 side, UINT8 weight)

		Adds an object to the list that the bot wants to dodge.

	Input Arguments:-
		thing - Object to move away from.
		side - Which side -- 0 for left, 1 for right
		weight - How important this object is.

	Return:-
		None
--------------------------------------------------*/
static void K_AddDodgeObject(mobj_t *thing, UINT8 side, UINT8 weight)
{
	fixed_t x, y;
	angle_t a, dir;
	UINT8 i;

	I_Assert(side <= 1);

	if (weight == 0)
	{
		return;
	}

	x = thing->x;
	y = thing->y;
	a = R_PointToAngle2(g_nudgeSearch.botmo->x, g_nudgeSearch.botmo->y, x, y);

	dir = a + (side ? -ANGLE_90 : ANGLE_90);
	x += FixedMul(thing->radius, FINECOSINE(dir >> ANGLETOFINESHIFT));
	y += FixedMul(thing->radius, FINESINE(dir >> ANGLETOFINESHIFT));

	x /= mapobjectscale;
	y /= mapobjectscale;

	for (i = 0; i < weight; i++)
	{
		g_nudgeSearch.avoidAvgX[side] += x;
		g_nudgeSearch.avoidAvgY[side] += y;
		g_nudgeSearch.avoidObjs[side]++;
	}
}

/*--------------------------------------------------
	static boolean K_PlayerAttackSteer(mobj_t *thing, boolean friendly_fire, UINT8 side, UINT8 weight, boolean attackCond, boolean dodgeCond)

		Checks two conditions to determine if the object should be
		attacked or dodged.

	Input Arguments:-
		thing - Object to move towards/away from.
		friendly_fire - If the attack would be against a friendly player.
		side - Which side -- 0 for left, 1 for right
		weight - How important this object is.
		attackCond - If this is true, and dodgeCond isn't, then we go towards the object.
		dodgeCond - If this is true, and attackCond isn't, then we move away from the object.

	Return:-
		true if either condition is successful.
--------------------------------------------------*/
static boolean K_PlayerAttackSteer(mobj_t *thing, boolean friendly_fire, UINT8 side, UINT8 weight, boolean attackCond, boolean dodgeCond)
{
	if (friendly_fire == true && attackCond == true && dodgeCond == false)
	{
		// Dodge, don't attack.
		attackCond = false;
		dodgeCond = true;
	}

	if (attackCond == true && dodgeCond == false)
	{
		K_AddAttackObject(thing, side, weight);
		return true;
	}
	else if (dodgeCond == true && attackCond == false)
	{
		K_AddDodgeObject(thing, side, weight);
		return true;
	}

	return false;
}

/*--------------------------------------------------
	static BlockItReturn_t K_FindObjectsForNudging(mobj_t *thing)

		Blockmap search function.
		Finds objects around the bot to steer towards/away from.

	Input Arguments:-
		thing - Object passed in from iteration.

	Return:-
		BlockItReturn_t enum, see its definition for more information.
--------------------------------------------------*/
static BlockItReturn_t K_FindObjectsForNudging(mobj_t *thing)
{
	ZoneScoped;

	INT16 angledelta, anglediff;
	angle_t destangle, angle;
	UINT8 side = 0;

	if (!g_nudgeSearch.botmo || P_MobjWasRemoved(g_nudgeSearch.botmo) || !g_nudgeSearch.botmo->player)
	{
		return BMIT_ABORT;
	}

	if (thing->health <= 0)
	{
		return BMIT_CONTINUE;
	}

	if (g_nudgeSearch.botmo == thing)
	{
		return BMIT_CONTINUE;
	}

	const fixed_t xDelta = abs(g_nudgeSearch.botmo->x - thing->x);
	const fixed_t yDelta = abs(g_nudgeSearch.botmo->y - thing->y);
	const fixed_t fullDist = (FixedMul(xDelta, xDelta) + FixedMul(yDelta, yDelta)) - FixedMul(thing->radius, thing->radius);

	if (fullDist > g_nudgeSearch.distancetocheck)
	{
		return BMIT_CONTINUE;
	}

#if 0
	// this is very expensive to do, and probably not worth it.
	if (P_CheckSight(g_nudgeSearch.botmo, thing) == false)
	{
		return BMIT_CONTINUE;
	}
#endif

	destangle = R_PointToAngle2(g_nudgeSearch.botmo->x, g_nudgeSearch.botmo->y, thing->x, thing->y);
	angle = (g_nudgeSearch.angle - destangle);

	if (angle < ANGLE_180)
	{
		angledelta = AngleFixed(angle)>>FRACBITS;
	}
	else
	{
		angledelta = 360-(AngleFixed(angle)>>FRACBITS);
		side = 1;
	}

	anglediff = abs(angledelta);

	switch (thing->type)
	{
		case MT_BANANA:
		case MT_BANANA_SHIELD:
		case MT_EGGMANITEM_SHIELD:
		case MT_ORBINAUT:
		case MT_ORBINAUT_SHIELD:
		case MT_JAWZ:
		case MT_JAWZ_SHIELD:
		case MT_SSMINE:
		case MT_SSMINE_SHIELD:
		case MT_LANDMINE:
		case MT_DROPTARGET:
		case MT_DROPTARGET_SHIELD:
		case MT_BALLHOG:
		case MT_SPB:
		case MT_BUBBLESHIELDTRAP:
		case MT_DUELBOMB:
		case MT_GACHABOM:
		case MT_SPECIALSTAGEBOMB:
			K_AddDodgeObject(thing, side, 20);
			break;
		case MT_SHRINK_GUN:
			if (thing->target == g_nudgeSearch.botmo)
			{
				K_AddAttackObject(thing, side, 20);
			}
			else
			{
				K_AddDodgeObject(thing, side, 20);
			}
			break;
		case MT_RANDOMITEM:
			if (anglediff >= 45)
			{
				break;
			}

			if (P_CanPickupItem(g_nudgeSearch.botmo->player, PICKUP_ITEMBOX))
			{
				K_AddAttackObject(thing, side, ((thing->extravalue1 < RINGBOX_TIME) ? 10 : 20));
			}
			break;
		case MT_EGGMANITEM:
			if (anglediff >= 45)
			{
				break;
			}

			if (P_CanPickupItem(g_nudgeSearch.botmo->player, PICKUP_ITEMBOX)) // Can pick up an actual item
			{
				const UINT8 stealth = K_EggboxStealth(thing->x, thing->y);
				const UINT8 requiredstealth = (g_nudgeSearch.botmo->player->botvars.difficulty * g_nudgeSearch.botmo->player->botvars.difficulty);

				if (stealth >= requiredstealth)
				{
					K_AddAttackObject(thing, side, 20);
				}
				else
				{
					K_AddDodgeObject(thing, side, 20);
				}
			}
			break;
		case MT_FLOATINGITEM:
			if (anglediff >= 45)
			{
				break;
			}

			if (P_CanPickupItem(g_nudgeSearch.botmo->player, PICKUP_PAPERITEM))
			{
				K_AddAttackObject(thing, side, 20);
			}
			break;
		case MT_RING:
		case MT_FLINGRING:
			if (anglediff >= 45)
			{
				break;
			}

			if ((RINGTOTAL(g_nudgeSearch.botmo->player) < 20
				&& P_CanPickupItem(g_nudgeSearch.botmo->player, PICKUP_RINGORSPHERE))
				&& !thing->extravalue1
				&& (g_nudgeSearch.botmo->player->itemtype != KITEM_LIGHTNINGSHIELD))
			{
				K_AddAttackObject(thing, side, (RINGTOTAL(g_nudgeSearch.botmo->player) < 3) ? 5 : 1);
			}
			break;
		case MT_PLAYER:
			if (thing->player
				&& !thing->player->spectator
				&& !thing->player->hyudorotimer
				&& !g_nudgeSearch.botmo->player->hyudorotimer)
			{
				const boolean same_team = G_SameTeam(g_nudgeSearch.botmo->player, thing->player);

				// There REALLY ought to be a better way to handle this logic, right?!
				// Squishing
				if (K_PlayerAttackSteer(thing, same_team, side, 20,
					K_IsBigger(g_nudgeSearch.botmo, thing),
					K_IsBigger(thing, g_nudgeSearch.botmo)
				))
				{
					break;
				}
				// Invincibility
				else if (K_PlayerAttackSteer(thing, same_team, side, 20,
					g_nudgeSearch.botmo->player->invincibilitytimer,
					thing->player->invincibilitytimer
				))
				{
					break;
				}
				// Lightning Shield
				else if (K_PlayerAttackSteer(thing, same_team, side, 20,
					g_nudgeSearch.botmo->player->itemtype == KITEM_LIGHTNINGSHIELD,
					thing->player->itemtype == KITEM_LIGHTNINGSHIELD
				))
				{
					break;
				}
				// Bubble Shield
				else if (K_PlayerAttackSteer(thing, same_team, side, 20,
					g_nudgeSearch.botmo->player->itemtype == KITEM_BUBBLESHIELD,
					thing->player->itemtype == KITEM_BUBBLESHIELD
				))
				{
					break;
				}
				// Flame Shield
				else if (K_PlayerAttackSteer(thing, same_team, side, 20,
					g_nudgeSearch.botmo->player->itemtype == KITEM_FLAMESHIELD,
					thing->player->itemtype == KITEM_FLAMESHIELD
				))
				{
					break;
				}
				// Has held item shield
				else if (K_PlayerAttackSteer(thing, same_team, side, 20,
					(thing->player->itemflags & (IF_ITEMOUT|IF_EGGMANOUT)),
					(g_nudgeSearch.botmo->player->itemflags & (IF_ITEMOUT|IF_EGGMANOUT))
				))
				{
					break;
				}
				// Ring Sting
				else if (K_PlayerAttackSteer(thing, same_team, side, 20,
					thing->player->rings <= 0,
					g_nudgeSearch.botmo->player->rings <= 0
				))
				{
					break;
				}
				else
				{
					// After ALL of that, we can do standard bumping
					fixed_t ourweight = K_GetMobjWeight(g_nudgeSearch.botmo, thing);
					fixed_t theirweight = K_GetMobjWeight(thing, g_nudgeSearch.botmo);
					fixed_t weightdiff = 0;

					if (anglediff >= 90)
					{
						weightdiff = theirweight - ourweight;
					}
					else
					{
						weightdiff = ourweight - theirweight;
					}

					if (weightdiff > mapobjectscale && same_team == false)
					{
						K_AddAttackObject(thing, side, 20);
					}
					else
					{
						K_AddDodgeObject(thing, side, 20);
					}
				}
			}
			break;
		case MT_BOTHINT:
			if (anglediff >= 45)
			{
				break;
			}
			else
			{
				UINT8 weight = 20;

				if (thing->extravalue2 > 0)
				{
					weight = thing->extravalue2 * 5;
				}

				if (thing->extravalue1 == 0)
				{
					K_AddDodgeObject(thing, side, weight);
				}
				else
				{
					K_AddAttackObject(thing, side, weight);
				}
			}
			break;
		case MT_RINGSHOOTER:
			if (anglediff >= 45)
			{
				break;
			}
			else
			{
				K_AddAttackObject(thing, side, 50);
			}
			break;
		default:
			if (thing->flags & (MF_SOLID|MF_ENEMY|MF_BOSS|MF_PAIN|MF_MISSILE))
			{
				K_AddDodgeObject(thing, side, 20);
			}
			break;
	}

	return BMIT_CONTINUE;
}
