"""Adapt one pinned Xash engine or software-renderer source for paged P4 client edicts."""

import argparse
from pathlib import Path


def replace(source, before, after, count=1):
    if source.count(before) != count:
        raise ValueError(f"Unexpected Xash source near {before!r}")
    return source.replace(before, after)


# A 16-slot page is 19,392 bytes on P4, above its 16 KiB external-heap preference threshold.
STORAGE = """#define CL_ENTITY_PAGE_SIZE 16
static cl_entity_t *cl_entity_pages[( MAX_EDICTS + CL_ENTITY_PAGE_SIZE - 1 ) / CL_ENTITY_PAGE_SIZE];
static int cl_entity_capacity;

cl_entity_t *CL_PagedEntityByIndex( int index )
{
\tif( index < 0 || index >= cl_entity_capacity )
\t\treturn NULL;
\tint page = index / CL_ENTITY_PAGE_SIZE;
\tif( !cl_entity_pages[page] )
\t{
\t\tint count = Q_min( CL_ENTITY_PAGE_SIZE, cl_entity_capacity - page * CL_ENTITY_PAGE_SIZE );
\t\tcl_entity_pages[page] = Mem_Calloc( clgame.mempool, count * sizeof( cl_entity_t ) );
\t}
\treturn &cl_entity_pages[page][index % CL_ENTITY_PAGE_SIZE];
}

cl_entity_t *CL_ExistingPagedEntityByIndex( int index )
{
\tif( index < 0 || index >= cl_entity_capacity )
\t\treturn NULL;
\tcl_entity_t *page = cl_entity_pages[index / CL_ENTITY_PAGE_SIZE];
\treturn page ? &page[index % CL_ENTITY_PAGE_SIZE] : NULL;
}

static void CL_InitEntityPages( int capacity )
{
\tif( capacity <= 0 || capacity > MAX_EDICTS )
\t\tHost_Error( "%s: bad entity capacity %d", __func__, capacity );
\tcl_entity_capacity = capacity;
\tclgame.entities = CL_PagedEntityByIndex( 0 );
}

static void CL_FreeEntityPages( void )
{
\tfor( int first = 0; first < cl_entity_capacity; first += CL_ENTITY_PAGE_SIZE )
\t{
\t\tint page = first / CL_ENTITY_PAGE_SIZE;
\t\tif( cl_entity_pages[page] ) Mem_Free( cl_entity_pages[page] );
\t\tcl_entity_pages[page] = NULL;
\t}
\tcl_entity_capacity = 0;
\tclgame.entities = NULL;
}

"""


def generate(name, source):
    if name == "client.h":
        marker = "static inline cl_entity_t *CL_EDICT_NUM( int index )"
        source = replace(source, marker, "cl_entity_t *CL_PagedEntityByIndex( int index );\n"
                         "cl_entity_t *CL_ExistingPagedEntityByIndex( int index );\n" + marker)
        return replace(source, "return clgame.entities + index;", "return CL_PagedEntityByIndex( index );", 2)
    if name == "r_local.h":
        marker = "static inline cl_entity_t *CL_GetEntityByIndex( int index )"
        source = replace(source, marker, "extern cl_entity_t *CL_PagedEntityByIndex( int index );\n" + marker)
        return replace(source, "return &tr.entities[index];", "return CL_PagedEntityByIndex( index );")
    if name == "cl_game.c":
        marker = "void CL_InitEdicts( int maxclients )"
        source = replace(source, marker, STORAGE + marker)
        source = replace(source, "clgame.entities = Mem_Calloc( clgame.mempool, sizeof( cl_entity_t ) * clgame.maxEntities );",
                         "CL_InitEntityPages( clgame.maxEntities );")
        if "clgame.entities[i].ph" in source:
            before = """			if( clgame.entities[i].ph )
				Mem_Free( clgame.entities[i].ph );"""
            source = replace(source, before, """			cl_entity_t *ent = CL_ExistingPagedEntityByIndex( i );
			if( ent && ent->ph )
				Mem_Free( ent->ph );""")
            # Skip entity slots whose pages were never allocated.
            source = replace(source, "for( int i = 0; i < allocated_entity_count; i++ )\n\t\t{\n\t\t\tcl_entity_t *ent",
                             "for( int i = 0; i < cl_entity_capacity; i++ )\n\t\t{\n\t\t\tcl_entity_t *ent")
        return replace(source, "Mem_Free( clgame.entities );", "CL_FreeEntityPages();")
    if name == "cl_frame.c":
        source = source.replace("&clgame.entities[state->number]", "CL_EDICT_NUM( state->number )")
        return replace(source, "&clgame.entities[i + 1]", "CL_EDICT_NUM( i + 1 )")
    if name == "cl_main.c":
        return replace(source, "clgame.entities[cl.viewentity].origin", "CL_EDICT_NUM( cl.viewentity )->origin")
    if name == "cl_scrn.c":
        source = replace(source, "&clgame.entities[i]", "CL_ExistingPagedEntityByIndex( i )")
        return replace(source, "if( ent->curstate.messagenum != cl.parsecount )",
                       "if( !ent || ent->curstate.messagenum != cl.parsecount )")
    if name == "cl_events.c":
        original = "double dt = clgame.entities[idx].curstate.animtime - clgame.entities[idx].prevstate.animtime;"
        source = replace(source, original, "const cl_entity_t *ent = CL_EDICT_NUM( idx );\n\t\tdouble dt = ent->curstate.animtime - ent->prevstate.animtime;")
        return replace(source, "clgame.entities[idx].", "ent->", 3)
    if name == "cl_debug.c":
        return replace(source, """	clgame.maxEntities = MAX_EDICTS;
	clgame.entities = Mem_Calloc( clgame.mempool, sizeof( *clgame.entities ) * clgame.maxEntities );""",
                       """	CL_FreeEdicts();
	clgame.maxEntities = MAX_EDICTS;
	CL_InitEdicts( cl.maxclients );""")
    raise ValueError(f"Unsupported client edict overlay source {name!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = generate(args.source.name, args.source.read_text(encoding="utf-8"))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(result, encoding="utf-8")


if __name__ == "__main__":
    main()
