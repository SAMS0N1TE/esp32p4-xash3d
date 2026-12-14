"""Generate ESP32 software-renderer overlays for the pinned Xash BSP loader."""

import argparse
from pathlib import Path


def replace_once(source, before, after):
    if source.count(before) != 1:
        raise ValueError(f"Unexpected Xash loader source near {before[:70]!r}")
    return source.replace(before, after)


def generate_model(source):
    declaration = "static model_t *Mod_LoadModel( model_t *mod, qboolean crash )"
    source = replace_once(source, declaration, """// Only the built-in P4 software renderer can discard raw world BSP bytes.
void Mod_LoadP4BrushModel( model_t *, void *, size_t, qboolean *, byte ** );

""" + declaration)
    call = "Mod_LoadBrushModel( mod, buf, length, &loaded );"
    source = replace_once(source, call, """if( world.loading && !Host_IsDedicated() &&
			!clgame.drawFuncs.Mod_ProcessUserData && !svgame.physFuncs.Mod_ProcessUserData &&
			!FBitSet( mod_crcinfo[mod - mod_known].flags, FCRC_SHOULD_CHECKSUM ))
			Mod_LoadP4BrushModel( mod, buf, length, &loaded, &buf );
		else
			""" + call)
    source = replace_once(source, "Mod_ProcessRenderData( mod, true, buf, length )",
                          "Mod_ProcessRenderData( mod, true, buf, buf ? length : 0 )")
    source = replace_once(source, "Mod_FreeModel( mod );\n\t\tMem_Free( buf );",
                          "Mod_FreeModel( mod );\n\t\tif( buf ) Mem_Free( buf );")
    return replace_once(source, "\tMem_Free( buf );\n\n\treturn mod;",
                        "\tif( buf ) Mem_Free( buf );\n\n\treturn mod;")


PACKER = """// Converted planes, vertices, textures, visibility and submodels are already
// model-owned. Keep the remaining input ranges aligned and in source order.
static qboolean Mod_PackP4BrushInput( dbspmodel_t *bmod, byte **owner,
	size_t *capacity, qboolean afterLighting )
{
	typedef struct { size_t member, bytes, offset; } range_t;
#define P4_RANGE( field, count ) { offsetof( dbspmodel_t, field ), bmod->count * sizeof( *bmod->field ), 0 }
	range_t ranges[] = {
		P4_RANGE( surfaces, numsurfaces ), P4_RANGE( lightdata, lightdatasize ),
		P4_RANGE( markfaces, nummarkfaces ), P4_RANGE( leafs, numleafs ),
		P4_RANGE( nodes, numnodes ), P4_RANGE( clipnodes, numclipnodes )
	};
#undef P4_RANGE
	const int first = afterLighting ? 2 : 0;
	const int count = ARRAYSIZE( ranges );
	const uintptr_t base = (uintptr_t)*owner;
	size_t used = 0, previousEnd = 0;

	for( int i = first; i < count; ++i )
	{
		byte *ptr;
		memcpy( &ptr, (byte *)bmod + ranges[i].member, sizeof( ptr ));
		if( !ranges[i].bytes ) continue;
		if( (uintptr_t)ptr < base ) return false;
		ranges[i].offset = (uintptr_t)ptr - base;
		if( ranges[i].offset > *capacity || ranges[i].bytes > *capacity - ranges[i].offset )
			return false;
	}
	for( int i = first + 1; i < count; ++i )
	{
		range_t item = ranges[i];
		int j = i;
		while( j > first && ranges[j - 1].offset > item.offset )
		{
			ranges[j] = ranges[j - 1];
			--j;
		}
		ranges[j] = item;
	}
	// Validate the complete plan before changing any source byte.
	for( int i = first; i < count; ++i )
	{
		if( !ranges[i].bytes ) continue;
		used = (used + 3) & ~(size_t)3;
		if( ranges[i].offset < previousEnd || used > ranges[i].offset ) return false;
		previousEnd = ranges[i].offset + ranges[i].bytes;
		used += ranges[i].bytes;
	}
	if( !used || used >= *capacity ) return false;
	used = 0;
	for( int i = first; i < count; ++i )
	{
		if( !ranges[i].bytes ) continue;
		used = (used + 3) & ~(size_t)3;
		memmove( *owner + used, *owner + ranges[i].offset, ranges[i].bytes );
		ranges[i].offset = used;
		used += ranges[i].bytes;
	}
	// The caller owns this buffer even if subsequent model processing fails.
	*owner = Mem_Realloc( host.mempool, *owner, used );
	*capacity = used;
	for( int i = first; i < count; ++i )
	{
		byte *ptr = ranges[i].bytes ? *owner + ranges[i].offset : NULL;
		memcpy( (byte *)bmod + ranges[i].member, &ptr, sizeof( ptr ));
	}
	return true;
}

"""


