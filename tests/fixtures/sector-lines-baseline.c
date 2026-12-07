// Frozen copy of the loop over a sector's lines that upstream's P_MobjFloorZ and P_MobjCeilingZ each have in their
// "perfect" case, as one function: the lowest or highest HighestOnLine of the lines that cross the object's box, from each
// line's live bounds. P_LineBox, P_BoxOnLineSide, and HighestOnLine are the test's own.

static fixed_t ReferenceSectorSlopeLineHeight(const mobj_t *mobj, const sector_t *boundsec, fixed_t x, fixed_t y, const pslope_t *slope, boolean lowest)
{
	size_t i;
	line_t *ld;
	fixed_t bbox[4];
	fixed_t finalheight;

	if (lowest)
		finalheight = INT32_MAX;
	else
		finalheight = INT32_MIN;

	bbox[BOXLEFT] = x-mobj->radius;
	bbox[BOXRIGHT] = x+mobj->radius;
	bbox[BOXTOP] = y+mobj->radius;
	bbox[BOXBOTTOM] = y-mobj->radius;
	for (i = 0; i < boundsec->linecount; i++) {
		ld = boundsec->lines[i];
		const fixed_t *linebox = P_LineBox(ld);

		if (bbox[BOXRIGHT] <= linebox[BOXLEFT] || bbox[BOXLEFT] >= linebox[BOXRIGHT]
		|| bbox[BOXTOP] <= linebox[BOXBOTTOM] || bbox[BOXBOTTOM] >= linebox[BOXTOP])
			continue;

		if (P_BoxOnLineSide(bbox, ld) != -1)
			continue;

		if (lowest)
			finalheight = min(finalheight, HighestOnLine(mobj->radius, x, y, ld, slope, true));
		else
			finalheight = max(finalheight, HighestOnLine(mobj->radius, x, y, ld, slope, false));
	}

	return finalheight;
}
