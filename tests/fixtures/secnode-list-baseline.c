void P_RestoreTMStruct(tm_t tmrestore)
{
	// Reference count management
	// These are effectively a no-op if mobj remains the same
	P_SetTarget(&g_tm.thing, tmrestore.thing);
	P_SetTarget(&g_tm.floorthing, tmrestore.floorthing);
	P_SetTarget(&g_tm.hitthing, tmrestore.hitthing);

	// Restore state
	g_tm = tmrestore;

	// Validation
	if (g_tm.thing && P_MobjWasRemoved(g_tm.thing) == true)
	{
		P_SetTarget(&g_tm.thing, NULL);
	}

	if (g_tm.floorthing && P_MobjWasRemoved(g_tm.floorthing) == true)
	{
		P_SetTarget(&g_tm.floorthing, NULL);
	}

	if (g_tm.hitthing && P_MobjWasRemoved(g_tm.hitthing) == true)
	{
		P_SetTarget(&g_tm.hitthing, NULL);
	}
}


#line 5096 "src/p_map.c"
static inline BlockItReturn_t PIT_GetSectors(line_t *ld)
{
	const fixed_t *linebox = P_LineBox(ld); // [ZE]
	if (g_tm.bbox[BOXRIGHT] <= linebox[BOXLEFT] ||
		g_tm.bbox[BOXLEFT] >= linebox[BOXRIGHT] ||
		g_tm.bbox[BOXTOP] <= linebox[BOXBOTTOM] ||
		g_tm.bbox[BOXBOTTOM] >= linebox[BOXTOP])
	return BMIT_CONTINUE;

	if (P_BoxOnLineSide(g_tm.bbox, ld) != -1)
		return BMIT_CONTINUE;

	if (ld->polyobj) // line belongs to a polyobject, don't add it
		return BMIT_CONTINUE;

	// This line crosses through the object.

	// Collect the sector(s) from the line and add to the
	// sector_list you're examining. If the Thing ends up being
	// allowed to move to this position, then the sector_list
	// will be attached to the Thing's mobj_t at touching_sectorlist.

	sector_list = P_AddSecnode(ld->frontsector,g_tm.thing,sector_list);

	// Don't assume all lines are 2-sided, since some Things
	// like MT_TFOG are allowed regardless of whether their radius takes
	// them beyond an impassable linedef.

	// Use sidedefs instead of 2s flag to determine two-sidedness.
	if (ld->backsector)
		sector_list = P_AddSecnode(ld->backsector, g_tm.thing, sector_list);

	return BMIT_CONTINUE;
}

#line 5132 "src/p_map.c"
static inline BlockItReturn_t PIT_GetPrecipSectors(line_t *ld)
{
	const fixed_t *linebox = P_LineBox(ld); // [ZE]
	if (g_tm.precipbbox[BOXRIGHT] <= linebox[BOXLEFT] ||
		g_tm.precipbbox[BOXLEFT] >= linebox[BOXRIGHT] ||
		g_tm.precipbbox[BOXTOP] <= linebox[BOXBOTTOM] ||
		g_tm.precipbbox[BOXBOTTOM] >= linebox[BOXTOP])
	return BMIT_CONTINUE;

	if (P_BoxOnLineSide(g_tm.precipbbox, ld) != -1)
		return BMIT_CONTINUE;

	if (ld->polyobj) // line belongs to a polyobject, don't add it
		return BMIT_CONTINUE;

	// This line crosses through the object.

	// Collect the sector(s) from the line and add to the
	// sector_list you're examining. If the Thing ends up being
	// allowed to move to this position, then the sector_list
	// will be attached to the Thing's mobj_t at touching_sectorlist.

	precipsector_list = P_AddPrecipSecnode(ld->frontsector, g_tm.precipthing, precipsector_list);

	// Don't assume all lines are 2-sided, since some Things
	// like MT_TFOG are allowed regardless of whether their radius takes
	// them beyond an impassable linedef.

	// Use sidedefs instead of 2s flag to determine two-sidedness.
	if (ld->backsector)
		precipsector_list = P_AddPrecipSecnode(ld->backsector, g_tm.precipthing, precipsector_list);

	return BMIT_CONTINUE;
}

