"""Give Xash's generated P4 sound loader a paged sound table."""

import argparse
from pathlib import Path


def replace_once(source, original, replacement):
    if source.count(original) != 1:
        raise ValueError(f"Unexpected s_load.c near {original[:72]!r}")
    return source.replace(original, replacement)


TABLE = """#define SFX_PAGE_SIZE 64
#define SFX_PAGE_COUNT ((MAX_SFX + SFX_PAGE_SIZE - 1) / SFX_PAGE_SIZE)

// Registered handles never move. The mixer and sound API hold pointers to
// entries, so keep allocated pages until all sounds have been stopped.
static sfx_t *s_sfxPages[SFX_PAGE_COUNT];"""


ACCESSORS = """static inline sfx_t *S_SfxSlot( unsigned int index )
{
	return &s_sfxPages[index / SFX_PAGE_SIZE][index % SFX_PAGE_SIZE];
}

static sfx_t *S_AllocateSfxSlot( unsigned int index )
{
	sfx_t **page = &s_sfxPages[index / SFX_PAGE_SIZE];
	if( !*page )
	{
		*page = heap_caps_calloc( SFX_PAGE_SIZE, sizeof( sfx_t ), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT );
		if( !*page ) return NULL;
	}
	return S_SfxSlot( index );
}

static sound_t S_SfxHandle( const sfx_t *sfx )
{
	const uintptr_t address = (uintptr_t)sfx;
	for( int first = 0; first < s_numSfx; first += SFX_PAGE_SIZE )
	{
		const uintptr_t base = (uintptr_t)s_sfxPages[first / SFX_PAGE_SIZE];
		const int count = Q_min( SFX_PAGE_SIZE, s_numSfx - first );
		if( address >= base && address - base < count * sizeof( *sfx ))
			return first + (sound_t)(( address - base ) / sizeof( *sfx ));
	}
	return -1;
}

"""


FIND_SLOT = """	// Find the first reusable slot without looking beyond the allocated pages.
	for( i = 0; i < s_numSfx; i++ )
	{
		sfx = S_SfxSlot( i );
		if( !sfx->name[0] ) break;
	}

	if( i == s_numSfx )
	{
		if( s_numSfx == MAX_SFX )
			return NULL;
		sfx = S_AllocateSfxSlot( i );
		if( !sfx ) return NULL;
		s_numSfx++;
	}
"""


def generate(source):
    source = replace_once(source, "static sfx_t    s_knownSfx[MAX_SFX];", TABLE)
    accessors_anchor = "/*\n=================\nS_SoundList_f"
    source = replace_once(source, accessors_anchor, ACCESSORS + accessors_anchor)

    loop = "\tfor( i = 0, sfx = s_knownSfx; i < s_numSfx; i++, sfx++ )\n\t{"
    if source.count(loop) not in (2, 3):
        raise ValueError("Unexpected number of s_load.c sound-list loops")
    source = source.replace(loop, "\tfor( i = 0; i < s_numSfx; i++ )\n\t{\n\t\tsfx = S_SfxSlot( i );")

    source = replace_once(source, """	// find a free sfx slot spot
	for( i = 0, sfx = s_knownSfx; i < s_numSfx; i++, sfx++)
		if( !sfx->name[0] ) break; // free spot

	if( i == s_numSfx )
	{
		if( s_numSfx == MAX_SFX )
			return NULL;
		s_numSfx++;
	}

	sfx = &s_knownSfx[i];
""", FIND_SLOT)
    source = replace_once(source, "clgame.soundFuncs.pfnS_FreeSound( sfx, sfx - s_knownSfx );",
                          "clgame.soundFuncs.pfnS_FreeSound( sfx, S_SfxHandle( sfx ));")
    source = replace_once(source, "return sfx - s_knownSfx;", "return S_SfxHandle( sfx );")
    source = replace_once(source, "return &s_knownSfx[handle];", "return S_SfxSlot( handle );")

    source = replace_once(source, """	// create unused 0-entry
	Q_strncpy( s_knownSfx->name, "*default", sizeof( s_knownSfx->name ));
	s_knownSfx->hashValue = COM_HashKey( s_knownSfx->name, MAX_SFX_HASH );
	s_knownSfx->hashNext = s_sfxHashList[s_knownSfx->hashValue];
	s_sfxHashList[s_knownSfx->hashValue] = s_knownSfx;
	s_knownSfx->cache = S_CreateDefaultSound();""", """	// Reserve handle 0 for the default sound.
	sfx_t *sfx = S_AllocateSfxSlot( 0 );
	if( !sfx )
	{
		Sys_Error( "%s: out of memory for sound table", __func__ );
		return;
	}
	Q_strncpy( sfx->name, "*default", sizeof( sfx->name ));
	sfx->hashValue = COM_HashKey( sfx->name, MAX_SFX_HASH );
	sfx->hashNext = s_sfxHashList[sfx->hashValue];
	s_sfxHashList[sfx->hashValue] = sfx;
	sfx->cache = S_CreateDefaultSound();""")

    source = replace_once(source, """void S_FreeSounds( void )
{
	sfx_t	*sfx;
	int	i;
""", """void S_FreeSounds( void )
{
""")
    source = replace_once(source, """	for( i = 0, sfx = s_knownSfx; i < s_numSfx; i++, sfx++ )
		S_FreeSound( sfx );


	memset( s_knownSfx, 0, sizeof( s_knownSfx ));""", """	for( int i = 0; i < s_numSfx; i++ )
		S_FreeSound( S_SfxSlot( i ));

	for( int first = 0; first < s_numSfx; first += SFX_PAGE_SIZE )
	{
		sfx_t **page = &s_sfxPages[first / SFX_PAGE_SIZE];
		heap_caps_free( *page );
		*page = NULL;
	}""")
    source = replace_once(source, "sfx_t *effect = &s_knownSfx[i];", "sfx_t *effect = S_SfxSlot( i );")
    if "s_knownSfx" in source:
        raise ValueError("Unconverted s_knownSfx reference in s_load.c")
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="generated s_load.c before paging")
    parser.add_argument("output", type=Path, nargs="?", help="defaults to updating the source in place")
    args = parser.parse_args()
    original = args.source.read_text(encoding="utf-8")
    output = args.output or args.source
    output.write_text(generate(original), encoding="utf-8")


if __name__ == "__main__":
    main()
