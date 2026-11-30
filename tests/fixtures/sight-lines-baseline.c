// Frozen from the code before the sight line lists (P_CrossSubsector in src/p_sight.c as it was at 7defa243c): the walk over
// seg_t that reads each seg's glseg and linedef. It is the pre-change text, kept so the test compares the production
// P_CrossSubsector with it; only the function's name is changed. The helpers it uses (P_CrossSubsecPolyObj,
// P_DivlineCrossed, P_LineBox) are unchanged production code.

//
// P_CrossSubsector
//
// Returns true if strace crosses the given subsector successfully.
//
static boolean OriginalCrossSubsector(size_t num, register los_t *los, register los_funcs_t *funcs)
{
	seg_t *seg;
	INT32 count;

	if (num >= numsubsectors)
	{
		CONS_Debug(DBG_RENDER, "P_CrossSubsector: ss %s with numss = %s\n", sizeu1(num), sizeu2(numsubsectors));
		return true;
	}

	// haleyjd 02/23/06: this assignment should be after the above check
	seg = segs + subsectors[num].firstline;

	// haleyjd 02/23/06: check polyobject lines
	if (funcs->validatePolyobj != NULL)
	{
		polyobj_t *po;

		if ((po = subsectors[num].polyList))
		{
			while (po)
			{
				if (po->validcount != validcount)
				{
					po->validcount = validcount;
					if (!P_CrossSubsecPolyObj(po, los, funcs))
						return false;
				}
				po = (polyobj_t *)(po->link.next);
			}
		}
	}

	for (count = subsectors[num].numlines; --count >= 0; seg++)  // check lines
	{
		line_t *line = seg->linedef;
		const vertex_t *v1, *v2;
		divline_t divl;

		if (seg->glseg)
			continue;

		// [ZE]: Already checked the other side?
		if (linechecks[line - lines].validcount == validcount)
			continue;

		// [ZE]: Record the subsector line visit in the shared table so later sight checks can skip duplicates.
		linechecks[line - lines].validcount = validcount;

		// OPTIMIZE: killough 4/20/98: Added quick bounding-box rejection test
		const fixed_t *linebox = P_LineBox(line); // [ZE]
		if (linebox[BOXLEFT  ] > los->bbox[BOXRIGHT ] ||
			linebox[BOXRIGHT ] < los->bbox[BOXLEFT  ] ||
			linebox[BOXBOTTOM] > los->bbox[BOXTOP   ] ||
			linebox[BOXTOP]    < los->bbox[BOXBOTTOM])
			continue;

		v1 = line->v1;
		v2 = line->v2;

		// line isn't crossed?
		if (P_DivlineCrossed(v1->x, v1->y, v2->x, v2->y, &los->strace))
			continue;

		divl.dx = v2->x - (divl.x = v1->x);
		divl.dy = v2->y - (divl.y = v1->y);

		// line isn't crossed?
		if (P_DivlineCrossed(los->strace.x, los->strace.y, los->t2x, los->t2y, &divl))
			continue;

		if (funcs->validate(seg, &divl, los) == false)
		{
			return false;
		}
	}

	// passed the subsector ok
	return true;
}