def generate_brush(source):
    declaration = "static qboolean Mod_LoadBmodelLumps( model_t *mod, byte *mod_base, size_t bufferlen, qboolean isworld )"
    source = replace_once(source, declaration, PACKER + declaration[:-2] + ", byte **owner )")
    source = replace_once(source, "\tMod_LoadSurfaces( mod, bmod );", """	qboolean packed = owner && bmod->version == HLBSP_VERSION && !bmod->isbsp30ext &&
		!FBitSet( flags, LUMP_BSHIFT_SWAP ) && bspx_header_offset < 0 &&
		!loadstat.numerrors && Mod_PackP4BrushInput( bmod, owner, &bufferlen, false );
	Mod_LoadSurfaces( mod, bmod );""")
    source = replace_once(source, "\tMod_LoadMarkSurfaces( mod, bmod );", """	if( packed ) Mod_PackP4BrushInput( bmod, owner, &bufferlen, true );
	Mod_LoadMarkSurfaces( mod, bmod );""")
    source = replace_once(source, "\tMod_LoadClipnodes( mod, bmod );",
                          """	Mod_LoadClipnodes( mod, bmod );
	if( packed )
	{
		Mem_Free( *owner );
		*owner = NULL;
	}""")
    declaration = "void Mod_LoadBrushModel( model_t *mod, void *buffer, size_t buffersize, qboolean *loaded )"
    source = replace_once(source, declaration, declaration.replace("Mod_LoadBrushModel", "Mod_LoadP4BrushModel")[:-2] + ", byte **owner )")
    source = replace_once(source, "Mod_LoadBmodelLumps( mod, buffer, buffersize, world.loading )",
                          "Mod_LoadBmodelLumps( mod, buffer, buffersize, world.loading, owner )")
    marker = "\n/*\n==================\nMod_CheckLump"
    return replace_once(source, marker, "\n" + declaration + """
{
	Mod_LoadP4BrushModel( mod, buffer, buffersize, loaded, NULL );
}
""" + marker)


# The caller owns this small buffer exactly like the legacy FS_LoadFile result.
# Only a standard BSP30 directory ending at EOF (optionally padded) is streamed.
STREAM_HEADER = r"""byte *Mod_ReadP4WorldHeader( const char *name, fs_offset_t *length )
{
	struct { dheader_t header; int ext; } probe;
	file_t *file = FS_Open( name, "rb", false );
	if( !file )
		return NULL;
	byte *result = NULL;
	const fs_offset_t size = FS_FileLength( file );
	if( FS_Read( file, &probe, sizeof( probe )) != sizeof( probe ) ||
		probe.header.version != HLBSP_VERSION || probe.ext == IDEXTRAHEADER )
		goto done;
	fs_offset_t end = sizeof( dheader_t );
	for( int i = 0; i < HEADER_LUMPS; i++ )
	{
		const dlump_t *lump = &probe.header.lumps[i];
		if( lump->fileofs < 0 || lump->filelen < 0 || lump->fileofs > size ||
			lump->filelen > size - lump->fileofs )
			goto done;
		end = Q_max( end, (fs_offset_t)lump->fileofs + lump->filelen );
	}
	// Extra directories and custom trailers keep the full-buffer loader.
	if( size - end > 3 )
		goto done;
	// Standard Half-Life stores the entity text in slot zero. Let the original
	// loader handle Blue Shift and other variants using its normal detection.
	if( Mod_LumpLooksLikeEntitiesFile( file, &probe.header.lumps[LUMP_ENTITIES], LUMP_SILENT, "entities" ) != 1 )
		goto done;
	result = Z_Malloc( sizeof( probe ) );
	memcpy( result, &probe, sizeof( probe ) );
	*length = sizeof( probe );
done:
	FS_Close( file );
	return result;
}

"""

