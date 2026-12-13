/* Frozen from 5ce5848fc, src/d_netfil.c. */
filestatus_t findfile(char *filename, const char *priorityfolder, const UINT8 *wantedmd5sum, boolean completepath)
{
	filestatus_t homecheck; // store result of last file search
	boolean badmd5 = false; // store whether md5 was bad from either of the first two searches (if nothing was found in the third)

	// first, check SRB2's "home" directory (if non-'.')
	if (strcmp(srb2home, "."))
	{
		homecheck = filesearch(filename, srb2home, priorityfolder, wantedmd5sum, completepath, 10);

		if (homecheck == FS_FOUND) // we found the file, so return that we have :)
			return FS_FOUND;
		else if (homecheck == FS_MD5SUMBAD) // file has a bad md5; move on and look for a file with the right md5
			badmd5 = true;
		// if not found at all, just move on without doing anything
	}

	// next, check SRB2's "path" directory (also if non-'.')
	if (strcmp(srb2path, "."))
	{
		homecheck = filesearch(filename, srb2path, priorityfolder, wantedmd5sum, completepath, 10);

		if (homecheck == FS_FOUND) // we found the file, so return that we have :)
			return FS_FOUND;
		else if (homecheck == FS_MD5SUMBAD) // file has a bad md5; move on and look for a file with the right md5
			badmd5 = true;
		// if not found at all, just move on without doing anything
	}

	// finally check "." directory
	homecheck = filesearch(filename, ".", priorityfolder, wantedmd5sum, completepath, 10);

	if (homecheck != FS_NOTFOUND) // if not found this time, fall back on the below return statement
		return homecheck; // otherwise return the result we got

	return (badmd5 ? FS_MD5SUMBAD : FS_NOTFOUND); // md5 sum bad or file not found
}
