#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int fail_alloc;
static size_t read_limit;
static void *allocate(size_t bytes)
{
	assert(bytes == 262144 + 72);
	return fail_alloc ? NULL : malloc(bytes);
}

static size_t limited_read(void *out, size_t size, size_t count, FILE *stream)
{
	return fread(out, size, count < read_limit ? count : read_limit, stream);
}

#define malloc allocate
#define fread limited_read
#include "md5.c"
#undef malloc
#undef fread

#define md5_stream baseline
#include "fixtures/md5-stream-baseline.c"
#undef md5_stream

void configure_reads(int fail, size_t limit)
{
	fail_alloc = fail;
	read_limit = limit;
}
