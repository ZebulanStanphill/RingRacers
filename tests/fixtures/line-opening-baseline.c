// Frozen from upstream's P_LineOpening in src/p_maputl.c (master at 778d9c3ac, before the lazy closest point): it computes the
// closest point on the line to g_tm with P_ClosestPointOnLine for every two-sided line, whether or not a slope or a solid
// midtexture reads it. It is the pre-change text, kept so the test compares the production P_LineOpening with it; only the
// function's name and trailing whitespace on blank lines are changed. P_FoFOpening, P_MidtextureIsSolid, and the slope helpers it calls are the test's stand-ins
// or unchanged production code.

void OriginalLineOpening(line_t *linedef, mobj_t *mobj, opening_t *open)
{
	enum { FRONT, BACK };

	sector_t *front, *back;
	fixed_t thingtop = 0;
	vertex_t cross;

	/* these init to shut compiler up */
	fixed_t topedge[2] = {0};
	fixed_t botedge[2] = {0};

	int hi = 0;
	int lo = 0;

	// set these defaults so that polyobjects don't interfere with collision above or below them
	open->ceiling = open->highceiling = INT32_MAX;
	open->floor = open->lowfloor = INT32_MIN;
	open->range = 0;
	open->ceilingslope = open->floorslope = NULL;
	open->ceilingrover = open->floorrover = NULL;
	open->ceilingpic = open->floorpic = -1;
	open->ceilingstep = open->floorstep = 0;
	open->ceilingdrop = open->floordrop = 0;

	if (linedef->sidenum[1] == 0xffff)
	{
		// single sided line
		return;
	}

	P_ClosestPointOnLine(g_tm.x, g_tm.y, linedef, &cross);

	// Treat polyobjects kind of like 3D Floors
	if (linedef->polyobj && (linedef->polyobj->flags & POF_TESTHEIGHT))
	{
		front = linedef->frontsector;
		back = linedef->frontsector;
	}
	else
	{
		front = linedef->frontsector;
		back = linedef->backsector;
	}

	I_Assert(front != NULL);
	I_Assert(back != NULL);

	if (mobj)
	{
		thingtop = mobj->z + mobj->height;
	}

	if (!linedef->polyobj)
	{
		// Set open and high/low values here
		fixed_t          height[2];
		const sector_t * sector[2] = { front, back };

		height[FRONT] = P_GetCeilingZ(mobj, front, g_tm.x, g_tm.y, linedef);
		height[BACK]  = P_GetCeilingZ(mobj, back,  g_tm.x, g_tm.y, linedef);

		if (height[FRONT] == height[BACK] && (front->c_slope || back->c_slope))
		{
			fixed_t savedradius = mobj->radius; // forgive me. Perhaps it would be better to refactor these functions to take a radius of fixed_t instead? thats all they grab from the mobj
			mobj->radius = 1; // I need the same calculation, but at the center of the mobj
			hi = ( P_GetCeilingZ(mobj, front, g_tm.x, g_tm.y, linedef) < P_GetCeilingZ(mobj, back,  g_tm.x, g_tm.y, linedef) );
			hi = !hi; // actually lets do a funny and flip these
			mobj->radius = savedradius;
		}
		else
			hi = ( height[FRONT] < height[BACK] );

		lo = ! hi;

		open->ceiling			= height[lo];
		open->highceiling		= height[hi];
		open->ceilingslope		= sector[lo]->c_slope;
		open->ceilingpic		= sector[lo]->ceilingpic;

		if (mobj)
		{
			topedge[FRONT] = P_GetSectorCeilingZAt(front, cross.x, cross.y);
			topedge[BACK]  = P_GetSectorCeilingZAt(back,  cross.x, cross.y);

			open->ceilingstep = ( thingtop    - topedge[lo] );
			open->ceilingdrop = ( topedge[hi] - topedge[lo] );
		}

		height[FRONT] = P_GetFloorZ(mobj, front, g_tm.x, g_tm.y, linedef);
		height[BACK]  = P_GetFloorZ(mobj, back,  g_tm.x, g_tm.y, linedef);

		if (height[FRONT] == height[BACK] && (front->f_slope || back->f_slope))
		{
			fixed_t savedradius = mobj->radius; // forgive me. Perhaps it would be better to refactor these functions to take a radius of fixed_t instead? thats all they grab from the mobj
			mobj->radius = 1; // I need the same calculation, but at the center of the mobj
			hi = ( P_GetFloorZ(mobj, front, g_tm.x, g_tm.y, linedef) < P_GetFloorZ(mobj, back,  g_tm.x, g_tm.y, linedef) );
			hi = !hi; // actually lets do a funny and flip these
			mobj->radius = savedradius;
		}
		else
			hi = ( height[FRONT] < height[BACK] );

		lo = ! hi;

		open->floor				= height[hi];
		open->lowfloor			= height[lo];
		open->floorslope		= sector[hi]->f_slope;
		open->floorpic			= sector[hi]->floorpic;

		if (mobj)
		{
			botedge[FRONT] = P_GetSectorFloorZAt(front, cross.x, cross.y);
			botedge[BACK]  = P_GetSectorFloorZAt(back,  cross.x, cross.y);

			open->floorstep = ( botedge[hi] - mobj->z );
			open->floordrop = ( botedge[hi] - botedge[lo] );
		}
	}

	if (mobj)
	{
		// Check for collision with front side's midtexture if Effect 4 is set
		if (P_MidtextureIsSolid(linedef, mobj) == true)
		{
			fixed_t textop, texbottom;
			fixed_t texmid, delta1, delta2;

			// Should we override typical behavior and extend teh midtexture to the ceiling, to include FoFs?
			// const boolean inifiniteheight = linedef->flags & ML_INFINITEMIDTEXTUREHEIGHT;


			if (P_GetMidtextureTopBottom(linedef, cross.x, cross.y, &textop, &texbottom))
			{
				texmid = texbottom+(textop-texbottom)/2;

				delta1 = abs(mobj->z - texmid);
				delta2 = abs(thingtop - texmid);

				if (delta1 > delta2)
				{
					// Below
					if (open->ceiling > texbottom)
					{
						topedge[lo] -= ( open->ceiling - texbottom );

						open->ceiling = texbottom;
						open->ceilingstep = ( thingtop    - topedge[lo] );
						open->ceilingdrop = ( topedge[hi] - topedge[lo] );
					}
				}
				else
				{
					// Above
					if (open->floor < textop)
					{
						botedge[hi] += ( textop - open->floor );

						open->floor = textop;
						open->floorstep = ( botedge[hi] - mobj->z );
						open->floordrop = ( botedge[hi] - botedge[lo] );
					}
				}
			}
		}

		if (linedef->polyobj)
		{
			// Treat polyobj's backsector like a 3D Floor
			if (linedef->polyobj->flags & POF_TESTHEIGHT)
			{
				const sector_t *polysec = linedef->backsector;
				fixed_t polytop, polybottom, polymid;
				fixed_t delta1, delta2;

				if (linedef->polyobj->flags & POF_CLIPPLANES)
				{
					polytop = polysec->ceilingheight;
					polybottom = polysec->floorheight;
				}
				else
				{
					polytop = INT32_MAX;
					polybottom = INT32_MIN;
				}

				switch (open->fofType)
				{
					case LO_FOF_FLOORS:
					{
						if (mobj->z >= polytop)
						{
							if (polytop > open->floor)
							{
								open->floor = polytop;
							}
							else if (polytop > open->lowfloor)
							{
								open->lowfloor = polytop;
							}
						}
						break;
					}
					case LO_FOF_CEILINGS:
					{
						if (thingtop <= polybottom)
						{
							if (polybottom < open->ceiling)
							{
								open->ceiling = polybottom;
							}
							else if (polybottom < open->highceiling)
							{
								open->highceiling = polybottom;
							}
						}
						break;
					}
					default:
					{
						polymid = polybottom + (polytop - polybottom) / 2;
						delta1 = abs(mobj->z - polymid);
						delta2 = abs(thingtop - polymid);

						if (delta1 > delta2)
						{
							if (polybottom < open->ceiling)
							{
								open->ceiling = polybottom;
							}
							else if (polybottom < open->highceiling)
							{
								open->highceiling = polybottom;
							}
						}
						else
						{
							if (polytop > open->floor)
							{
								open->floor = polytop;
							}
							else if (polytop > open->lowfloor)
							{
								open->lowfloor = polytop;
							}
						}
						break;
					}
				}
			}
			// otherwise don't do anything special, pretend there's nothing else there
		}
		else
		{
			// Check for fake floors in the sector.
			if (front->ffloors || back->ffloors)
			{
				boolean anyfrontfofs, anybackfofs;
				fofopening_t fofopen[2] = {
					{ INT32_MAX, INT32_MIN, NULL, NULL },
					{ INT32_MAX, INT32_MIN, NULL, NULL },
				};

				anyfrontfofs = P_FoFOpening(front, linedef, mobj, open, &fofopen[FRONT]);
				anybackfofs = P_FoFOpening(back, linedef, mobj, open, &fofopen[BACK]);

				if (anyfrontfofs || anybackfofs) // if all front and back fofs are irrelevant then skip
				{
					if (fofopen[FRONT].ceiling == fofopen[BACK].ceiling && ((fofopen[FRONT].ceilingrover && *fofopen[FRONT].ceilingrover->b_slope) || (fofopen[BACK].ceilingrover && *fofopen[BACK].ceilingrover->b_slope)))
					{
						fixed_t savedradius = mobj->radius; // forgive me. Perhaps it would be better to refactor these functions to take a radius of fixed_t instead? thats all they grabn from the mobj
						mobj->radius = 1; // I need the same calculation, but at the center of the mobj
						fofopening_t temp[2] = {
							{ INT32_MAX, INT32_MIN, NULL, NULL },
							{ INT32_MAX, INT32_MIN, NULL, NULL }
						};
						P_FoFOpening(front, linedef, mobj, open, &temp[FRONT]);
						P_FoFOpening(back, linedef, mobj, open, &temp[BACK]);
						hi = ( temp[FRONT].ceiling < temp[BACK].ceiling );
						mobj->radius = savedradius;
					}
					else
						hi = ( fofopen[FRONT].ceiling < fofopen[BACK].ceiling );

					lo = ! hi;

					if (fofopen[lo].ceiling <= open->ceiling)
					{
						topedge[lo] = P_GetFFloorBottomZAt(fofopen[lo].ceilingrover, cross.x, cross.y);

						if (fofopen[hi].ceiling < open->ceiling)
						{
							topedge[hi] = P_GetFFloorBottomZAt(fofopen[hi].ceilingrover, cross.x, cross.y);
						}

						open->ceiling			= fofopen[lo].ceiling;
						open->ceilingrover		= fofopen[lo].ceilingrover;
						open->ceilingslope		= *fofopen[lo].ceilingrover->b_slope;
						open->ceilingpic		= *fofopen[lo].ceilingrover->bottompic;
						open->ceilingstep		= ( thingtop    - topedge[lo] );
						open->ceilingdrop		= ( topedge[hi] - topedge[lo] );

						if (fofopen[hi].ceiling < open->highceiling)
						{
							open->highceiling = fofopen[hi].ceiling;
						}
					}
					else if (fofopen[lo].ceiling < open->highceiling)
					{
						open->highceiling = fofopen[lo].ceiling;
					}

					if (fofopen[FRONT].floor == fofopen[BACK].floor && ((fofopen[FRONT].floorrover && *fofopen[FRONT].floorrover->t_slope) || (fofopen[BACK].floorrover && *fofopen[BACK].floorrover->t_slope)))
					{
						fixed_t savedradius = mobj->radius; // forgive me. Perhaps it would be better to refactor these functions to take a radius of fixed_t instead? thats all they grabn from the mobj
						mobj->radius = 1; // I need the same calculation, but at the center of the mobj
						fofopening_t temp[2] = {
							{ INT32_MAX, INT32_MIN, NULL, NULL },
							{ INT32_MAX, INT32_MIN, NULL, NULL }
						};
						P_FoFOpening(front, linedef, mobj, open, &temp[FRONT]);
						P_FoFOpening(back, linedef, mobj, open, &temp[BACK]);
						hi = ( temp[FRONT].ceiling < temp[BACK].ceiling );
						mobj->radius = savedradius;
					}
					else
						hi = ( fofopen[FRONT].floor < fofopen[BACK].floor );

					lo = ! hi;

					if (fofopen[hi].floor >= open->floor)
					{
						botedge[hi] = P_GetFFloorTopZAt(fofopen[hi].floorrover, cross.x, cross.y);

						if (fofopen[lo].floor > open->floor)
						{
							botedge[lo] = P_GetFFloorTopZAt(fofopen[lo].floorrover, cross.x, cross.y);
						}

						open->floor				= fofopen[hi].floor;
						open->floorrover		= fofopen[hi].floorrover;
						open->floorslope		= *fofopen[hi].floorrover->t_slope;
						open->floorpic			= *fofopen[hi].floorrover->toppic;
						open->floorstep			= ( botedge[hi] - mobj->z );
						open->floordrop			= ( botedge[hi] - botedge[lo] );

						if (fofopen[lo].floor > open->lowfloor)
						{
							open->lowfloor = fofopen[lo].floor;
						}
					}
					else if (fofopen[hi].floor > open->lowfloor)
					{
						open->lowfloor = fofopen[hi].floor;
					}
				}
			}
		}
	}

	open->range = (open->ceiling - open->floor);
}
