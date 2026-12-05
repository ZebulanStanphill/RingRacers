// Frozen from upstream's AngleFixed in src/tables.c (maintenance-2.4, before the table): the loop that halves a weight
// from 180 degrees for every bit position. It is the pre-change text, kept so the test compares the production
// AngleFixed with it; only the function's name is changed.

fixed_t OriginalAngleFixed(angle_t af)
{
	angle_t wa = ANGLE_180;
	fixed_t wf = 180*FRACUNIT;
	fixed_t rf = 0*FRACUNIT;

	while (af)
	{
		while (af < wa)
		{
			wa /= 2;
			wf /= 2;
		}
		rf += wf;
		af -= wa;
	}

	return rf;
}
