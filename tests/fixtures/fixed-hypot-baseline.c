// Frozen from the code before the multiplier table (FixedHypot in src/m_fixed.c as it was at 0c5f47544): both of its
// divisions are FixedDiv. It is the pre-change text, kept so the test compares the production FixedHypot with it; only the
// function's name is changed.

fixed_t OriginalFixedHypot(fixed_t x, fixed_t y)
{
	// Moved the code from R_PointToDist2 to here,
	// since R_PointToDist2 did the same thing,
	// except less prone to overflowing.

	angle_t angle;
	fixed_t dist;

	x = abs(x);
	y = abs(y);

	if (y > x)
	{
		fixed_t temp;

		temp = x;
		x = y;
		y = temp;
	}

	if (!y)
		return x;

	angle = (tantoangle[FixedDiv(y, x)>>DBITS] + ANGLE_90) >> ANGLETOFINESHIFT;

	// use as cosine
	dist = FixedDiv(x, FINESINE(angle));

	return dist;
}