STREAM_INPUT = r"""// Read each validated input into its own model-pool block. The file is closed
// before entering conversion code, which can leave the frame via Host_Error.
static qboolean Mod_ReadP4Lump( model_t *mod, dbspmodel_t *bmod, const dheader_t *header, int number )
{
	const mlumpinfo_t *info = &srclumps[number];
	const dlump_t *lump = &header->lumps[number];
	if( !*(size_t *)((byte *)bmod + info->countofs) )
		return true;
	byte *data = Mem_Malloc( mod->mempool, (size_t)lump->filelen + 1 );
	file_t *file = FS_Open( mod->name, "rb", false );
	qboolean ok = file && FS_Seek( file, lump->fileofs, SEEK_SET ) >= 0 &&
		FS_Read( file, data, lump->filelen ) == lump->filelen;
	if( file )
		FS_Close( file );
	if( !ok )
	{
		Con_Printf( S_ERROR "Could not read %s lump of %s\n", info->loadname, mod->name );
		Mem_Free( data );
		return false;
	}
	data[lump->filelen] = 0;
	*(byte **)((byte *)bmod + info->dataofs) = data;
	return true;
}

static void Mod_DropP4Lump( dbspmodel_t *bmod, int number )
{
	byte **data = (byte **)((byte *)bmod + srclumps[number].dataofs);
	if( *data )
		Mem_Free( *data );
	*data = NULL;
}

"""


def stream_model(source):
    marker = "static model_t *Mod_LoadModel( model_t *mod, qboolean crash )"
    source = replace_once(source, marker, "byte *Mod_ReadP4WorldHeader( const char *, fs_offset_t * );\n"
                          "void Mod_LoadP4World( model_t *, void *, size_t, qboolean *, qboolean );\n\n" + marker)
    line = "byte *buf = FS_LoadFile( tempname, &length, false );"
    source = replace_once(source, line, """byte *buf = NULL;
	if( world.loading && !Host_IsDedicated() && !clgame.drawFuncs.Mod_ProcessUserData &&
		!svgame.physFuncs.Mod_ProcessUserData && !FBitSet( mod_crcinfo[mod - mod_known].flags, FCRC_SHOULD_CHECKSUM ))
		buf = Mod_ReadP4WorldHeader( tempname, &length );
	qboolean stream_world = buf != NULL;
	if( !stream_world )
		buf = FS_LoadFile( tempname, &length, false );""")
    source = replace_once(source, "Mod_LoadBrushModel( mod, buf, length, &loaded );",
                          "Mod_LoadP4World( mod, buf, length, &loaded, stream_world );")
    return replace_once(source, "Mod_ProcessRenderData( mod, true, buf, length )",
                        "Mod_ProcessRenderData( mod, true, stream_world ? NULL : buf, stream_world ? 0 : length )")


