"""Generate the P4 stationary world collision cache for pinned Xash sv_world.c."""

import argparse
from pathlib import Path


def replace_once(source, original, replacement):
    if source.count(original) != 1:
        raise ValueError(f"Unexpected sv_world.c near {original[:80]!r}")
    return source.replace(original, replacement)


CACHE = """// Cache only the world portion of a stationary trace. Dynamic edicts and
// portals still run through SV_Move on every query and publish the final trace.
typedef struct
{
	const edict_t *world_ent;
	const model_t *world_model;
	const hull_t *hull;
	vec3_t local_point, end;
	trace_t result;
} world_point_trace_t;

static world_point_trace_t world_point_traces[128];

static world_point_trace_t *SV_WorldPointTraceSlot( const hull_t *hull, const vec3_t point )
{
	uint32_t bits[3];
	memcpy( bits, point, sizeof( bits ));
	uint32_t hash = (uint32_t)(uintptr_t)hull;
	for( int i = 0; i < 3; ++i )
	{
		// Keep malformed coordinates on the engine's diagnostic path.
		if(( bits[i] & 0x7f800000u ) == 0x7f800000u )
			return NULL;
		hash = (hash ^ bits[i]) * 16777619u;
	}
	hash ^= hash >> 16;
	hash *= 0x85ebca6bu;
	hash ^= hash >> 13;
	return &world_point_traces[hash & (ARRAYSIZE( world_point_traces ) - 1)];
}
"""


LOOKUP = """	world_point_trace_t *slot = NULL;
	if( start == end && ent == svgame.edicts && ent->v.solid == SOLID_BSP &&
		!rotated && model && model == sv.worldmodel && model->type == mod_brush &&
		!svgame.physFuncs.SV_HullForBsp )
	{
		slot = SV_WorldPointTraceSlot( hull, start_l );
		if( slot && slot->world_ent == ent && slot->world_model == model &&
			slot->hull == hull && !memcmp( slot->local_point, start_l, sizeof( vec3_t )) &&
			!memcmp( slot->end, end, sizeof( vec3_t )))
		{
			*trace = slot->result;
			return;
		}
	}

"""


STORE = """
	if( slot )
	{
		slot->world_ent = ent;
		slot->world_model = model;
		slot->hull = hull;
		memcpy( slot->local_point, start_l, sizeof( vec3_t ));
		memcpy( slot->end, end, sizeof( vec3_t ));
		slot->result = *trace;
	}
"""


def generate(source):
    anchor = "static hull_t        box_hull;"
    source = replace_once(source, anchor, CACHE + "\n" + anchor)
    anchor = "void SV_ClearWorld( void )\n{\n"
    source = replace_once(source, anchor, anchor +
                          "\tmemset( world_point_traces, 0, sizeof( world_point_traces ));\n")
    anchor = "\tif( hullcount == 1 )\n\t{\n\t\tPM_RecursiveHullCheck("
    source = replace_once(source, anchor, LOOKUP + anchor)
    anchor = "\tif( trace->fraction < 1.0f || trace->startsolid )\n\t\ttrace->ent = ent;\n"
    return replace_once(source, anchor, anchor + STORE)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="pinned engine/server/sv_world.c")
    parser.add_argument("output", type=Path, help="generated sv_world.c")
    args = parser.parse_args()
    generated = generate(args.source.read_text(encoding="utf-8"))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(generated.encode("utf-8"))


if __name__ == "__main__":
    main()
