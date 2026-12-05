// Frozen from the code before the texture animation step (the "ANIMATE TEXTURES" loop in P_UpdateSpecials, src/p_spec.c, as it
// was at 5dba1e921): two hardware divisions per frame of every animation. It is the pre-change text, kept so the test
// compares the production P_AnimateTextures with it; the loop is only moved into a function of its own.

static void OriginalAnimateTextures(void)
{
	anim_t *anim;
	INT32 i;
	INT32 pic;

	// ANIMATE TEXTURES
	for (anim = anims; anim < lastanim; anim++)
	{
		for (i = 0; i < anim->numpics; i++)
		{
			pic = anim->basepic + ((leveltime/anim->speed + i) % anim->numpics);
			if (anim->istexture)
				texturetranslation[anim->basepic+i] = pic;
		}
	}
}
