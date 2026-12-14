"""Generate bounded-memory BSP validation overlays for the pinned Xash engine."""

import argparse
from pathlib import Path


def replace_once(source, before, after):
    if source.count(before) != 1:
        raise ValueError(f"Unexpected preflight source near {before[:64]!r}")
    return source.replace(before, after)


def adapt_bmodel(source):
    start = source.index("\tchar *buf = Z_Malloc( l->filelen + 1 );", source.index("static int Mod_LumpLooksLikeEntitiesFile("))
    end = source.index("\n}", start)
    return source[:start] + r'''	// Carry the last needle length minus one across each read.
	static const size_t overlap = sizeof( "\"classname\"" ) - 2;
	byte buf[1024 + sizeof( "\"classname\"" ) - 2];
	size_t kept = 0;
	int found = 0;
	for( int left = l->filelen; left > 0; )
	{
		int count = Q_min( left, 1024 );
		if( FS_Read( f, buf + kept, count ) != count )
		{
			if( !FBitSet( flags, LUMP_SILENT ))
				Con_Printf( S_ERROR "can't read %s lump of map ^2%s^7\n", msg, loadstat.name );
			return -1;
		}
		size_t length = kept + count;
		if( !found )
			found = Mod_LumpLooksLikeEntities( (char *)buf, length );
		kept = Q_min( overlap, length );
		memmove( buf, buf + length - kept, kept );
		left -= count;
	}
	return found;''' + source[end:]


STREAM = r'''typedef struct
{
	file_t *file;
	int remaining, pos, end;
	byte buf[1024];
} p4_entity_reader_t;

static int SV_PeekEntityByte( p4_entity_reader_t *reader )
{
	if( reader->pos == reader->end )
	{
		if( reader->remaining <= 0 )
			return 0;
		int count = Q_min( reader->remaining, (int)sizeof( reader->buf ));
		int got = FS_Read( reader->file, reader->buf, count );
		reader->remaining = got == count ? reader->remaining - got : 0;
		if( got <= 0 )
			return 0;
		reader->pos = 0;
		reader->end = got;
	}
	return reader->buf[reader->pos];
}

// COM_ParseFileSafe with its default flags treats these as individual tokens.
static qboolean SV_EntityPunctuation( int c )
{
	return c == '{' || c == '}' || c == ',' || c == '\'' || c == '(' || c == ')';
}

static qboolean SV_ReadEntityToken( p4_entity_reader_t *reader, char *token, size_t size )
{
	size_t used = 0;
	int c;
	for( ;; )
	{
		c = SV_PeekEntityByte( reader );
		if( !c )
			return false;
		reader->pos++;
		if( c <= ' ' )
			continue;
		if( c != '/' || SV_PeekEntityByte( reader ) != '/' )
			break;
		while(( c = SV_PeekEntityByte( reader )) && c != '\n' )
			reader->pos++;
	}

	if( c == '"' )
	{
		while(( c = SV_PeekEntityByte( reader )) != 0 )
		{
			reader->pos++;
			if( c == '"' )
				break;
			if( c == '\\' && SV_PeekEntityByte( reader ) == '"' )
			{
				c = '"';
				reader->pos++;
			}
			if( used + 1 < size )
				token[used++] = c;
		}
	}
	else
	{
		token[used++] = c;
		if( !SV_EntityPunctuation( c ))
		{
			while(( c = SV_PeekEntityByte( reader )) > ' ' && !SV_EntityPunctuation( c ))
			{
				reader->pos++;
				if( used + 1 < size )
					token[used++] = c;
			}
		}
	}
	token[used] = 0;
	return true;
}

static qboolean SV_LumpHasLandmark( file_t *file, int length, const char *name )
{
	p4_entity_reader_t reader = { .file = file, .remaining = length };
	char token[MAX_TOKEN];
	string value;
	while( SV_ReadEntityToken( &reader, token, sizeof( token )))
	{
		if( !Q_strcmp( token, "targetname" ) && SV_ReadEntityToken( &reader, value, sizeof( value ))
			&& !Q_strcmp( value, name ))
			return true;
	}
	return false;
}

'''


def adapt_server(source):
    declaration = "static char *SV_ReadEntityScript( const char *filename, int *flags )"
    source = replace_once(source, declaration, STREAM + declaration.replace("int *flags", "uint *flags, const char *landmark_name"))
    source = replace_once(source, """	if( !ents && lumplen >= 32 )
	{
		FS_Seek( f, lumpofs, SEEK_SET );
		ents = Z_Calloc( lumplen + 1 );
		FS_Read( f, ents, lumplen );
	}""", """	// External .ent patches keep the upstream allocation and token parser.
	// Embedded entities use the lump chosen by Mod_TestBmodelLumps (including Blue Shift).
	if( !ents && lumplen >= 32 && !COM_StringEmptyOrNULL( landmark_name )
		&& FS_Seek( f, lumpofs, SEEK_SET ) >= 0 && SV_LumpHasLandmark( f, lumplen, landmark_name ))
		SetBits( *flags, MAP_HAS_LANDMARK );""")
    return replace_once(source, "SV_ReadEntityScript( filename, &flags );", "SV_ReadEntityScript( filename, &flags, landmark_name );")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("input_bmodel", "input_server", "output_bmodel", "output_server"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    for src, dst, transform in (
        (args.input_bmodel, args.output_bmodel, adapt_bmodel),
        (args.input_server, args.output_server, adapt_server),
    ):
        result = transform(src.read_text(encoding="utf-8"))
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_text(result, encoding="utf-8")


if __name__ == "__main__":
    main()
