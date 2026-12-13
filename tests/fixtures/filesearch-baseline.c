/* Frozen from 5ce5848fc, src/filesrch.c. */
static const char *filesearch_exclude[] = {
	"media",
	"logs",
	"luafiles",
	NULL
};

filestatus_t filesearch(char *filename, const char *startpath,
	const char *priorityfolder, const UINT8 *wantedmd5sum,
	boolean completepath, int maxsearchdepth)
{
	filestatus_t retval = FS_NOTFOUND;
	DIR **dirhandle;
	struct dirent *dent;
	struct stat fsstat = {0};
	int found = 0;
	char *searchname;
	int depthleft = maxsearchdepth;
	char searchpath[1024];
	size_t *searchpathindex;

	dirhandle = (DIR**) malloc(maxsearchdepth * sizeof (DIR*));
	searchpathindex = (size_t *) malloc(maxsearchdepth * sizeof (size_t));

	strcpy(searchpath,startpath);
	searchpathindex[--depthleft] = strlen(searchpath) + 1;

	dirhandle[depthleft] = opendir(searchpath);

	if (dirhandle[depthleft] == NULL)
	{
		free(dirhandle);
		free(searchpathindex);
		return FS_NOTFOUND;
	}

	searchname = strdup(filename);

	if (searchpath[searchpathindex[depthleft]-2] != PATHSEP[0])
	{
		searchpath[searchpathindex[depthleft]-1] = PATHSEP[0];
		searchpath[searchpathindex[depthleft]] = 0;
	}
	else
		searchpathindex[depthleft]--;

	if (priorityfolder != NULL)
	{
		// Start the search at [startpath]/priorityfolder

		strcpy(&searchpath[searchpathindex[depthleft]], priorityfolder);

		if (stat(searchpath,&fsstat) < 0) // do we want to follow symlinks? if not: change it to lstat
			; // was the file (re)moved? can't stat it
		else if (S_ISDIR(fsstat.st_mode) && depthleft)
		{
			if ((dirhandle[depthleft-1] = opendir(searchpath)) != NULL)
			{
				// Got read permissions!
				searchpathindex[--depthleft] = strlen(searchpath) + 1;

				searchpath[searchpathindex[depthleft]-1] = PATHSEP[0];
				searchpath[searchpathindex[depthleft]] = 0;
			}
		}
	}

	while ((!found) && (depthleft < maxsearchdepth))
	{
		searchpath[searchpathindex[depthleft]]=0;
		dent = readdir(dirhandle[depthleft]);

		if (!dent)
		{
			closedir(dirhandle[depthleft++]);
			continue;
		}

		if (dent->d_name[0]=='.' &&
				(dent->d_name[1]=='\0' ||
					(dent->d_name[1]=='.' &&
						dent->d_name[2]=='\0')))
		{
			// we don't want to scan uptree
			continue;
		}

		// okay, now we actually want searchpath to incorporate d_name
		strcpy(&searchpath[searchpathindex[depthleft]], dent->d_name);

		if (stat(searchpath,&fsstat) < 0) // do we want to follow symlinks? if not: change it to lstat
			continue; // was the file (re)moved? can't stat it

		if (S_ISDIR(fsstat.st_mode))
		{
			// I am a folder!

			if (!depthleft)
				continue; // No additional folder delving permitted...

			const char **path = filesearch_exclude;

			if (depthleft == maxsearchdepth-1)
			{
				// When we're at the root of the search, we exclude certain folders.

				if (priorityfolder != NULL
					&& !strcasecmp(priorityfolder, dent->d_name))
				{
					// We skip revisiting the priority by pretending
					// it matched the first exclude directory instead
				}
				else for (; *path; path++)
				{
					if (strcasecmp(*path, dent->d_name))
						continue;

					break;
				}

				if (*path)
					continue; // This folder is excluded
			}

			if (strcasecmp(".git", dent->d_name) // sanity if you're weird like me
				&& (dirhandle[depthleft-1] = opendir(searchpath)) != NULL)
			{
				// Got read permissions!
				searchpathindex[--depthleft] = strlen(searchpath) + 1;

				searchpath[searchpathindex[depthleft]-1] = PATHSEP[0];
				searchpath[searchpathindex[depthleft]] = 0;
			}

			continue;
		}

		// I am a file!

		if (strcasecmp(searchname, dent->d_name))
			continue; // Not what we're looking for!

		switch (checkfilemd5(searchpath, wantedmd5sum))
		{
			case FS_FOUND:
				if (completepath)
					strcpy(filename,searchpath);
				else
					strcpy(filename,dent->d_name);
				retval = FS_FOUND;
				found = 1;
				break;
			case FS_MD5SUMBAD:
				retval = FS_MD5SUMBAD;
				break;
			default: // prevent some compiler warnings
				break;
		}
	}

	for (; depthleft < maxsearchdepth; closedir(dirhandle[depthleft++]));

	free(searchname);
	free(searchpathindex);
	free(dirhandle);

	return retval;
}
