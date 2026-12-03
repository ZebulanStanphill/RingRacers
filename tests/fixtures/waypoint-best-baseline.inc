// Frozen from the code before the distance lower bound (K_GetBestWaypointForMobj in src/k_waypoint.cpp as it was at 7d2769f27,
// the sight line lists commit): it measures the distance and walks the hint's links for every waypoint before testing
// either branch. It is the pre-change text, kept so the test compares the production function with it; only the function's
// name is changed. The helpers it calls (K_GetWaypointIsEnabled, K_CompareOverlappingWaypoint, P_TraceWaypointTraversal)
// are the test's shared stand-ins.

waypoint_t *OriginalGetBestWaypointForMobj(mobj_t *const mobj, waypoint_t *const hint)
{
	waypoint_t *bestwaypoint = NULL;

	if ((mobj == NULL) || P_MobjWasRemoved(mobj))
	{
		CONS_Debug(DBG_GAMELOGIC, "NULL mobj in K_GetBestWaypointForMobj.\n");
	}
	else
	{
		fixed_t    closestdist    = INT32_MAX;
		fixed_t    checkdist      = INT32_MAX;
		fixed_t    bestfindist    = INT32_MAX;

		auto sort_waypoint = [&](waypoint_t *const checkwaypoint)
		{
			if (!K_GetWaypointIsEnabled(checkwaypoint))
			{
				return;
			}

			checkdist = P_AproxDistance(
				(mobj->x / FRACUNIT) - (checkwaypoint->mobj->x / FRACUNIT),
				(mobj->y / FRACUNIT) - (checkwaypoint->mobj->y / FRACUNIT));

			UINT8 zMultiplier = 4; // Heavily weight z distance, for the sake of overlapping paths

			if (hint != NULL)
			{
				boolean connectedToHint = (checkwaypoint == hint);

				if (connectedToHint == false && hint->numnextwaypoints > 0)
				{
					for (size_t i = 0U; i < hint->numnextwaypoints; i++)
					{
						if (hint->nextwaypoints[i] == checkwaypoint)
						{
							connectedToHint = true;
							break;
						}
					}
				}

				if (connectedToHint == false && hint->numprevwaypoints > 0)
				{
					for (size_t i = 0U; i < hint->numprevwaypoints; i++)
					{
						if (hint->prevwaypoints[i] == checkwaypoint)
						{
							connectedToHint = true;
							break;
						}
					}
				}

				// Do not consider z height for next/prev waypoints of current waypoint.
				// This helps the current waypoint not be behind you when you're taking a jump.
				if (connectedToHint == true)
				{
					zMultiplier = 0;
				}
			}

			if (zMultiplier > 0)
			{
				checkdist = P_AproxDistance(checkdist, ((mobj->z / FRACUNIT) - (checkwaypoint->mobj->z / FRACUNIT)) * zMultiplier);
			}

			fixed_t rad = (checkwaypoint->mobj->radius / FRACUNIT);

			// remember: huge radius
			if (closestdist <= rad && checkdist <= rad && finishline != NULL)
			{
				if (!P_TraceWaypointTraversal(mobj, checkwaypoint->mobj))
				{
					// Save sight checks when all of the other checks pass, so we only do it if we have to
					return;
				}

				// If the mobj is touching multiple waypoints at once,
				// then solve ties by taking the one closest to the finish line.
				// Prevents position from flickering wildly when taking turns.

				// For the first couple overlapping, check the previous best too.
				if (bestfindist == INT32_MAX)
					K_CompareOverlappingWaypoint(bestwaypoint, &bestwaypoint, &bestfindist);

				K_CompareOverlappingWaypoint(checkwaypoint, &bestwaypoint, &bestfindist);
			}
			else if (checkdist < closestdist && bestfindist == INT32_MAX)
			{
				if (!P_TraceWaypointTraversal(mobj, checkwaypoint->mobj))
				{
					// Save sight checks when all of the other checks pass, so we only do it if we have to
					return;
				}

				bestwaypoint = checkwaypoint;
				closestdist = checkdist;
			}
		};

		if (hint != NULL)
		{
			// The hint is a waypoint that is already known to be close to the player. It is used to exclude
			// most of the other waypoints by distance so fewer expensive sight checks are performed.
			sort_waypoint(hint);
		}

		for (size_t i = 0U; i < numwaypoints; i++)
		{
			sort_waypoint(&waypointheap[i]);
		}
	}

	return bestwaypoint;
}
