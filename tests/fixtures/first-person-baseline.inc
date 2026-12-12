// maintenance-2.4 e3daa1bbe. P_PlayerAfterThink's steering block and P_RunChaseCameras.
static void VanillaAfterThink(player_t *player)
{
	if (K_PlayerUsesBotMovement(player))
	{
		K_UpdateBotGameplayVars(player);
	}
}

static void VanillaCameras(void)
{
	UINT8 i;

	for (i = 0; i <= r_splitscreen; i++)
	{
		if (camera[i].chase)
		{
			player_t *p = &players[displayplayers[i]];
			camera_t *cam = &camera[i];

			if (p->mo && p->cmd.throwdir != 0)
			{
				if (p->speed < 6 * p->mo->scale && abs(cam->dpad_y_held) < 2*TICRATE)
					cam->dpad_y_held += intsign(p->cmd.throwdir);
			}
			else
				cam->dpad_y_held = 0;

			P_MoveChaseCamera(p, cam, false);
		}
	}

	K_EndCameraGC();
}
