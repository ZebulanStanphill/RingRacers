// Frozen from upstream's P_CrossBSPNode (src/p_sight.c, maintenance-2.4) and its R_PointOnSide, before the sight check
// walked nodewalk[]: the walk over node_t, recursing on every crossed partition's starting side. It is the pre-change
// text, kept so the test compares the production P_CrossBSPNode with it; only the functions' names are changed.

static INT32 UpstreamPointOnSide(fixed_t x, fixed_t y, node_t *node)
{
	if (!node->dx)
		return x <= node->x ? node->dy > 0 : node->dy < 0;

	if (!node->dy)
		return y <= node->y ? node->dx < 0 : node->dx > 0;

	x -= node->x;
	y -= node->y;

	// Try to quickly decide by looking at sign bits.
	// also use a mask to avoid branch prediction
	INT32 mask = (node->dy ^ node->dx ^ x ^ y) >> 31;
	return (mask & ((node->dy ^ x) < 0)) |  // (left is negative)
		(~mask & (FixedMul(y, node->dx>>FRACBITS) >= FixedMul(node->dy>>FRACBITS, x)));
}

//
// P_CrossBSPNode
// Returns true
//  if strace crosses the given node successfully.
//
// killough 4/20/98: rewritten to remove tail recursion, clean up, and optimize
// cph - Made to use R_PointOnSide instead of P_DivlineSide, since the latter
//  could return 2 which was ambigous, and the former is
//  better optimised; also removes two casts :-)

static boolean UpstreamCrossBSPNode(INT32 bspnum, register los_t *los, register los_funcs_t *funcs)
{
	while (!(bspnum & NF_SUBSECTOR))
	{
		register node_t *bsp = nodes + bspnum;
		INT32 side = UpstreamPointOnSide(los->strace.x, los->strace.y, bsp);
		INT32 side2 = UpstreamPointOnSide(los->t2x, los->t2y, bsp);

		if (side == side2)
		{
			// doesn't touch the other side
			bspnum = bsp->children[side];
		}
		else
		{
			// the partition plane is crossed here
			if (!UpstreamCrossBSPNode(bsp->children[side], los, funcs))
			{
				return false;  // cross the starting side
			}
			else
			{
				bspnum = bsp->children[side ^ 1];  // cross the ending side
			}
		}
	}

	return P_CrossSubsector((bspnum == -1 ? 0 : bspnum & ~NF_SUBSECTOR), los, funcs);
}