#line 5170 "src/p_map.c"
void P_CreateSecNodeList(mobj_t *thing, fixed_t x, fixed_t y)
{
	INT32 xl, xh, yl, yh, bx, by;
	msecnode_t *node = sector_list;
	blocklinesbatch_t linebatch; // [ZE]: The line walk's state.
	tm_t ptm = g_tm; /* cph - see comment at func end */

	// First, clear out the existing m_thing fields. As each node is
	// added or verified as needed, m_thing will be set properly. When
	// finished, delete all nodes where m_thing is still NULL. These
	// represent the sectors the Thing has vacated.

	while (node)
	{
		node->m_thing = NULL;
		node = node->m_sectorlist_next;
	}

	P_SetTarget(&g_tm.thing, thing);
	g_tm.flags = thing->flags;

	g_tm.x = x;
	g_tm.y = y;

	g_tm.bbox[BOXTOP] = y + g_tm.thing->radius;
	g_tm.bbox[BOXBOTTOM] = y - g_tm.thing->radius;
	g_tm.bbox[BOXRIGHT] = x + g_tm.thing->radius;
	g_tm.bbox[BOXLEFT] = x - g_tm.thing->radius;

	validcount++; // used to make sure we only process a line once

	xl = (unsigned)(g_tm.bbox[BOXLEFT] - bmaporgx)>>MAPBLOCKSHIFT;
	xh = (unsigned)(g_tm.bbox[BOXRIGHT] - bmaporgx)>>MAPBLOCKSHIFT;
	yl = (unsigned)(g_tm.bbox[BOXBOTTOM] - bmaporgy)>>MAPBLOCKSHIFT;
	yh = (unsigned)(g_tm.bbox[BOXTOP] - bmaporgy)>>MAPBLOCKSHIFT;

	BMBOUNDFIX(xl, xh, yl, yh);

	P_BlockLinesBatchStart(&linebatch, g_tm.bbox, NULL); // [ZE]: Skip side-effect-free box rejections.

	for (bx = xl; bx <= xh; bx++)
		for (by = yl; by <= yh; by++)
			P_BlockLinesBatchCell(&linebatch, bx, by, PIT_GetSectors); // [ZE]: was P_BlockLinesIterator(bx, by, PIT_GetSectors)

	// Add the sector of the (x, y) point to sector_list.
	sector_list = P_AddSecnode(thing->subsector->sector, thing, sector_list);

	// Now delete any nodes that won't be used. These are the ones where
	// m_thing is still NULL.
	node = sector_list;
	while (node)
	{
		if (!node->m_thing)
		{
			if (node == sector_list)
				sector_list = node->m_sectorlist_next;
			node = P_DelSecnode(node);
		}
		else
			node = node->m_sectorlist_next;
	}

	/* cph -
	* This is the strife we get into for using global variables. g_tm.thing
	*  is being used by several different functions calling
	*  P_BlockThingIterator, including functions that can be called *from*
	*  P_BlockThingIterator. Using a global g_tm.thing is not reentrant.
	* OTOH for Boom/MBF demos we have to preserve the buggy behavior.
	*  Fun. We restore its previous value unless we're in a Boom/MBF demo.
	*/
	P_RestoreTMStruct(ptm);
}

#line 5244 "src/p_map.c"
void P_CreatePrecipSecNodeList(precipmobj_t *thing,fixed_t x,fixed_t y)
{
	INT32 xl, xh, yl, yh, bx, by;
	mprecipsecnode_t *node = precipsector_list;
	blocklinesbatch_t linebatch; // [ZE]: The line walk's state.
	tm_t ptm = g_tm; /* cph - see comment at func end */

	// First, clear out the existing m_thing fields. As each node is
	// added or verified as needed, m_thing will be set properly. When
	// finished, delete all nodes where m_thing is still NULL. These
	// represent the sectors the Thing has vacated.

	while (node)
	{
		node->m_thing = NULL;
		node = node->m_sectorlist_next;
	}

	g_tm.precipthing = thing;

	g_tm.precipbbox[BOXTOP] = y + 2*FRACUNIT;
	g_tm.precipbbox[BOXBOTTOM] = y - 2*FRACUNIT;
	g_tm.precipbbox[BOXRIGHT] = x + 2*FRACUNIT;
	g_tm.precipbbox[BOXLEFT] = x - 2*FRACUNIT;

	validcount++; // used to make sure we only process a line once

	xl = (unsigned)(g_tm.precipbbox[BOXLEFT] - bmaporgx)>>MAPBLOCKSHIFT;
	xh = (unsigned)(g_tm.precipbbox[BOXRIGHT] - bmaporgx)>>MAPBLOCKSHIFT;
	yl = (unsigned)(g_tm.precipbbox[BOXBOTTOM] - bmaporgy)>>MAPBLOCKSHIFT;
	yh = (unsigned)(g_tm.precipbbox[BOXTOP] - bmaporgy)>>MAPBLOCKSHIFT;

	BMBOUNDFIX(xl, xh, yl, yh);

	P_BlockLinesBatchStart(&linebatch, g_tm.precipbbox, NULL); // [ZE]: Skip side-effect-free box rejections.

	for (bx = xl; bx <= xh; bx++)
		for (by = yl; by <= yh; by++)
			P_BlockLinesBatchCell(&linebatch, bx, by, PIT_GetPrecipSectors); // [ZE]: was P_BlockLinesIterator(bx, by, PIT_GetPrecipSectors)

	// Add the sector of the (x, y) point to sector_list.
	precipsector_list = P_AddPrecipSecnode(thing->subsector->sector, thing, precipsector_list);

	// Now delete any nodes that won't be used. These are the ones where
	// m_thing is still NULL.
	node = precipsector_list;
	while (node)
	{
		if (!node->m_thing)
		{
			if (node == precipsector_list)
				precipsector_list = node->m_sectorlist_next;
			node = P_DelPrecipSecnode(node);
		}
		else
			node = node->m_sectorlist_next;
	}

	/* cph -
	* This is the strife we get into for using global variables. g_tm.thing
	*  is being used by several different functions calling
	*  P_BlockThingIterator, including functions that can be called *from*
	*  P_BlockThingIterator. Using a global g_tm.thing is not reentrant.
	* OTOH for Boom/MBF demos we have to preserve the buggy behavior.
	*  Fun. We restore its previous value unless we're in a Boom/MBF demo.
	*/
	P_RestoreTMStruct(ptm);
}
