// Frozen sprite dispatch from src/hardware/hw_main.c at 778d9c3ac: HWR_DrawVisSprite as upstream had it, which read
// spr->mobj->skin (a cold cache line of the object) and, for a non-player, spr->mobj->sprite before the models-off
// test, with the name changed so the harness can run it next to the production function.
static void OldDrawVisSprite(gl_vissprite_t *spr)
{
	if (spr->bbox)
		HWR_DrawBoundingBox(spr);
	else
#ifdef HWPRECIP
	if (spr->precip)
		HWR_DrawPrecipitationSprite(spr);
	else
#endif
	{

		if (spr->mobj && spr->mobj->skin && spr->mobj->sprite == SPR_PLAY)
		{
			if (!cv_glmodels.value || md2_playermodels[((skin_t*)(spr->mobj->skin))->skinnum].notfound || md2_playermodels[((skin_t*)(spr->mobj->skin))->skinnum].scale < 0.0f)
				HWR_DrawSprite(spr);
			else
			{
				if (!HWR_DrawModel(spr))
					HWR_DrawSprite(spr);
			}
		}
		else
		{
			if (!cv_glmodels.value || md2_models[spr->mobj->sprite].notfound || md2_models[spr->mobj->sprite].scale < 0.0f)
				HWR_DrawSprite(spr);
			else
			{
				if (!HWR_DrawModel(spr))
					HWR_DrawSprite(spr);
			}
		}
	}
}
// END