def stream_brush(source):
    # Preserve upstream directory/statistics validation. A header-only pass fills
    # the counts without manufacturing pointers outside the header allocation.
    sig = "static void Mod_LoadLump( const void *in, const mlumpinfo_t *info, mlumpstat_t *stat, int flags, loadlump_source_t source, const void *bspx_data, dbspmodel_t *bmod )"
    source = replace_once(source, sig, sig.replace("Mod_LoadLump", "Mod_LoadLumpInfo")[:-2] + ", qboolean counts_only )")
    source = replace_once(source, "byte *data = (byte *)in + l.fileofs;", """if( counts_only )
	{
		*(size_t *)((byte *)bmod + info->countofs) = numelems;
		return;
	}
	byte *data = (byte *)in + l.fileofs;""")
    marker = "\n/*\n================\nMod_ArrayUsage"
    source = replace_once(source, marker, "\n" + sig + """
{
	Mod_LoadLumpInfo( in, info, stat, flags, source, bspx_data, bmod, false );
}
""" + marker)
    sig = "static qboolean Mod_LoadBmodelLumps( model_t *mod, byte *mod_base, size_t bufferlen, qboolean isworld )"
    source = replace_once(source, sig, STREAM_INPUT + sig[:-2] + ", qboolean stream_world )")
    source = replace_once(source, "else if( !Mod_LumpLooksLikeEntities( mod_base", "else if( !stream_world && !Mod_LumpLooksLikeEntities( mod_base")
    source = replace_once(source, "fs_offset_t bspx_header_offset = Mod_FindBSPX( mod_base, bufferlen );",
                          "fs_offset_t bspx_header_offset = stream_world ? -1 : Mod_FindBSPX( mod_base, bufferlen );")
    source = replace_once(source, "Mod_LoadLump( mod_base, &srclumps[i], &worldstats[stat_index], flags, LOADLUMP_STANDARD, NULL, bmod );",
                          "Mod_LoadLumpInfo( mod_base, &srclumps[i], &worldstats[stat_index], flags, LOADLUMP_STANDARD, NULL, bmod, stream_world );")
    steps = (
        ("Entities", "ENTITIES"), ("Planes", "PLANES"), ("Submodels", "MODELS"),
        ("Vertexes", "VERTEXES"), ("Edges", "EDGES"), ("SurfEdges", "SURFEDGES"),
        ("Textures", "TEXTURES"), ("Visibility", "VISIBILITY"), ("TexInfo", "TEXINFO"),
        ("Surfaces", "FACES"), ("Lighting", "LIGHTING"), ("MarkSurfaces", "MARKSURFACES"),
        ("Leafs", "LEAFS"), ("Nodes", "NODES"), ("Clipnodes", "CLIPNODES"),
    )
    for stage, lump in steps:
        call = f"\tMod_Load{stage}( mod, bmod );"
        invocation = call if stage != "Lighting" else "\tMod_LoadLighting( mod, bmod, stream_world );"
        block = f"\tif( stream_world && !Mod_ReadP4Lump( mod, bmod, header, LUMP_{lump} ))\n\t\treturn false;\n" + invocation
        if stage != "Surfaces":
            block += f"\n\tif( stream_world ) Mod_DropP4Lump( bmod, LUMP_{lump} );"
        if stage == "Lighting":
            block += "\n\tif( stream_world ) Mod_DropP4Lump( bmod, LUMP_FACES );"
        source = replace_once(source, call, block)
    source = replace_once(source, "static void Mod_LoadLighting( model_t *mod, dbspmodel_t *bmod )",
                          "static void Mod_LoadLighting( model_t *mod, dbspmodel_t *bmod, qboolean stream_world )")
    source = replace_once(source, """		mod->lightdata = Mem_Malloc( mod->mempool, bmod->lightdatasize );
		memcpy( mod->lightdata, bmod->lightdata, bmod->lightdatasize );""", """		if( stream_world )
		{
			mod->lightdata = (color24 *)bmod->lightdata;
			bmod->lightdata = NULL;
		}
		else
		{
			mod->lightdata = Mem_Malloc( mod->mempool, bmod->lightdatasize );
			memcpy( mod->lightdata, bmod->lightdata, bmod->lightdatasize );
		}""")
    sig = "void Mod_LoadBrushModel( model_t *mod, void *buffer, size_t buffersize, qboolean *loaded )"
    source = replace_once(source, sig, STREAM_HEADER + sig.replace("Mod_LoadBrushModel", "Mod_LoadP4World")[:-2] + ", qboolean stream_world )")
    source = replace_once(source, "Mod_LoadBmodelLumps( mod, buffer, buffersize, world.loading )",
                          "Mod_LoadBmodelLumps( mod, buffer, buffersize, world.loading, stream_world )")
    marker = "\n/*\n==================\nMod_CheckLump"
    return replace_once(source, marker, "\n" + sig + """
{
	Mod_LoadP4World( mod, buffer, buffersize, loaded, false );
}
""" + marker)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="upstream engine/common directory")
    parser.add_argument("output", type=Path, help="generated overlay directory")
    parser.add_argument("--stream", action="store_true", help="Stream standard Half-Life world BSP lumps from disk")
    args = parser.parse_args()
    model, brush = (stream_model, stream_brush) if args.stream else (generate_model, generate_brush)
    outputs = {name: generate((args.source / name).read_text(encoding="utf-8"))
               for name, generate in (("model.c", model), ("mod_bmodel.c", brush))}
    args.output.mkdir(parents=True, exist_ok=True)
    for name, content in outputs.items():
        (args.output / name).write_text(content, encoding="utf-8")


if __name__ == "__main__":
    main()
