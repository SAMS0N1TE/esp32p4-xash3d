"""Generate the P4 temporary-entity pool overlay from the pinned Xash source."""

import argparse
from pathlib import Path


def replace_once(source, original, replacement):
    if source.count(original) != 1:
        raise ValueError(f"Unexpected cl_tent.c near {original[:72]!r}")
    return source.replace(original, replacement)


POOL = """#define P4_TENTS_PER_CHUNK 16

typedef struct p4_tent_chunk_s
{
	struct p4_tent_chunk_s *next;
	int first, count;
	TEMPENTITY slots[];
} p4_tent_chunk_t;

static p4_tent_chunk_t *cl_tent_chunks;
static int cl_tent_capacity;
static int cl_tent_limit;"""


GROW = """static void CL_RecycleTempEntChunk( p4_tent_chunk_t *chunk )
{
	for( int i = chunk->count - 1; i >= 0; --i )
	{
		TEMPENTITY *ent = &chunk->slots[i];
		ent->entity.trivial_accept = INVALID_HANDLE;
		ent->next = cl_free_tents;
		cl_free_tents = ent;
	}
}

static void CL_GrowTempEnts( void )
{
	int count = Q_min( P4_TENTS_PER_CHUNK, cl_tent_limit - cl_tent_capacity );
	p4_tent_chunk_t *chunk = NULL;

	// Allocation failure leaves the existing free/active lists intact. A smaller
	// chunk can still satisfy the request on a fragmented heap.
	while( count > 0 )
	{
		chunk = calloc( 1, sizeof( *chunk ) + count * sizeof( TEMPENTITY ) );
		if( chunk )
			break;
		count /= 2;
	}
	if( !chunk )
		return;

	chunk->next = cl_tent_chunks;
	chunk->first = cl_tent_capacity;
	chunk->count = count;
	cl_tent_chunks = chunk;
	cl_tent_capacity += count;

	CL_RecycleTempEntChunk( chunk );
}

static void CL_ClearTempEnts( void )
{
	cl_active_tents = cl_free_tents = NULL;
	// Chunks are newest first. Prepending each restores ascending slot IDs.
	for( p4_tent_chunk_t *chunk = cl_tent_chunks; chunk; chunk = chunk->next )
		CL_RecycleTempEntChunk( chunk );
}

static int CL_TempEntSoundIndex( const TEMPENTITY *ent )
{
	uintptr_t address = (uintptr_t)ent;
	for( p4_tent_chunk_t *chunk = cl_tent_chunks; chunk; chunk = chunk->next )
	{
		uintptr_t start = (uintptr_t)chunk->slots;
		if( address >= start && address - start < chunk->count * sizeof( TEMPENTITY ) )
			return -( chunk->first + (int)(( address - start ) / sizeof( TEMPENTITY )) );
	}
	return 0;
}"""


def generate(source):
    source = replace_once(source, "static TEMPENTITY *cl_tempents = NULL;\t\t// entities pool", POOL)
    start = source.index("static void CL_ClearTempEnts( void )")
    end = source.index("\n}", start) + 2
    source = source[:start] + GROW + source[end:]
    source = replace_once(source, "\tcl_tempents = Mem_Calloc( cls.mempool, sizeof( TEMPENTITY ) * GI->max_tents );\n\tCL_ClearTempEnts();",
                          "\tcl_tent_limit = GI->max_tents;")
    source = replace_once(source, "\tif( cl_tempents )\n\t\tMem_Free( cl_tempents );\n\tcl_tempents = NULL;", """	cl_active_tents = cl_free_tents = NULL;
	while( cl_tent_chunks )
	{
		p4_tent_chunk_t *next = cl_tent_chunks->next;
		free( cl_tent_chunks );
		cl_tent_chunks = next;
	}
	cl_tent_capacity = 0;
	cl_tent_limit = 0;""")
    source = replace_once(source, "-(pTemp - cl_tempents)", "CL_TempEntSoundIndex( pTemp )")
    for signature in ("CL_TempEntAlloc", "CL_TempEntAllocHigh"):
        start = source.index(f"TEMPENTITY *{signature}( const vec3_t org, model_t *pmodel )")
        pos = source.index("\tif( !cl_free_tents )", start)
        source = source[:pos] + "\tif( !cl_free_tents )\n\t\tCL_GrowTempEnts();\n\n" + source[pos:]
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="pinned engine/client/cl_tent.c")
    parser.add_argument("output", type=Path, help="generated cl_tent.c")
    parser.add_argument("--lazy", action="store_true", help="allocate temporary entities on demand")
    args = parser.parse_args()
    data = args.source.read_bytes()
    if args.lazy:
        text = data.decode("utf-8").replace("\r\n", "\n")
        data = generate(text).encode("utf-8")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(data)


if __name__ == "__main__":
    main()
