set(xash "$ENV{LAKESHARK_XASH}")
set(game "${CMAKE_CURRENT_LIST_DIR}/../../..")
set(suffix "${xash}/3rdparty/library_suffix")
set(overlay "${CMAKE_CURRENT_BINARY_DIR}/library_suffix")
file(MAKE_DIRECTORY "${overlay}")
file(GLOB suffix_headers "${suffix}/include/*.h")
list(REMOVE_ITEM suffix_headers "${suffix}/include/build.h"
    "${suffix}/include/buildenums.h" "${suffix}/include/library_suffix.h")
file(COPY ${suffix_headers} DESTINATION "${overlay}")

function(adapt input output before after)
    file(READ "${input}" contents)
    string(FIND "${contents}" "${before}" anchor)
    if(anchor EQUAL -1)
        message(FATAL_ERROR "Unexpected Xash3D platform detection in ${input}")
    endif()
    string(REPLACE "${before}" "${after}" contents "${contents}")
    if(EXISTS "${output}")
        file(READ "${output}" previous)
        if(previous STREQUAL contents)
            return()
        endif()
    endif()
    file(WRITE "${output}" "${contents}")
endfunction()

adapt("${suffix}/include/build.h" "${overlay}/build.h" "#if defined _WIN32"
    "#if defined(LAKESHARK_ESP32)\n#define XASH_ESP32 1\n#elif defined _WIN32")
adapt("${suffix}/include/buildenums.h" "${overlay}/buildenums.h" "#if XASH_WIN32"
    "#define PLATFORM_ESP32 21\n#if XASH_ESP32\n#define XASH_PLATFORM PLATFORM_ESP32\n#elif XASH_WIN32")
adapt("${suffix}/include/library_suffix.h" "${overlay}/library_suffix.h" "#elif XASH_POSIX"
    "#elif XASH_POSIX || XASH_ESP32")
adapt("${suffix}/src/library_suffix.c" "${overlay}/library_suffix.c" "case PLATFORM_WIN32:"
    "case PLATFORM_ESP32: return \"esp32\";\n\tcase PLATFORM_WIN32:")
adapt("${xash}/engine/eiface.h" "${overlay}/eiface.h" "typedef unsigned int\tCRC32_t;"
    "typedef uint32_t CRC32_t;")
file(MAKE_DIRECTORY "${overlay}/platform/posix")
adapt("${xash}/engine/platform/posix/net.h" "${overlay}/platform/posix/net.h"
    "typedef int WSAsize_t;" "typedef socklen_t WSAsize_t;")
adapt("${xash}/engine/common/imagelib/img_png.c" "${overlay}/img_png.c"
    "trns_len = 0, plte_len = 0, crc32, crc32_check,"
    "trns_len = 0, plte_len = 0;\n\tuint32_t crc32, crc32_check;\n\tuint")
adapt("${overlay}/img_png.c" "${overlay}/img_png.c" "uint\t\tcrc32;" "uint32_t\tcrc32;")
adapt("${xash}/filesystem/io.c" "${overlay}/io.c" "#if XASH_POSIX"
    "#if XASH_POSIX || XASH_ESP32")
adapt("${overlay}/io.c" "${overlay}/io.c"
    "#define FILE_COPY_SIZE\t\t(1024 * 1024)" "#define FILE_COPY_SIZE (16 * 1024)")
adapt("${xash}/filesystem/sys.c" "${overlay}/sys.c" "#if !XASH_PSVITA && !XASH_NSWITCH && !XASH_PS4"
    "#if !XASH_PSVITA && !XASH_NSWITCH && !XASH_PS4 && !XASH_ESP32")
adapt("${overlay}/sys.c" "${overlay}/sys.c"
    "list->maxstrings += 4096;" "list->maxstrings = Q_max( 64, list->maxstrings * 2 );")
# Existence checks only need the entry type, which path_esp32.c answers from cached listings.
adapt("${overlay}/sys.c" "${overlay}/sys.c"
    "if( stat( path, &buf ) < 0 )" "if( xash_stat_mode( path, &buf ) < 0 )")
adapt("${overlay}/sys.c" "${overlay}/sys.c"
    "return stat( path, &buf ) >= 0;" "return xash_stat_mode( path, &buf ) >= 0;")
# Asset and save paths both resolve onto the same case-insensitive FatFs volume.
adapt("${xash}/filesystem/dir.c" "${overlay}/dir.c"
    "#if XASH_WIN32 || XASH_PSVITA || XASH_NSWITCH"
    "#if XASH_WIN32 || XASH_PSVITA || XASH_NSWITCH || XASH_ESP32")
adapt("${xash}/filesystem/searchpath.c" "${overlay}/searchpath.c"
    "if( !FS_SysFolderExists( dirs.strings[i] ))\n\t\t\tcontinue;\n\n\t\tif( !Q_stricmp( fs_basedir,"
    "char fullpath[MAX_SYSPATH];\n\t\tQ_snprintf( fullpath, sizeof( fullpath ), \"%s/%s\", path, dirs.strings[i] );\n\t\tif( !FS_SysFolderExists( fullpath ))\n\t\t\tcontinue;\n\n\t\tif( !Q_stricmp( fs_basedir,")
adapt("${xash}/engine/common/sys_con.c" "${overlay}/sys_con.c"
    "Sys_PrintLogfile( STDOUT_FILENO, logtime, logtime_len, XASH_COLORIZE_CONSOLE ? msg : stripped, XASH_COLORIZE_CONSOLE );"
    "fwrite( logtime, 1, logtime_len, stdout );\n\tfputs( stripped, stdout );")
adapt("${xash}/engine/server/sv_init.c" "${overlay}/sv_init.c"
    "byte\t\tmsg_buf[MAX_INIT_MSG];\n\tsizebuf_t\t\tmsg;"
    "static byte msg_buf[MAX_INIT_MSG];\n\tsizebuf_t msg;")
# Keep gpGlobals->maxEntities just past the used edicts (see sv_game.c below).
adapt("${overlay}/sv_init.c" "${overlay}/sv_init.c"
    "\tsvgame.numEntities = svs.maxclients + 1; // clients + world\n"
    "\tsvgame.numEntities = svs.maxclients + 1; // clients + world\n\tif( svgame.globals ) svgame.globals->maxEntities = Q_min( GI->max_edicts, svgame.numEntities + 128 );\n")
adapt("${overlay}/sv_init.c" "${overlay}/sv_init.c"
    "#include \"common.h\""
    [=[#include "common.h"
#include "client.h"
#include "xash_esp32.h"
#ifdef LAKESHARK_XASH_HAS_AUDIO
#include "sound.h"
void xash_trim_pcm_cache( size_t required );
#endif]=])
adapt("${overlay}/sv_init.c" "${overlay}/sv_init.c"
    "\tsv.worldmodel = sv.models[WORLD_INDEX] = Mod_LoadWorld"
    [=[#ifdef LAKESHARK_XASH_MAINUI
	if( !background ) xash_release_retail_menu();
#endif
	if( clgame.mapname[0] && Q_stricmp( clgame.mapname, sv.name ) )
	{
		if( clgame.entities )
		{
			CL_FreeEdicts();
			CL_ClearEdicts();
		}
#ifdef LAKESHARK_XASH_HAS_AUDIO
		// Local transitions replace the old map's effects with a new sound list.
		S_StopAllSounds( false );
		xash_trim_pcm_cache( SIZE_MAX );
#endif
	}
	sv.worldmodel = sv.models[WORLD_INDEX] = Mod_LoadWorld]=])
# A single-player local client never downloads, so resource sizes only flag
# missing files. Check existence instead of opening every precached file.
adapt("${overlay}/sv_init.c" "${overlay}/sv_init.c" "FS_FileSize(" "SV_ResourceFileSize(")
adapt("${overlay}/sv_init.c" "${overlay}/sv_init.c" "static void SV_SendSingleResource("
    [=[static fs_offset_t SV_ResourceFileSize( const char *name, qboolean gamedironly )
{
	if( svs.maxclients <= 1 )
		return FS_FileExists( name, gamedironly ) ? 0 : -1;
	return FS_FileSize( name, gamedironly );
}

static void SV_SendSingleResource(]=])
# Consistency hashes are only sent to multiplayer clients. Skip the MD5 and
# studio bounds reload of player.mdl on every single-player load.
adapt("${overlay}/sv_init.c" "${overlay}/sv_init.c" "\tSV_TransferConsistencyInfo();"
    "\tif( svs.maxclients > 1 )\n\t\tSV_TransferConsistencyInfo();")
adapt("${xash}/engine/server/sv_save.c" "${overlay}/sv_save.c"
    "#include \"common.h\"" [=[#include "common.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
size_t xash_path_release_memory( void );
#ifdef LAKESHARK_XASH_HAS_AUDIO
void xash_trim_pcm_cache( size_t required );
#endif]=])
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\tpSaveData = Mem_Calloc( host.mempool, sizeof( SAVERESTOREDATA ) + size );"
    [=[	const size_t largest = heap_caps_get_largest_free_block( MALLOC_CAP_SPIRAM );
	if( size <= 0 || tokenCount < 0 || tokenCount > SAVE_HASHSTRINGS ||
		(size_t)size + sizeof( SAVERESTOREDATA ) + 1024 > largest )
	{
		Con_Printf( S_ERROR "Insufficient workspace for save data (%d bytes).\n", size );
		return NULL;
	}
	pSaveData = Mem_Calloc( host.mempool, sizeof( SAVERESTOREDATA ) + size );]=])
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\n/*\n=============\nSaveClear"
    [=[
static SAVERESTOREDATA *SaveInitWorkspace( void )
{
	// Leave room for entity and decal tables and concurrent DMA buffers.
	const size_t reserve = 128 * 1024;
	// Big maps (Surface Tension) save within a few hundred KiB of the limit.
	// Give the workspace the file cache and, if still short, idle sounds.
	const size_t wanted = 1024 * 1024 + reserve;
	if( heap_caps_get_largest_free_block( MALLOC_CAP_SPIRAM ) < wanted )
	{
		xash_path_release_memory();
#ifdef LAKESHARK_XASH_HAS_AUDIO
		if( heap_caps_get_largest_free_block( MALLOC_CAP_SPIRAM ) < wanted )
			xash_trim_pcm_cache( wanted );
#endif
	}
	const size_t largest = heap_caps_get_largest_free_block( MALLOC_CAP_SPIRAM );
	const size_t available = largest > reserve ? largest - reserve : 0;
	const size_t workspace = Q_min( (size_t)SAVE_HEAPSIZE, available );
#ifdef LAKESHARK_XASH_DIAGNOSTICS
	ESP_LOGI( "xash_memory", "Save workspace: %zu bytes (%zu largest block)", workspace, largest );
#endif
	return SaveInit( workspace, SAVE_HASHSTRINGS );
}

/*
=============
SaveClear]=])
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "pSaveData = SaveInit( SAVE_HEAPSIZE, SAVE_HASHSTRINGS );\n"
    [=[#ifdef LAKESHARK_XASH_HAS_AUDIO
	if( changelevel ) xash_trim_pcm_cache( SIZE_MAX );
#endif
	pSaveData = SaveInitWorkspace();
	if( !pSaveData ) return NULL;
]=])
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\t\tsvgame.dllFuncs.pfnSave( pTable->pent, pSaveData );"
    [=[		svgame.dllFuncs.pfnSave( pTable->pent, pSaveData );
		if( pSaveData->size >= pSaveData->bufferSize )
		{
			Con_Printf( S_ERROR "The level state exceeds the save workspace.\n" );
			SaveFinish( pSaveData );
			return NULL;
		}]=])
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\tSV_DeactivateServer ();\n\n\tif( !SV_SpawnServer( level, startspot, background ))"
    [=[	SV_DeactivateServer ();

	// The adjacent-map files are written. Release the serialization buffer
	// before allocating the new world and reading its restore files.
	SaveFinish( pSaveData );
	if( !SV_SpawnServer( level, startspot, background ))]=])
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\t\t// finish saving gamestate\n\t\tSaveFinish( pSaveData );\n\n" "")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "pSaveData = SaveInit( SAVE_HEAPSIZE, SAVE_HASHSTRINGS ); // re-init the buffer"
    "pSaveData = SaveInitWorkspace();\n\tif( !pSaveData ) return false;")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "pSaveData = SaveInit( totalSize, tokenCount );"
    "pSaveData = SaveInit( totalSize, tokenCount );\n\tif( !pSaveData ) { FS_Close( pFile ); return NULL; }")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "pSaveData = SaveInit( size + tokenSize, tokenCount );"
    "pSaveData = SaveInit( size + tokenSize, tokenCount );\n\tif( !pSaveData ) { FS_Close( pFile ); return 0; }")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\tchar\t*pTokenData = pSaveData->pCurrentData;"
    "\tchar *pTokenData = pSaveData->pCurrentData;\n\tif( pSaveData->size >= pSaveData->bufferSize ) return NULL;")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\t\t\t// just copy the token byte-by-byte\n\t\t\twhile( *pszToken )\n\t\t\t\t*pSaveData->pCurrentData++ = *pszToken++;\n\t\t\t*pSaveData->pCurrentData++ = 0; // Write the term"
    [=[			const size_t length = strlen( pszToken ) + 1;
			const size_t used = pSaveData->pCurrentData - pSaveData->pBaseData;
			if( used > pSaveData->bufferSize || length > pSaveData->bufferSize - used )
			{
				Con_Printf( S_ERROR "Save token table exceeds workspace.\n" );
				return NULL;
			}
			memcpy( pSaveData->pCurrentData, pszToken, length );
			pSaveData->pCurrentData += length;]=])
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "pTokenData = StoreHashTable( pSaveData );\n\n\tQ_snprintf( name, sizeof( name ), DEFAULT_SAVE_DIRECTORY \"%s.HL2\", level );"
    "pTokenData = StoreHashTable( pSaveData );\n\tif( !pTokenData ) return false;\n\n\tQ_snprintf( name, sizeof( name ), DEFAULT_SAVE_DIRECTORY \"%s.HL2\", level );")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "pTokenData = StoreHashTable( pSaveData );\n\n\t// output to disk\n\tif(( pFile = FS_Open( name,"
    "pTokenData = StoreHashTable( pSaveData );\n\tif( !pTokenData ) { SaveFinish( pSaveData ); return NULL; }\n\n\t// output to disk\n\tif(( pFile = FS_Open( name,")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "pTokenData = StoreHashTable( pSaveData );\n\n\tQ_snprintf( name, sizeof( name ), DEFAULT_SAVE_DIRECTORY \"%s.sav\""
    "pTokenData = StoreHashTable( pSaveData );\n\tif( !pTokenData ) { SaveFinish( pSaveData ); return false; }\n\n\tQ_snprintf( name, sizeof( name ), DEFAULT_SAVE_DIRECTORY \"%s.sav\"")
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\tCbuf_AddTextf( \"saveshot \\\"%s\\\"\\n\", pSaveName );\n" "")
# The pause menu's Load game opens the last save written, quick or autosave.
# The board has no clock, so file times can't say which save is newest.
adapt("${overlay}/sv_save.c" "${overlay}/sv_save.c"
    "\tDirectoryCopy( hlPath, pFile );\n\tSaveFinish( pSaveData );\n\tFS_Close( pFile );\n\n\treturn true;\n}"
    "\tDirectoryCopy( hlPath, pFile );\n\tSaveFinish( pSaveData );\n\tFS_Close( pFile );\n\n\t{\n\t\tvoid xash_note_save( const char *name );\n\t\txash_note_save( pSaveName );\n\t}\n\treturn true;\n}")
adapt("${xash}/engine/common/net_chan.c" "${overlay}/net_chan.c" "#if !XASH_DEDICATED"
    "#if !XASH_DEDICATED && !LAKESHARK_XASH_CLIENT")
adapt("${xash}/engine/client/cl_main.c" "${overlay}/cl_main.c" "#include \"multi_emulator.h\"" "")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c"
    "i = GenerateRevEmu2013( buf, key, crc );" "return; /* Offline builds have no ticket generator. */")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "#include \"common.h\""
    "#include \"common.h\"\n#include \"profile_esp32.h\"")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "\tSCR_UpdateScreen ();"
    "\tXASH_PROFILE( PROFILE_VIEW, SCR_UpdateScreen () );")
# Local games never download archives, so a rescan only re-mounts every WAD.
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "\tif( CL_ShouldRescanFilesystem( ))"
    "\tif( !Host_IsLocalClient() && CL_ShouldRescanFilesystem( ))")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "\tCL_PredictMovement( false );\n}"
    "\tXASH_PROFILE( PROFILE_PREDICT, CL_PredictMovement( false ) );\n}")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "\tCL_ReadPackets ();\n"
    "\tXASH_PROFILE( PROFILE_RECEIVE, CL_ReadPackets () );\n")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "\tCL_RedoPrediction ();\n"
    "\tXASH_PROFILE( PROFILE_PREDICT, CL_RedoPrediction () );\n")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "\tclgame.dllFuncs.pfnFrame( host.frametime );\n"
    "\tXASH_PROFILE( PROFILE_CLIENT_DLL, clgame.dllFuncs.pfnFrame( host.frametime ) );\n")
adapt("${overlay}/cl_main.c" "${overlay}/cl_main.c" "\tSND_UpdateSound ();"
    "\tXASH_PROFILE( PROFILE_AUDIO, SND_UpdateSound () );")
set(entity_headers "${overlay}/entity_abi")
file(MAKE_DIRECTORY "${entity_headers}")
adapt("${xash}/common/cl_entity.h" "${entity_headers}/cl_entity.h"
    "#define HISTORY_MAX\t\t64" "#define HISTORY_MAX\t\t${LAKESHARK_ENTITY_HISTORY}")
# This header includes cl_entity.h by a quoted sibling path.
configure_file("${xash}/common/r_efx.h" "${entity_headers}/r_efx.h" COPYONLY)
adapt("${xash}/common/com_model.h" "${entity_headers}/com_model.h"
    [=[	struct mextrasurf_s	*lumachain;	// draw fullbrights
	struct cl_entity_s	*parent;		// upcast to owner entity

	int		mirrortexturenum;	// gl texnum
	float		mirrormatrix[4][4];

	struct grasshdr_s	*grass;		// grass that linked by this surface
	unsigned short	grasscount;	// number of bushes per polygon (used to determine total VBO size)
	unsigned short	numverts;		// world->vertexes[]
	int		firstvertex;	// fisrt look up in tr.tbn_vectors[], then acess to world->vertexes[]

	intptr_t	reserved[32];	// just for future expansions or mod-makers
} mextrasurf_t;]=]
    [=[	intptr_t	reserved[4];	// Software surface cache pointers for the four mip levels
} mextrasurf_t;]=])
adapt("${entity_headers}/com_model.h" "${entity_headers}/com_model.h"
    "STATIC_CHECK_SIZEOF( mextrasurf_t, 324, 496 );"
    "STATIC_CHECK_SIZEOF( mextrasurf_t, 124, 168 );")
set(client_interface CLDLL_INTERFACE_VERSION)
configure_file("${xash}/engine/client/cl_frame.c" "${overlay}/cl_frame.c" COPYONLY)
if(LAKESHARK_ENTITY_HISTORY STREQUAL "32")
    set(client_interface 0x4c21)
    adapt("${entity_headers}/cl_entity.h" "${entity_headers}/cl_entity.h"
        "position_history_t\tph[HISTORY_MAX];" "position_history_t\t*ph;")
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "static void CL_UpdatePositions( cl_entity_t *ent )\n{"
        [=[static void CL_UpdatePositions( cl_entity_t *ent )
{
	if( !ent->ph )
		ent->ph = Mem_Calloc( clgame.mempool, HISTORY_MAX * sizeof( *ent->ph ));]=])
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "\tposition_history_t store = ent->ph[ent->current_position & HISTORY_MASK];"
        [=[	if( !ent->ph )
	{
		ent->current_position = 1;
		return;
	}
	position_history_t store = ent->ph[ent->current_position & HISTORY_MASK];]=])
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "position_history_t **ph0, position_history_t **ph1 )\n{"
        [=[const position_history_t **ph0, const position_history_t **ph1 )
{
	static const position_history_t empty_history[HISTORY_MAX];
	const position_history_t *history = ent->ph ? ent->ph : empty_history;]=])
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "\tposition_history_t\t*ph0, *ph1;" "\tconst position_history_t\t*ph0, *ph1;")
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "\tposition_history_t  *ph0 = NULL, *ph1 = NULL;"
        "\tconst position_history_t *ph0 = NULL, *ph1 = NULL;")
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "\t\tdouble at = ent->ph[( imod - i ) & HISTORY_MASK].animtime;"
        "\t\tdouble at = history[( imod - i ) & HISTORY_MASK].animtime;")
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "\t*ph0 = &ent->ph[i0];\n\t*ph1 = &ent->ph[i1];"
        "\t*ph0 = &history[i0];\n\t*ph1 = &history[i1];")
endif()
adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
    "\t\tcl_entity_t *ent = &clgame.entities[state->number];"
    "\t\tcl_entity_t *ent = CL_EDICT_NUM( state->number );")
adapt("${xash}/engine/client/dll_int/cl_game.c" "${overlay}/cl_game.c"
    "pfnInitialize( &gEngfuncs, CLDLL_INTERFACE_VERSION )"
    "pfnInitialize( &gEngfuncs, ${client_interface} )")
adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
    "void CL_InitEdicts( int maxclients )"
    "static int allocated_entity_count;\n\nvoid CL_InitEdicts( int maxclients )")
adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
    "\tref.dllFuncs.R_ProcessEntData( true, clgame.entities, clgame.maxEntities );"
    "\tallocated_entity_count = clgame.maxEntities;\n\tref.dllFuncs.R_ProcessEntData( true, clgame.entities, allocated_entity_count );")
if(LAKESHARK_ENTITY_HISTORY STREQUAL "32")
    adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
        "\tif( clgame.entities )\n\t\tMem_Free( clgame.entities );"
        [=[	if( clgame.entities )
	{
		for( int i = 0; i < allocated_entity_count; i++ )
		{
			if( clgame.entities[i].ph )
				Mem_Free( clgame.entities[i].ph );
		}
		Mem_Free( clgame.entities );
	}]=])
endif()
adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
    "\tclgame.entities = NULL;\n\n\tif( clgame.static_entities )"
    "\tclgame.entities = NULL;\n\tallocated_entity_count = 0;\n\n\tif( clgame.static_entities )")
adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
    "void CL_ClearEdicts( void )"
    [=[// A local map load temporarily releases the large client entity array.
// The next server sign-on can advertise more slots than that placeholder.
void CL_EnsureEdicts( int maxclients )
{
	if( clgame.entities && allocated_entity_count == clgame.maxEntities )
		return;

	if( clgame.entities )
		CL_FreeEdicts();
	// The local server has precached the new world and CL_ClearState has
	// dropped the previous client snapshot. Reclaim unreferenced models
	// before allocating full-length client tables for the new sign-on.
	if( cls.changelevel && Host_IsLocalClient() )
		Mod_FreeUnused();
	CL_InitEdicts( maxclients );
}

void CL_ClearEdicts( void )]=])
adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c" "#include \"common.h\""
    "#include \"common.h\"\n#include \"esp_heap_caps.h\"\n#include \"esp_log.h\"")
if(LAKESHARK_XASH_TDISPLAY)
    # Give HUD messages a fixed grid on the panel instead of filtering the
    # credits texture down to a handful of software pixels per character.
    adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
        "if( !pscrinfo ) return 0;"
        [=[clgame.scrInfo.iCharHeight = 14;
	for( int i = 32; i < 127; ++i ) clgame.scrInfo.charWidths[i] = 8;
	if( !pscrinfo ) return 0;]=])
    adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
        "return CL_DrawCharacter( x, y, number, color, &cls.creditsFont, flags );"
        [=[extern int td_glyph( int, int, int, int, int, int, int, int );
	if( number >= 32 && number < 127 &&
		td_glyph( x, y, number, r, g, b, clgame.scrInfo.iWidth, clgame.scrInfo.iHeight ))
		return 8;
	return CL_DrawCharacter( x, y, number, color, &cls.creditsFont, flags );]=])
endif()
if(LAKESHARK_XASH_EXTENDED_PACKET_HISTORY)
    # Retain two full snapshots so a delayed acknowledgment can still name a delta base.
    set(packet_entries "( 2 * NUM_PACKET_ENTITIES )")
    adapt("${overlay}/sv_init.c" "${overlay}/sv_init.c"
        " * SV_UPDATE_BACKUP * NUM_PACKET_ENTITIES;" " * SV_UPDATE_BACKUP * ${packet_entries};")
    adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
        " * NUM_PACKET_ENTITIES;" " * ${packet_entries};")
    adapt("${overlay}/cl_frame.c" "${overlay}/cl_frame.c"
        "cls.num_client_entities - NUM_PACKET_ENTITIES" "cls.num_client_entities - ${packet_entries}")
endif()
adapt("${overlay}/cl_game.c" "${overlay}/cl_game.c"
    "\tclgame.entities = Mem_Calloc( clgame.mempool, sizeof( cl_entity_t ) * clgame.maxEntities );"
    [=[#ifdef LAKESHARK_XASH_DIAGNOSTICS
	if( clgame.maxEntities > 2 )
		ESP_LOGI( "xash_memory", "Client entities: %d x %zu bytes; PSRAM %zu free / %zu largest",
			clgame.maxEntities, sizeof( cl_entity_t ), heap_caps_get_free_size( MALLOC_CAP_SPIRAM ),
			heap_caps_get_largest_free_block( MALLOC_CAP_SPIRAM ));
#endif
	clgame.entities = Mem_Calloc( clgame.mempool, sizeof( cl_entity_t ) * clgame.maxEntities );]=])
adapt("${xash}/engine/common/host.c" "${overlay}/host.c" "#include \"common.h\""
    "#include \"common.h\"\n#include \"profile_esp32.h\"")
adapt("${overlay}/host.c" "${overlay}/host.c" "Host_ServerFrame (); // server frame"
    "XASH_PROFILE( PROFILE_SERVER, Host_ServerFrame () );")
adapt("${xash}/engine/server/sv_main.c" "${overlay}/sv_main.c" "#include \"common.h\""
    "#include \"common.h\"\n#include \"profile_esp32.h\"\n#include \"deathmatch_esp32.h\"")
adapt("${overlay}/sv_main.c" "${overlay}/sv_main.c" "\tSV_ReadPackets ();"
    "\tXASH_PROFILE( PROFILE_SERVER_READ, SV_ReadPackets () );")
adapt("${overlay}/sv_main.c" "${overlay}/sv_main.c" "\tif( !SV_RunGameFrame ()) return;"
    [=[	qboolean ran_frame;
	XASH_PROFILE( PROFILE_SERVER_SIMULATION, ran_frame = SV_RunGameFrame() );
	if( !ran_frame ) return;]=])
adapt("${overlay}/sv_main.c" "${overlay}/sv_main.c" "\tSV_SendClientMessages ();"
    "\txash_deathmatch_frame();\n\tXASH_PROFILE( PROFILE_SERVER_SEND, SV_SendClientMessages () );")
adapt("${overlay}/host.c" "${overlay}/host.c"
    "\thost.pureframetime = Platform_DoubleTime() - t1;"
    [=[	host.pureframetime = Platform_DoubleTime() - t1;
	// A late frame can bypass Xash's limiter. Allow FreeRTOS idle to run too.
	Platform_Sleep( 1 );]=])
adapt("${xash}/engine/client/titles.c" "${overlay}/titles.c"
    "#include \"common.h\"" "#include \"common.h\"\n#include \"platform.h\"")
adapt("${overlay}/titles.c" "${overlay}/titles.c"
    "\t\tlinenum++;" "\t\tif( ( ++linenum & 63 ) == 0 ) Platform_Sleep( 1 );")
adapt("${xash}/engine/client/console.c" "${overlay}/console.c"
    "if( host_developer.value >= DEV_EXTENDED && !cls.timedemo )"
    "if( con_notifytime.value > 0 && host_developer.value >= DEV_EXTENDED && !cls.timedemo )")
# In-game notify lines ignore developer. With con_notifytime 0 a line printed this
# frame still passes the age test and flashes for one frame. Keep chat input.
adapt("${overlay}/console.c" "${overlay}/console.c"
    "if( host.allow_console && !Con_BackgroundMapActive( ))"
    "if( host.allow_console && con_notifytime.value > 0 && !Con_BackgroundMapActive( ))")
adapt("${xash}/engine/common/system.c" "${overlay}/system.c"
    "#include \"common.h\"" "#include \"common.h\"\n#include \"xash_esp32.h\"")
adapt("${overlay}/system.c" "${overlay}/system.c"
    "\tSys_Quit( \"caught an error\" );"
    "\txash_recover_fatal();\n\tSys_Quit( \"caught an error\" );")
adapt("${overlay}/system.c" "${overlay}/system.c"
    "\tHost_ShutdownWithReason( reason );"
    "\txash_quit_to_library();\n\tHost_ShutdownWithReason( reason );")
adapt("${xash}/engine/client/sound/s_main.c" "${overlay}/s_main.c" "#include \"common.h\""
    "#include \"common.h\"\n#include \"profile_esp32.h\"")
adapt("${overlay}/s_main.c" "${overlay}/s_main.c" "\tS_StreamBackgroundTrack ();\n"
    "\tXASH_PROFILE( PROFILE_MUSIC, S_StreamBackgroundTrack () );\n")
adapt("${overlay}/s_main.c" "${overlay}/s_main.c" "\t\tS_PaintChannels( endtime );"
    "\t\tXASH_PROFILE( PROFILE_MIX, S_PaintChannels( endtime ) );")
# A frame longer than the mix-ahead lets playback pass the mixed region. Skip the
# played span instead of mixing it into slots the writer already passed.
adapt("${overlay}/s_main.c" "${overlay}/s_main.c" "\tsnd.soundtime = S_GetSoundtime();\n"
    "\tsnd.soundtime = S_GetSoundtime();\n\tif( snd.paintedtime < snd.soundtime )\n\t\tsnd.paintedtime = snd.soundtime;\n")
adapt("${xash}/engine/client/dll_int/cl_render.c" "${overlay}/cl_render.c"
    "uint\tmodelCRC = 0;" "uint32_t modelCRC = 0;")
adapt("${xash}/engine/client/parse/cl_parse.c" "${overlay}/cl_parse.c"
    "if( CRC32_MapFile( &cl.worldmapCRC, mapfile, cl.maxclients > 1 ))\n\t{"
    "uint32_t map_crc;\n\tif( CRC32_MapFile( &map_crc, mapfile, cl.maxclients > 1 ))\n\t{\n\t\tcl.worldmapCRC = map_crc;")
adapt("${overlay}/cl_parse.c" "${overlay}/cl_parse.c"
    "for( j = cl.last_incoming_sequence + 1; j < i; j++ )"
    "int first = cl.last_incoming_sequence + 1;\n\t\t/* Older packets address the same ring slots. */\n\t\tif( first < i - (CL_UPDATE_MASK + 1) ) first = i - (CL_UPDATE_MASK + 1);\n\t\tfor( j = first; j < i; j++ )")
adapt("${overlay}/cl_parse.c" "${overlay}/cl_parse.c"
    "\tif( !cls.changelevel && !cls.changedemo )\n\t\tCL_InitEdicts( cl.maxclients ); // re-arrange edicts"
    "\tCL_EnsureEdicts( cl.maxclients );")
# The high sentence-ID bank still indexes sentences.txt. VOX reserves '#' for literal words.
adapt("${overlay}/cl_parse.c" "${overlay}/cl_parse.c"
    [=["!#%i", sound + MAX_SOUNDS_NONSENTENCE]=] [=["!%i", sound + MAX_SOUNDS_NONSENTENCE]=])
# The local server already marked missing files with a -1 size. Skip the
# download-cache and search-path probes for every precached resource.
adapt("${overlay}/cl_parse.c" "${overlay}/cl_parse.c" "\t\t\tif( !CL_HasResourceFile( p, filepath ))"
    "\t\t\tif( Host_IsLocalClient() ? p->nDownloadSize < 0 : !CL_HasResourceFile( p, filepath ))")
# XASH_LOW_MEMORY=2 makes MAX_QPATH 32. "sound/" plus a 26..31 character name was
# truncated, the file check failed and the sound was dropped as missing.
adapt("${overlay}/cl_parse.c" "${overlay}/cl_parse.c"
    "\t\tchar filepath[MAX_QPATH];\n\n\t\tswitch( p->type )"
    "\t\tstring filepath;\n\n\t\tswitch( p->type )")
adapt("${overlay}/cl_parse.c" "${overlay}/cl_parse.c" "#include \"client.h\""
    "#include \"client.h\"\n\nvoid CL_EnsureEdicts( int maxclients );")
adapt("${xash}/engine/client/input/input.c" "${overlay}/input.c"
    "void Host_InputFrame( void )\n{"
    "void xash_input_frame( void );\nvoid Host_InputFrame( void )\n{\n\txash_input_frame();")
adapt("${overlay}/input.c" "${overlay}/input.c"
    "static void IN_CollectInput( float *forward, float *side, float *pitch, float *yaw, qboolean includeMouse )"
    "void xash_consume_look( float *pitch, float *yaw );\nstatic void IN_CollectInput( float *forward, float *side, float *pitch, float *yaw, qboolean includeMouse )")
adapt("${overlay}/input.c" "${overlay}/input.c"
    "\tTouch_GetMove( forward, side, pitch, yaw );"
    "\tTouch_GetMove( forward, side, pitch, yaw );\n\txash_consume_look( pitch, yaw );")
adapt("${xash}/engine/client/input/in_keys.c" "${overlay}/in_keys.c"
    "K_X_BUTTON,            \"+reload\"" "K_X_BUTTON,            \"+attack\"")
adapt("${overlay}/in_keys.c" "${overlay}/in_keys.c"
    "K_Y_BUTTON,            \"impulse 100\"" "K_Y_BUTTON,            \"+reload\"")
adapt("${overlay}/in_keys.c" "${overlay}/in_keys.c"
    "K_LSTICK,              \"+speed\"" "K_LSTICK,              \"+duck\"")
file(READ "${xash}/engine/common/soundlib/snd_utils.c" sound_utils)
set(mp3 "$ENV{LAKESHARK_MINIMP3_DIR}")
set(disabled_formats "Ogg")
if(mp3 STREQUAL "")
    set(disabled_formats "MPG|Ogg")
endif()
string(REGEX REPLACE "[^\n]*(Sound_Load(${disabled_formats})|Stream_Open(${disabled_formats}))[^\n]*\n" ""
    sound_utils "${sound_utils}")
file(WRITE "${overlay}/snd_utils.c" "${sound_utils}")

idf_build_get_property(python PYTHON)
set(world_trace_generator "${CMAKE_CURRENT_LIST_DIR}/../../compile_world_trace.py")
set(world_trace_source "${xash}/engine/server/sv_world.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${world_trace_generator}" "${world_trace_source}")
execute_process(COMMAND "${python}" "${world_trace_generator}" "${world_trace_source}" "${overlay}/sv_world.c"
    RESULT_VARIABLE world_trace_status)
if(NOT world_trace_status EQUAL 0)
    message(FATAL_ERROR "Unable to adapt the Xash world collision cache")
endif()
file(GLOB host_sources
    "${xash}/engine/common/*.c" "${xash}/engine/common/http/*.c"
    "${xash}/engine/common/imagelib/*.c" "${xash}/engine/common/soundlib/*.c"
    "${xash}/engine/server/*.c" "${xash}/public/*.c")
list(REMOVE_ITEM host_sources "${xash}/engine/common/whereami.c"
    "${xash}/engine/common/imagelib/img_png.c" "${xash}/engine/common/sys_con.c"
    "${xash}/engine/common/host.c" "${xash}/engine/common/system.c"
    "${xash}/engine/server/sv_init.c" "${xash}/engine/server/sv_main.c" "${xash}/engine/server/sv_save.c"
    "${xash}/engine/common/net_chan.c"
    "${xash}/engine/common/soundlib/snd_utils.c" "${world_trace_source}")
list(APPEND host_sources "${overlay}/sv_world.c")
# SinCos takes and returns floats but called double sin/cos, soft-float on the P4
# (AngleVectors, entity matrices, bone setup). The overlay header shadows the
# original on the include path; public/*.c are compiled from copies so their
# same-directory include also finds it.
adapt("${xash}/public/xash3d_mathlib.h" "${overlay}/xash3d_mathlib.h"
    "\t*sine = sin( radians );\n\t*cosine = cos( radians );"
    "\t*sine = sinf( radians );\n\t*cosine = cosf( radians );")
# Vector lengths and normals: sqrt of a float in double. sqrtf equals
# (float)sqrt exactly for float arguments; the length macros become float.
adapt("${overlay}/xash3d_mathlib.h" "${overlay}/xash3d_mathlib.h"
    "#define VectorLength(a) ( sqrt( DotProduct( a, a )))"
    "#define VectorLength(a) ( sqrtf( DotProduct( a, a )))")
adapt("${overlay}/xash3d_mathlib.h" "${overlay}/xash3d_mathlib.h"
    "#define VectorDistance(a, b) (sqrt( VectorDistance2( a, b )))"
    "#define VectorDistance(a, b) (sqrtf( VectorDistance2( a, b )))")
adapt("${overlay}/xash3d_mathlib.h" "${overlay}/xash3d_mathlib.h"
    "#define VectorNormalize( v ) { float ilength = (float)sqrt(DotProduct((v), (v)));"
    "#define VectorNormalize( v ) { float ilength = sqrtf(DotProduct((v), (v)));")
adapt("${overlay}/xash3d_mathlib.h" "${overlay}/xash3d_mathlib.h"
    "#define VectorNormalize2( v, dest ) {float ilength = (float)sqrt(DotProduct((v),(v)));"
    "#define VectorNormalize2( v, dest ) {float ilength = sqrtf(DotProduct((v),(v)));")
file(GLOB public_sources "${xash}/public/*.c")
list(REMOVE_ITEM host_sources ${public_sources})
file(COPY ${public_sources} DESTINATION "${overlay}/public_src")
foreach(source IN LISTS public_sources)
    get_filename_component(name "${source}" NAME)
    list(APPEND host_sources "${overlay}/public_src/${name}")
endforeach()
# Pushers (trains, doors, platforms) ran a full position trace for every pushable
# edict before the cheap bounds test that skips almost all of them. Non-client
# traces have no side effects, so test bounds first. Clients keep the original
# order because the trace also refreshes their ducking hull.
set(push_block "\t\tpusher->v.solid = SOLID_NOT;\n\t\tblock = SV_TestEntityPosition( check, pusher );\n\t\tpusher->v.solid = oldsolid;\n\t\tif( block ) continue;\n\n\t\t// if the entity is standing on the pusher, it will definately be moved\n")
adapt("${xash}/engine/server/sv_phys.c" "${overlay}/sv_phys.c"
    "${push_block}\t\tif( !( FBitSet( check->v.flags, FL_ONGROUND ) && check->v.groundentity == pusher ))"
    [=[		if( !FBitSet( check->v.flags, FL_CLIENT|FL_FAKECLIENT )
		 && !( FBitSet( check->v.flags, FL_ONGROUND ) && check->v.groundentity == pusher )
		 && ( check->v.absmin[0] >= maxs[0] || check->v.absmin[1] >= maxs[1] || check->v.absmin[2] >= maxs[2]
		 || check->v.absmax[0] <= mins[0] || check->v.absmax[1] <= mins[1] || check->v.absmax[2] <= mins[2] ))
			continue;

		pusher->v.solid = SOLID_NOT;
		block = SV_TestEntityPosition( check, pusher );
		pusher->v.solid = oldsolid;
		if( block ) continue;

		// if the entity is standing on the pusher, it will definately be moved
		if( !( FBitSet( check->v.flags, FL_ONGROUND ) && check->v.groundentity == pusher ))]=])
adapt("${overlay}/sv_phys.c" "${overlay}/sv_phys.c"
    "${push_block}\t\tif( !(( check->v.flags & FL_ONGROUND ) && check->v.groundentity == pusher ))"
    [=[		if( !FBitSet( check->v.flags, FL_CLIENT|FL_FAKECLIENT )
		 && !( FBitSet( check->v.flags, FL_ONGROUND ) && check->v.groundentity == pusher )
		 && ( check->v.absmin[0] >= pusher->v.absmax[0] || check->v.absmin[1] >= pusher->v.absmax[1]
		 || check->v.absmin[2] >= pusher->v.absmax[2] || check->v.absmax[0] <= pusher->v.absmin[0]
		 || check->v.absmax[1] <= pusher->v.absmin[1] || check->v.absmax[2] <= pusher->v.absmin[2] ))
			continue;

		pusher->v.solid = SOLID_NOT;
		block = SV_TestEntityPosition( check, pusher );
		pusher->v.solid = oldsolid;
		if( block ) continue;

		// if the entity is standing on the pusher, it will definately be moved
		if( !(( check->v.flags & FL_ONGROUND ) && check->v.groundentity == pusher ))]=])
list(REMOVE_ITEM host_sources "${xash}/engine/server/sv_phys.c")
list(APPEND host_sources "${overlay}/sv_phys.c")
# Client prediction traces every brush entity in the snapshot, near or far, with a
# full clip-hull walk. A brush entity's clip hulls lie inside its model bounds
# grown by the player hull, so skipping those the swept box cannot touch leaves
# every trace result unchanged. The world, studio models and custom solids are
# always traced.
adapt("${xash}/engine/common/pm_trace.c" "${overlay}/pm_trace.c" "\ttrace_total.ent = -1;\n"
    [=[	trace_total.ent = -1;

	vec3_t sweep_mins, sweep_maxs;
	for( int k = 0; k < 3; k++ )
	{
		sweep_mins[k] = Q_min( start[k], end[k] ) + host.player_mins[pmove->usehull][k] - 4.0f;
		sweep_maxs[k] = Q_max( start[k], end[k] ) + host.player_maxs[pmove->usehull][k] + 4.0f;
	}
]=])
adapt("${overlay}/pm_trace.c" "${overlay}/pm_trace.c"
    "\t\tif(( flags & PM_CUSTOM_IGNORE ) && pe->solid == SOLID_CUSTOM )\n\t\t\tcontinue;\n\n\t\thullcount = 1;"
    [=[		if(( flags & PM_CUSTOM_IGNORE ) && pe->solid == SOLID_CUSTOM )
			continue;

		if( i != 0 && pe->model && pe->model->type == mod_brush && pe->solid != SOLID_CUSTOM )
		{
			vec3_t ent_mins, ent_maxs;
			if( !VectorIsNull( pe->angles ))
			{
				float radius = 0.0f;
				for( int k = 0; k < 3; k++ )
					radius = Q_max( radius, Q_max( fabsf( pe->model->mins[k] ), fabsf( pe->model->maxs[k] )));
				radius *= 1.7321f;
				for( int k = 0; k < 3; k++ )
				{
					ent_mins[k] = pe->origin[k] - radius;
					ent_maxs[k] = pe->origin[k] + radius;
				}
			}
			else
			{
				VectorAdd( pe->origin, pe->model->mins, ent_mins );
				VectorAdd( pe->origin, pe->model->maxs, ent_maxs );
			}
			if( !BoundsIntersect( sweep_mins, sweep_maxs, ent_mins, ent_maxs ))
			{
				XASH_PM_COUNT( xash_pm_skipped );
				continue;
			}
		}

		hullcount = 1;]=])
# Diagnostic counters for the client prediction profile.
adapt("${overlay}/pm_trace.c" "${overlay}/pm_trace.c" "#include \"world.h\""
    [=[#include "world.h"
#ifdef LAKESHARK_XASH_DIAGNOSTICS
unsigned xash_pm_skipped, xash_pm_brush, xash_pm_hitbox;
#define XASH_PM_COUNT( counter ) ( ++counter )
#else
#define XASH_PM_COUNT( counter ) ((void)0)
#endif]=])
adapt("${overlay}/pm_trace.c" "${overlay}/pm_trace.c" "hull = PM_HullForBsp( pe, pmove, offset );"
    "hull = PM_HullForBsp( pe, pmove, offset ); XASH_PM_COUNT( xash_pm_brush );")
adapt("${overlay}/pm_trace.c" "${overlay}/pm_trace.c" "hull = PM_HullForStudio( pe, pmove, &hullcount );"
    "hull = PM_HullForStudio( pe, pmove, &hullcount ); XASH_PM_COUNT( xash_pm_hitbox );")
list(REMOVE_ITEM host_sources "${xash}/engine/common/pm_trace.c")
list(APPEND host_sources "${overlay}/pm_trace.c")
# The sound cache holds most free PSRAM once a map has played for a while. Let any
# engine allocation evict idle sounds instead of ending the game out of memory.
adapt("${xash}/engine/common/zone.c" "${overlay}/zone.c"
    "#define Q_malloc malloc\n#define Q_free free\n#define Q_realloc realloc"
    "#include \"xash_esp32.h\"\n#define Q_malloc xash_engine_malloc\n#define Q_free free\n#define Q_realloc xash_engine_realloc")
list(REMOVE_ITEM host_sources "${xash}/engine/common/zone.c")
list(APPEND host_sources "${overlay}/zone.c")
if(LAKESHARK_XASH_DIAGNOSTICS)
    # Server trace counts and time, and studio hitbox bone setups, for the physics report.
    adapt("${overlay}/sv_world.c" "${overlay}/sv_world.c"
        "trace_t SV_Move( const vec3_t start, vec3_t mins, vec3_t maxs, const vec3_t end, int type, edict_t *e, qboolean monsterclip )\n{"
        "static trace_t SV_MoveUntimed( const vec3_t start, vec3_t mins, vec3_t maxs, const vec3_t end, int type, edict_t *e, qboolean monsterclip )\n{")
    file(APPEND "${overlay}/sv_world.c" [=[

#include "esp_timer.h"
unsigned xash_sv_moves;
uint32_t xash_sv_move_us;
extern int xash_phys_profile;
trace_t SV_Move( const vec3_t start, vec3_t mins, vec3_t maxs, const vec3_t end, int type, edict_t *e, qboolean monsterclip )
{
	if( !xash_phys_profile )
		return SV_MoveUntimed( start, mins, maxs, end, type, e, monsterclip );
	const int64_t begin = esp_timer_get_time();
	trace_t trace = SV_MoveUntimed( start, mins, maxs, end, type, e, monsterclip );
	xash_sv_move_us += (uint32_t)( esp_timer_get_time() - begin );
	xash_sv_moves++;
	return trace;
}
]=])
    adapt("${xash}/engine/common/mod_studio.c" "${overlay}/mod_studio.c" "#include \"studio.h\""
        "#include \"studio.h\"\n#include \"esp_timer.h\"\nunsigned xash_hull_bones;\nuint32_t xash_hull_bones_us;")
    adapt("${overlay}/mod_studio.c" "${overlay}/mod_studio.c"
        "\tpBlendAPI->SV_StudioSetupBones( model, frame, sequence, angles2, origin, pcontroller, pblending, -1, pEdict );"
        "\t{\n\t\tconst int64_t begin = esp_timer_get_time();\n\t\tpBlendAPI->SV_StudioSetupBones( model, frame, sequence, angles2, origin, pcontroller, pblending, -1, pEdict );\n\t\txash_hull_bones_us += (uint32_t)( esp_timer_get_time() - begin );\n\t\txash_hull_bones++;\n\t}")
    list(REMOVE_ITEM host_sources "${xash}/engine/common/mod_studio.c")
    list(APPEND host_sources "${overlay}/mod_studio.c")
    # Per-edict server physics timing: logs the costliest entities every 50 frames.
    adapt("${overlay}/sv_phys.c" "${overlay}/sv_phys.c" "#include \"ref_common.h\""
        [=[#include "ref_common.h"
#include "esp_log.h"
#include "esp_timer.h"
static uint32_t phys_us[2048];
static uint32_t phys_think_us[sizeof( phys_us ) / sizeof( *phys_us )];
static uint32_t phys_frames, phys_start_us, phys_check_us;
static int phys_current = -1;
// Per-entity timing costs two timer reads per entity; UART 'e' turns it on.
int xash_phys_profile;
static void SV_PhysicsReport( void )
{
	if( ++phys_frames < 50 ) return;
	const int count = sizeof( phys_us ) / sizeof( *phys_us );
	uint32_t total = 0, think = 0;
	for( int i = 0; i < count; i++ ) { total += phys_us[i]; think += phys_think_us[i]; }
	ESP_LOGI( "xash_phys", "frames=%u ents=%d us/frame total=%u think=%u startframe=%u checkall=%u",
		(unsigned)phys_frames, svgame.numEntities, (unsigned)( total / phys_frames ),
		(unsigned)( think / phys_frames ), (unsigned)( phys_start_us / phys_frames ),
		(unsigned)( phys_check_us / phys_frames ));
	{
		extern unsigned xash_sv_moves, xash_hull_bones;
		extern uint32_t xash_sv_move_us, xash_hull_bones_us;
		ESP_LOGI( "xash_phys", "per frame: traces=%u trace_us=%u hitbox_bones=%u bones_us=%u",
			xash_sv_moves / phys_frames, (unsigned)( xash_sv_move_us / phys_frames ),
			xash_hull_bones / phys_frames, (unsigned)( xash_hull_bones_us / phys_frames ));
		xash_sv_moves = xash_hull_bones = 0;
		xash_sv_move_us = xash_hull_bones_us = 0;
	}
	for( int rank = 0; rank < 8; rank++ )
	{
		int best = -1;
		for( int i = 0; i < count && i < svgame.numEntities; i++ )
			if( phys_us[i] && ( best < 0 || phys_us[i] > phys_us[best] )) best = i;
		if( best < 0 ) break;
		edict_t *ent = SV_EdictNum( best );
		ESP_LOGI( "xash_phys", "  #%d %s movetype=%d solid=%d us/frame=%u think=%u", best,
			ent->free ? "(free)" : SV_GetString( ent->v.classname ), ent->v.movetype, ent->v.solid,
			(unsigned)( phys_us[best] / phys_frames ), (unsigned)( phys_think_us[best] / phys_frames ));
		phys_us[best] = 0;
	}
	memset( phys_us, 0, sizeof( phys_us ));
	memset( phys_think_us, 0, sizeof( phys_think_us ));
	phys_frames = phys_start_us = phys_check_us = 0;
}]=])
    adapt("${overlay}/sv_phys.c" "${overlay}/sv_phys.c" "\tsvgame.dllFuncs.pfnThink( ent );"
        [=[	{
		const int64_t think_start = xash_phys_profile ? esp_timer_get_time() : 0;
		svgame.dllFuncs.pfnThink( ent );
		if( xash_phys_profile && phys_current >= 0 ) phys_think_us[phys_current] += (uint32_t)( esp_timer_get_time() - think_start );
	}]=])
    adapt("${overlay}/sv_phys.c" "${overlay}/sv_phys.c" "\tSV_CheckAllEnts ();\n"
        "\tint64_t phys_mark = esp_timer_get_time();\n\tSV_CheckAllEnts ();\n\tphys_check_us += (uint32_t)( esp_timer_get_time() - phys_mark );\n")
    adapt("${overlay}/sv_phys.c" "${overlay}/sv_phys.c" "\tsvgame.dllFuncs.pfnStartFrame();\n"
        "\tphys_mark = esp_timer_get_time();\n\tsvgame.dllFuncs.pfnStartFrame();\n\tphys_start_us += (uint32_t)( esp_timer_get_time() - phys_mark );\n")
    adapt("${overlay}/sv_phys.c" "${overlay}/sv_phys.c" "\t\tSV_Physics_Entity( ent );\n\t}"
        [=[		if( !xash_phys_profile )
		{
			SV_Physics_Entity( ent );
			continue;
		}
		const int64_t entity_start = esp_timer_get_time();
		phys_current = i < (int)( sizeof( phys_us ) / sizeof( *phys_us )) ? i : -1;
		SV_Physics_Entity( ent );
		if( phys_current >= 0 ) phys_us[i] += (uint32_t)( esp_timer_get_time() - entity_start );
		phys_current = -1;
	}
	if( xash_phys_profile ) SV_PhysicsReport();]=])
endif()
set(bmodel_source "${xash}/engine/common/mod_bmodel.c")
set(model_source "${xash}/engine/common/model.c")
if(LAKESHARK_XASH_PACK_BSP)
    set(bsp_generator "${CMAKE_CURRENT_LIST_DIR}/../../compile_bsp_loader.py")
    set(bsp_inputs "${xash}/engine/common/model.c" "${xash}/engine/common/mod_bmodel.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${bsp_generator}" ${bsp_inputs})
    execute_process(COMMAND "${python}" "${bsp_generator}" "${xash}/engine/common" "${overlay}" --stream
        RESULT_VARIABLE bsp_status)
    if(NOT bsp_status EQUAL 0)
        message(FATAL_ERROR "Unable to adapt the Xash BSP loader")
    endif()
    set(model_source "${overlay}/model.c")
    set(bmodel_source "${overlay}/mod_bmodel.c")
endif()
adapt("${model_source}" "${overlay}/model.c"
    "\tMod_PurgeStudioCache();"
    [=[	Mod_PurgeStudioCache();
	// On a local server, release the old map's unused models before the new
	// world and its precache have to share the same PSRAM heap.
	if( preload ) Mod_FreeUnused();
	// Drop the microSD sector cache before the new world allocates, so it never
	// sits under the level's long-lived blocks (video re-allows it once active).
	{
		void waveshare_p4_sd_cache_allow( _Bool allowed );
		waveshare_p4_sd_cache_allow( 0 );
	}]=])
list(REMOVE_ITEM host_sources "${xash}/engine/common/model.c")
list(APPEND host_sources "${overlay}/model.c")
adapt("${bmodel_source}" "${overlay}/mod_bmodel.c"
    "\tmextrasurf_t *info = Mem_Calloc( mod->mempool, bmod->numsurfaces * sizeof( mextrasurf_t ));"
    "\tconst size_t surfaces_per_block = 128;\n\tmextrasurf_t *info = NULL;")
adapt("${overlay}/mod_bmodel.c" "${overlay}/mod_bmodel.c"
    "\tfor( int i = 0; i < bmod->numsurfaces; i++, out++, info++ )\n\t{"
    [=[	for( int i = 0; i < bmod->numsurfaces; i++, out++ )
	{
		// Surface extras are only accessed through each surface's info pointer.
		// Keep them on the model pool without requiring a single large heap block.
		if( i % surfaces_per_block == 0 )
		{
			const size_t count = Q_min( surfaces_per_block, bmod->numsurfaces - i );
			info = Mem_Calloc( mod->mempool, count * sizeof( *info ));
		}
		else ++info;
]=])
if(LAKESHARK_XASH_TDISPLAY)
    # The software renderer never reads the extra fullbright texture. Its
    # only use of fb_texturenum is to free it when unloading the level.
    adapt("${overlay}/mod_bmodel.c" "${overlay}/mod_bmodel.c"
        "// Check for luma texture" "return; // base texture already uploaded")
endif()
set(preflight_generator "${CMAKE_CURRENT_LIST_DIR}/../../compile_map_preflight.py")
set(server_game_source "${xash}/engine/server/sv_game.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${preflight_generator}"
    "${xash}/engine/common/mod_bmodel.c" "${server_game_source}")
execute_process(COMMAND "${python}" "${preflight_generator}" "${overlay}/mod_bmodel.c" "${server_game_source}"
    "${overlay}/mod_bmodel.c" "${overlay}/sv_game.c" RESULT_VARIABLE preflight_status)
if(NOT preflight_status EQUAL 0)
    message(FATAL_ERROR "Unable to adapt Xash map validation")
endif()
list(REMOVE_ITEM host_sources "${xash}/engine/common/mod_bmodel.c" "${server_game_source}")
list(APPEND host_sources "${overlay}/mod_bmodel.c" "${overlay}/sv_game.c")
# The game DLL walks every edict slot up to gpGlobals->maxEntities (monster Look
# via UTIL_EntitiesInBox, UTIL_MonstersInSphere): 900 slots in PSRAM per call.
# Slots at or above svgame.numEntities are never used, so keep maxEntities just
# past it. The 128 margin keeps the deathmatch capacity check's answer unchanged.
set(edict_bound "svgame.globals->maxEntities = Q_min( GI->max_edicts, svgame.numEntities + 128 );")
adapt("${overlay}/sv_game.c" "${overlay}/sv_game.c" "\tsvgame.numEntities++;\n\te = SV_EdictNum( i );"
    "\tsvgame.numEntities++;\n\t${edict_bound}\n\te = SV_EdictNum( i );")
adapt("${overlay}/sv_game.c" "${overlay}/sv_game.c" "\tsvgame.numEntities = svs.maxclients + 1; // clients + world\n"
    "\tsvgame.numEntities = svs.maxclients + 1; // clients + world\n\tif( svgame.globals ) ${edict_bound}\n")
# Game code calls FindEntityByString every frame (targets, beams). Reuse the last
# field descriptor instead of strcmp-scanning the entvars table each call, and
# check the first character before calling strcmp for every edict.
adapt("${overlay}/sv_game.c" "${overlay}/sv_game.c"
    "\tfor( int i = 0; i < ARRAYSIZE( gEntvarsDescription ); i++ )\n\t{\n\t\tif( !Q_strcmp( pszField, gEntvarsDescription[i].fieldName ))\n\t\t{\n\t\t\tdesc = &gEntvarsDescription[i];\n\t\t\tbreak;\n\t\t}\n\t}\n\n\tif( desc == NULL )\n\t{\n\t\tCon_Printf( S_ERROR \"FindEntityByString"
    "\tstatic const TYPEDESCRIPTION *last_desc;\n\tif( last_desc && !Q_strcmp( pszField, last_desc->fieldName ))\n\t\tdesc = last_desc;\n\tfor( int i = 0; !desc && i < ARRAYSIZE( gEntvarsDescription ); i++ )\n\t{\n\t\tif( !Q_strcmp( pszField, gEntvarsDescription[i].fieldName ))\n\t\t{\n\t\t\tdesc = last_desc = &gEntvarsDescription[i];\n\t\t\tbreak;\n\t\t}\n\t}\n\n\tif( desc == NULL )\n\t{\n\t\tCon_Printf( S_ERROR \"FindEntityByString")
adapt("${overlay}/sv_game.c" "${overlay}/sv_game.c"
    "\t\t\t\tif( !Q_strcmp( t, pszValue ))\n\t\t\t\t\treturn ed;"
    "\t\t\t\tif( t[0] == pszValue[0] && !Q_strcmp( t, pszValue ))\n\t\t\t\t\treturn ed;")
file(GLOB_RECURSE client_sources "${xash}/engine/client/*.c")
list(FILTER client_sources EXCLUDE REGEX "/(voice|snd_mp3|snd_ogg_opus|snd_ogg_vorbis|ogg_filestream)\\.c$")
set(tent_generator "${CMAKE_CURRENT_LIST_DIR}/../../compile_tent_pool.py")
set(tent_source "${xash}/engine/client/cl_tent.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${tent_generator}" "${tent_source}")
execute_process(COMMAND "${python}" "${tent_generator}" "${tent_source}" "${overlay}/cl_tent.c" --lazy
    RESULT_VARIABLE tent_status)
if(NOT tent_status EQUAL 0)
    message(FATAL_ERROR "Unable to adapt the Xash temporary entity pool")
endif()
list(REMOVE_ITEM client_sources "${xash}/engine/client/cl_main.c" "${xash}/engine/client/titles.c"
    "${xash}/engine/client/console.c"
    "${xash}/engine/client/input/input.c" "${xash}/engine/client/input/in_keys.c"
    "${xash}/engine/client/sound/s_main.c" "${tent_source}")
list(REMOVE_ITEM client_sources "${xash}/engine/client/dll_int/cl_render.c")
list(REMOVE_ITEM client_sources "${xash}/engine/client/dll_int/cl_game.c")
list(REMOVE_ITEM client_sources "${xash}/engine/client/cl_frame.c")
list(REMOVE_ITEM client_sources "${xash}/engine/client/parse/cl_parse.c")
list(APPEND client_sources "${overlay}/cl_main.c" "${overlay}/cl_render.c" "${overlay}/cl_parse.c"
    "${overlay}/console.c"
    "${overlay}/input.c" "${overlay}/in_keys.c" "${overlay}/s_main.c" "${overlay}/titles.c"
    "${overlay}/cl_game.c" "${overlay}/cl_frame.c" "${overlay}/cl_tent.c")
if(LAKESHARK_XASH_DIAGNOSTICS)
    # Count predicted commands and client player-move calls for the frame profile.
    adapt("${xash}/engine/client/dll_int/cl_pmove.c" "${overlay}/cl_pmove.c" "#include \"studio.h\""
        "#include \"studio.h\"\nunsigned xash_predicted_commands, xash_client_player_moves;")
    adapt("${overlay}/cl_pmove.c" "${overlay}/cl_pmove.c"
        "\t\tCL_RunUsercmd( from, to, &to_cmd->cmd, runfuncs, &time, current_command );"
        "\t\txash_predicted_commands++;\n\t\tCL_RunUsercmd( from, to, &to_cmd->cmd, runfuncs, &time, current_command );")
    adapt("${overlay}/cl_pmove.c" "${overlay}/cl_pmove.c"
        "\t\tclgame.dllFuncs.pfnPlayerMove( clgame.pmove, false );"
        "\t\txash_client_player_moves++;\n\t\tclgame.dllFuncs.pfnPlayerMove( clgame.pmove, false );")
    list(REMOVE_ITEM client_sources "${xash}/engine/client/dll_int/cl_pmove.c")
    list(APPEND client_sources "${overlay}/cl_pmove.c")
endif()
set(audio_source "${xash}/engine/platform/stub/s_stub.c")
if("$ENV{LAKESHARK_XASH_AUDIO}" STREQUAL "ON")
    if(LAKESHARK_XASH_DIAGNOSTICS)
        set(vox_source "${xash}/engine/client/sound/s_vox.c")
        adapt("${vox_source}" "${overlay}/s_vox.c" [=[	ch->word_index = 0;
	VOX_LoadWord( ch );]=] [=[	ch->word_index = 0;
	VOX_LoadWord( ch );
	// Emit one result at sentence start, after the first WAV load.
	if( j && ch->words[0].sfx && Q_isdigit( pszin ) )
		Con_Printf( "NPC sentence %s first word %s (%s)\n", pszin, ch->words[0].sfx->name,
			FBitSet( ch->flags, FL_CHAN_SENTENCE_FINISHED ) ? "missing" : "loaded" );]=])
        list(REMOVE_ITEM client_sources "${vox_source}")
        list(APPEND client_sources "${overlay}/s_vox.c")
    endif()
    set(audio_source "sound_esp32.c")
    set(audio_requirements waveshare_p4_audio)
    adapt("${xash}/engine/client/sound.h" "${overlay}/sound.h"
        "#define SOUND_DMA_SPEED SOUND_44k" "#define SOUND_DMA_SPEED SOUND_22k")
    adapt("${xash}/engine/client/soundlib/snd_main.c" "${overlay}/snd_main.c"
        "\n/*\n================\nFS_LoadSound"
        [=[
wavdata_t *xash_load_pcm_wav( const char *path, qboolean *legacy );

static wavdata_t *LoadSoundFile( const char *path, const loadwavfmt_t *format )
{
	if( !Q_stricmp( format->ext, "wav" ) )
	{
		qboolean legacy;
		wavdata_t *result = xash_load_pcm_wav( path, &legacy );
		if( !legacy ) return result;
	}
	fs_offset_t size = 0;
	byte *data = FS_LoadFile( path, &size, false );
	qboolean loaded = data && size > 0 && format->loadfunc( path, data, size );
	if( data ) Mem_Free( data );
	return loaded ? SoundPack() : NULL;
}

/*
================
FS_LoadSound]=])
    adapt("${overlay}/snd_main.c" "${overlay}/snd_main.c"
        [=[			qboolean success = false;
			fs_offset_t filesize = 0;
			string path;

			Q_snprintf( path, sizeof( path ), DEFAULT_SOUNDPATH "%s.%s", loadname, format->ext );

			byte *f = FS_LoadFile( path, &filesize, false );
			if( f && filesize > 0 )
			{
				success = format->loadfunc( path, f, filesize );
				Mem_Free( f ); // release buffer
			}

			if( success )
				return SoundPack(); // loaded

			Q_snprintf( path, sizeof( path ), "%s.%s", loadname, format->ext );
			f = FS_LoadFile( path, &filesize, false );
			if( f && filesize > 0 )
			{
				success = format->loadfunc( path, f, filesize );
				Mem_Free( f ); // release buffer
			}

			if( success )
				return SoundPack();]=]
        [=[			string path;
			Q_snprintf( path, sizeof( path ), DEFAULT_SOUNDPATH "%s.%s", loadname, format->ext );
			wavdata_t *result = LoadSoundFile( path, format );
			if( result ) return result;

			Q_snprintf( path, sizeof( path ), "%s.%s", loadname, format->ext );
			result = LoadSoundFile( path, format );
			if( result ) return result;]=])
    # Load WAVs when first played. The retail maps can register hundreds at once.
    adapt("${xash}/engine/client/sound/s_load.c" "${overlay}/s_load.c"
        "\t// load everything in\n\tfor( i = 0, sfx = s_knownSfx; i < s_numSfx; i++, sfx++ )\n\t{\n\t\tif( !sfx->name[0] )\n\t\t\tcontinue;\n\t\tS_LoadSound( sfx );\n\t}\n"
        "")
    adapt("${overlay}/s_load.c" "${overlay}/s_load.c"
        "uint samples = SOUND_DMA_SPEED;\n\tuint channels = 1;\n\tuint width = 2;"
        "uint samples = SOUND_11k;\n\tuint channels = 1;\n\tuint width = 1;")
    adapt("${overlay}/s_load.c" "${overlay}/s_load.c"
        "sc->rate = SOUND_DMA_SPEED;" "sc->rate = SOUND_11k;")
    adapt("${overlay}/s_load.c" "${overlay}/s_load.c"
        "#include \"sound.h\"" "#include \"sound.h\"\n#include \"esp_heap_caps.h\"")
    adapt("${xash}/engine/client/sound/s_dsp.c" "${overlay}/s_dsp.c"
        "#include \"sound.h\""
        "#include \"sound.h\"\n#include \"esp_heap_caps.h\"\n\nvoid xash_trim_pcm_cache( size_t required );")
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        "Mem_Free( dly->lpdelayline );" "heap_caps_free( dly->lpdelayline );")
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        "\tcur->lpdelayline = (int *)Mem_Calloc( sndpool, cur->cdelaysamplesmax * sizeof( int ));"
        [=[	// Mono delay writes clipped samples or averages of clipped samples.
	const size_t sample_bytes = cur == &monodly ? sizeof( int16_t ) : sizeof( int );
	const size_t bytes = cur->cdelaysamplesmax * sample_bytes;
	xash_trim_pcm_cache( bytes );
	cur->lpdelayline = heap_caps_calloc( cur->cdelaysamplesmax, sample_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT );
	if( !cur->lpdelayline )
	{
		Con_Printf( S_WARN "Room DSP delay unavailable (%zu bytes)\n", bytes );
		return;
	}]=])
    # The mono line is cleared on each preset change, so allocate the current delay length.
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        "\t\t\tif( !dly->lpdelayline )\n\t\t\t\tDLY_Init( dly, MAX_MONO_DELAY );"
        "\t\t\tif( !dly->lpdelayline || (size_t)dly->delaysamples >= dly->cdelaysamplesmax )\n\t\t\t\tDLY_Init( dly, delay );")
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        "memset( dly->lpdelayline, 0, dly->cdelaysamplesmax * sizeof( int ) );"
        "memset( dly->lpdelayline, 0, dly->cdelaysamplesmax * sizeof( int16_t ) );")
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        [=[	dly_t *dly = &monodly;

	if( !dly->lpdelayline || !count )
		return; // inactive

	for( ; count; count--, paint++ )
	{
		int delay = dly->lpdelayline[dly->idelayoutput];]=]
        [=[	dly_t *dly = &monodly;
	int16_t *samples = (int16_t *)dly->lpdelayline;

	if( !samples || !count )
		return; // inactive

	for( ; count; count--, paint++ )
	{
		int delay = samples[dly->idelayoutput];]=])
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        "dly->lpdelayline[dly->idelayinput] = val;\n\n\t\t\tval >>= 2;"
        "samples[dly->idelayinput] = val;\n\n\t\t\tval >>= 2;")
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        "dly->lpdelayline[dly->idelayinput] = 0;\n\t\t\tdly->lp0 = dly->lp1 = dly->lp2 = 0;"
        "samples[dly->idelayinput] = 0;\n\t\t\tdly->lp0 = dly->lp1 = dly->lp2 = 0;")
    adapt("${overlay}/s_dsp.c" "${overlay}/s_dsp.c"
        "\t\t\tRVB_SetUpDly( dly2, delay * 0.71f, 700 );"
        [=[			RVB_SetUpDly( dly2, delay * 0.71f, 700 );
			if( !dly1->lpdelayline || !dly2->lpdelayline )
			{
				DLY_Free( dly1 );
				DLY_Free( dly2 );
			}]=])
    file(APPEND "${overlay}/s_load.c" [=[

qboolean xash_psram_fits( size_t bytes );

void xash_trim_pcm_cache( size_t required )
{
	if( xash_psram_fits( required ))
		return;

	// Newest registrations first. Player and weapon sounds sit at low indices.
	for( int i = s_numSfx - 1; i > 0; --i )
	{
		sfx_t *effect = &s_knownSfx[i];
		if( !effect->cache || !Q_stricmp( effect->name, "*default" ) )
			continue;
		qboolean playing = false;
		for( int channel = 0; channel < snd.total_channels; ++channel )
		{
			const channel_t *active = &snd.channels[channel];
			if( active->data == effect->cache || active->sfx == effect )
			{
				playing = true;
				break;
			}
		}
		if( playing ) continue;
		FS_FreeSound( effect->cache );
		effect->cache = NULL;
		if( xash_psram_fits( required ))
			return;
	}
}
]=])
    set(sound_pool_generator "${CMAKE_CURRENT_LIST_DIR}/../../compile_sound_pool.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sound_pool_generator}")
    execute_process(COMMAND "${python}" "${sound_pool_generator}" "${overlay}/s_load.c"
        RESULT_VARIABLE sound_pool_status)
    if(NOT sound_pool_status EQUAL 0)
        message(FATAL_ERROR "Unable to adapt the Xash sound effect pool")
    endif()
    # Effects load at 11 kHz, so every channel is resampled, and the resampling
    # loops stepped a double phase per output sample (soft-float on the P4). Step
    # a 32-bit fixed-point phase instead. Only the mixed output can differ (by a
    # fraction of an input sample's phase); channel positions still advance in double.
    set(mix_init "\t\tuint sample_idx = 0; \\\n\t\tuint32_t frac_fx = (uint32_t)( offset_frac * 4294967296.0 ); \\\n\t\tconst uint32_t step_int = (uint32_t)rate_scale; \\\n\t\tconst uint32_t step_fx = (uint32_t)(( rate_scale - step_int ) * 4294967296.0 ); \\\n")
    adapt("${xash}/engine/client/sound/s_mix.c" "${overlay}/s_mix.c"
        "\t\tuint sample_idx = 0; \\\n" "${mix_init}")
    adapt("${overlay}/s_mix.c" "${overlay}/s_mix.c"
        "\t\t\toffset_frac += rate_scale; \\\n\t\t\tsample_idx += (uint)offset_frac; \\\n\t\t\toffset_frac -= (uint)offset_frac; \\\n"
        "\t\t\tconst uint32_t prev_fx = frac_fx; \\\n\t\t\tfrac_fx += step_fx; \\\n\t\t\tsample_idx += step_int + ( frac_fx < prev_fx ); \\\n")
    adapt("${overlay}/s_mix.c" "${overlay}/s_mix.c"
        "\t\t\toffset_frac += rate_scale; \\\n\t\t\tsample_idx += (uint)offset_frac << 1; \\\n\t\t\toffset_frac -= (uint)offset_frac; \\\n"
        "\t\t\tconst uint32_t prev_fx = frac_fx; \\\n\t\t\tfrac_fx += step_fx; \\\n\t\t\tsample_idx += ( step_int + ( frac_fx < prev_fx )) << 1; \\\n")
    adapt("${overlay}/s_mix.c" "${overlay}/s_mix.c"
        "\t\t\tint s = (int)( data[sample_idx] * ( 1.0 - offset_frac ) + data[sample_idx + 1] * offset_frac ); \\\n"
        "\t\t\tconst int f15 = frac_fx >> 17; \\\n\t\t\tint s = data[sample_idx] + ((( data[sample_idx + 1] - data[sample_idx] ) * f15 ) >> 15 ); \\\n")
    adapt("${overlay}/s_mix.c" "${overlay}/s_mix.c"
        "\t\t\tint sl = (int)( data[sample_idx + 0] * ( 1.0 - offset_frac ) + data[sample_idx + 2] * offset_frac ); \\\n\t\t\tint sr = (int)( data[sample_idx + 1] * ( 1.0 - offset_frac ) + data[sample_idx + 3] * offset_frac ); \\\n"
        "\t\t\tconst int f15 = frac_fx >> 17; \\\n\t\t\tint sl = data[sample_idx + 0] + ((( data[sample_idx + 2] - data[sample_idx + 0] ) * f15 ) >> 15 ); \\\n\t\t\tint sr = data[sample_idx + 1] + ((( data[sample_idx + 3] - data[sample_idx + 1] ) * f15 ) >> 15 ); \\\n")
    list(REMOVE_ITEM client_sources "${xash}/engine/client/sound/s_load.c" "${xash}/engine/client/sound/s_dsp.c"
        "${xash}/engine/client/sound/s_mix.c" "${xash}/engine/client/soundlib/snd_main.c")
    list(APPEND client_sources "${overlay}/s_load.c" "${overlay}/s_dsp.c" "${overlay}/s_mix.c" "${overlay}/snd_main.c" "wav_esp32.c")
    if(NOT mp3 STREQUAL "")
        list(APPEND client_sources "mp3_esp32.c")
    endif()
endif()
set(edict_generator "${CMAKE_CURRENT_LIST_DIR}/../../compile_client_edicts.py")
set(edict_sources "${xash}/engine/client/client.h" "${overlay}/cl_game.c"
    "${overlay}/cl_frame.c" "${overlay}/cl_main.c" "${xash}/engine/client/cl_events.c"
    "${xash}/engine/client/cl_scrn.c" "${xash}/engine/client/cl_debug.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${edict_generator}"
    "${xash}/engine/client/client.h" "${xash}/engine/client/cl_events.c"
    "${xash}/engine/client/cl_scrn.c" "${xash}/engine/client/cl_debug.c")
foreach(source IN LISTS edict_sources)
    get_filename_component(name "${source}" NAME)
    execute_process(COMMAND "${python}" "${edict_generator}" "${source}" "${overlay}/${name}"
        RESULT_VARIABLE edict_status)
    if(NOT edict_status EQUAL 0)
        message(FATAL_ERROR "Unable to adapt the Xash client entity storage in ${name}")
    endif()
    if(source IN_LIST client_sources)
        list(REMOVE_ITEM client_sources "${source}")
        list(APPEND client_sources "${overlay}/${name}")
    endif()
endforeach()

# The upstream client root sources resolve the sibling header before include dirs.
# Give them the generated sibling while preserving their original contents.
file(GLOB client_root_sources "${xash}/engine/client/*.c")
foreach(source IN LISTS client_root_sources)
    if(source IN_LIST client_sources)
        file(STRINGS "${source}" client_header_include LIMIT_COUNT 1 REGEX "#include \"client[.]h\"")
        if(client_header_include)
            get_filename_component(name "${source}" NAME)
            configure_file("${source}" "${overlay}/${name}" COPYONLY)
            list(REMOVE_ITEM client_sources "${source}")
            list(APPEND client_sources "${overlay}/${name}")
        endif()
    endif()
endforeach()
file(GLOB filesystem_sources "${xash}/filesystem/*.c" "${xash}/filesystem/*.cpp")
list(REMOVE_ITEM filesystem_sources "${xash}/filesystem/io.c" "${xash}/filesystem/sys.c"
    "${xash}/filesystem/searchpath.c" "${xash}/filesystem/dir.c")
list(APPEND filesystem_sources "${overlay}/io.c" "${overlay}/sys.c" "${overlay}/searchpath.c" "${overlay}/dir.c")

if("$ENV{LAKESHARK_XASH_NATIVE_BENCH}" STREQUAL "ON")
    set(native_benchmark native_bench.c)
    set(native_requires bsp30)
endif()
if("$ENV{LAKESHARK_XASH_DB_HEADLESS}" STREQUAL "ON")
    set(display_source "${game}/common/display_headless.c")
else()
    set(display_source "${game}/common/display.c")
    if("$ENV{LAKESHARK_XASH_TDISPLAY}" STREQUAL "ON")
        list(APPEND display_source "tdisplay.c" "td_menu.c")
    endif()
endif()
idf_component_register(SRCS "host_main.c" "platform_esp32.c" "path_esp32.c" "input_esp32.c" ${host_sources} ${filesystem_sources}
    "${overlay}/library_suffix.c" "${overlay}/img_png.c" "${overlay}/sys_con.c" "${overlay}/sv_init.c" "${overlay}/sv_main.c"
    "${overlay}/net_chan.c" "${overlay}/snd_utils.c" "${overlay}/sv_save.c" "${overlay}/host.c" "${overlay}/system.c"
    "video_esp32.c" "voice_stub.c" "splash_esp32.c" "deathmatch_esp32.c"
    ${display_source} "${game}/common/settings.c" "${game}/common/pad.c" "${game}/common/rom_guard.c" "${game}/common/ui_draw.c"
    "${game}/components/ui_font/ls_font_mono_11.c" "${game}/components/ui_font/ls_font_mono_13.c"
    "${game}/components/ui_font/ls_theme.c"
    ${client_sources} ${audio_source} ${native_benchmark}
    "${xash}/3rdparty/miniz/miniz.c"
    PRIV_INCLUDE_DIRS "${entity_headers}" "${overlay}" "${xash}/public" "${xash}/common" "${xash}/pm_shared"
    "${xash}/engine" "${xash}/engine/common" "${xash}/engine/common/imagelib"
    "${xash}/engine/common/soundlib" "${xash}/engine/platform" "${xash}/engine/server"
    "${xash}/engine/client" "${xash}/engine/client/vgui" "${xash}/filesystem"
    "${xash}/3rdparty/miniz" "${game}/common" "${game}/components/ui_font" "${CMAKE_CURRENT_LIST_DIR}" ${mp3}
    PRIV_REQUIRES esp_timer esp_psram lwip esp_lcd esp_mm esp_driver_i2c esp_driver_ppa esp_driver_ledc esp_driver_gpio waveshare_p4_touch
                  esp_driver_uart nvs_flash waveshare_p4_sd tk21 e3d app_update ${audio_requirements} ${native_requires}
    LDFRAGMENTS "memory.lf")
# The upstream engine and filesystem are separate shared objects with private globals.
set(fs_definitions)
foreach(symbol FI FS_LoadGameInfo FS_LoadFile FS_LoadDirectFile FS_FindLibrary
        FS_Close FS_Open FS_Search _Mem_Free _Mem_Alloc)
    list(APPEND fs_definitions "${symbol}=XashStdio_${symbol}")
endforeach()
set_source_files_properties(${filesystem_sources} PROPERTIES
    COMPILE_DEFINITIONS "${fs_definitions}")
set_source_files_properties("${overlay}/dir.c" "${xash}/filesystem/filesystem.c"
    "${overlay}/sys.c" "${overlay}/io.c" PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/path_esp32.h")
string(REPLACE "x" ";" resolution "${LAKESHARK_XASH_RESOLUTION}")
list(GET resolution 0 xash_width)
list(GET resolution 1 xash_height)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    LAKESHARK_ESP32=1 LAKESHARK_XASH_CLIENT=1 XASH_LOW_MEMORY=2 XASH_CRASHHANDLER=0
    XASH_REF_SOFT_ENABLED=1 XASH_VIDEO=6
    DEFAULT_MODE_WIDTH=${xash_width} DEFAULT_MODE_HEIGHT=${xash_height}
    LAKESHARK_RENDER_WIDTH=${xash_width} LAKESHARK_RENDER_HEIGHT=${xash_height}
    DEFAULT_MAX_EDICTS=900
    OS_LIB_PREFIX=\"\"
    XASH_MINIZ=1 HAVE_DIRENT_D_TYPE=1 HAVE_STRLCPY=1 HAVE_STRLCAT=1 "ALLOCA_H=<alloca.h>"
    HAVE_STRNLEN=1 HAVE_STRCASECMP=1 HAVE_STRNCASECMP=1 HAVE_STRCASESTR=1
    XASH_BUILD_COMMIT="11ed246c" XASH_BUILD_BRANCH="esp32p4" XASH_BUILD_COMMIT_DATE="2026-11-17"
    ENGINE_DLL=1 _GNU_SOURCE=1)
target_compile_options(${COMPONENT_LIB} PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:-include;unistd.h>"
    -Wno-error=char-subscripts -Wno-error=pointer-sign -Wno-error=switch -Wno-error=address
    -Wno-error=format -Wno-error=unknown-pragmas -Wno-error=array-bounds -Wno-error=enum-compare -Wno-unused-function)
if(LAKESHARK_XASH_TDISPLAY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAKESHARK_XASH_TDISPLAY=1)
endif()
if(LAKESHARK_XASH_DB_HEADLESS)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAKESHARK_XASH_DB_HEADLESS=1)
endif()
set_source_files_properties("${game}/common/display.c" PROPERTIES
    COMPILE_DEFINITIONS "LAKESHARK_PRESENT_CORE=1")
if("$ENV{LAKESHARK_XASH_AUDIO}" STREQUAL "ON")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAKESHARK_XASH_HAS_AUDIO=1)
endif()

target_include_directories(${COMPONENT_LIB} PRIVATE "${LAKESHARK_HL_MODULES}")
if(NOT mp3 STREQUAL "")
    set_source_files_properties("voice_stub.c" PROPERTIES COMPILE_DEFINITIONS LAKESHARK_XASH_MP3=1)
endif()
configure_file("${LAKESHARK_HL_MODULES}/client.so" "${CMAKE_BINARY_DIR}/client_probe.bin" COPYONLY)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/client_probe.bin" BINARY)
# Half-Life only draws overlay text with e3d. Keep the engine out of IRAM: the
# 64 KiB main task stack needs that internal RAM at boot.
idf_component_get_property(e3d_lib e3d COMPONENT_LIB)
target_compile_definitions(${e3d_lib} PRIVATE "E3D_FAST=")
# The server module built with the client shares its entity ABI and imports.
if(LAKESHARK_XASH_EMBED_SERVER)
    if(NOT EXISTS "${LAKESHARK_HL_MODULES}/hl.so")
        message(FATAL_ERROR "LAKESHARK_XASH_EMBED_SERVER needs ${LAKESHARK_HL_MODULES}/hl.so")
    endif()
    configure_file("${LAKESHARK_HL_MODULES}/hl.so" "${CMAKE_BINARY_DIR}/server_module.bin" COPYONLY)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/server_module.bin" BINARY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAKESHARK_XASH_EMBEDDED_SERVER=1)
endif()
if(LAKESHARK_XASH_DIAGNOSTICS)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAKESHARK_XASH_DIAGNOSTICS=1)
    target_compile_options(${COMPONENT_LIB} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:-fstack-usage>")
endif()

set(renderer "${CMAKE_BINARY_DIR}/renderer")
file(GLOB_RECURSE renderer_sources CONFIGURE_DEPENDS
    "${xash}/ref/soft/*.c" "${xash}/ref/soft/*.h"
    "${xash}/ref/common/*.c" "${xash}/ref/common/*.h")
if(LAKESHARK_XASH_DIAGNOSTICS)
    set(renderer_profile --profile)
endif()
if(LAKESHARK_XASH_FUSE_LIGHT_RB)
    list(APPEND renderer_options --fuse-light-rb)
endif()
if(LAKESHARK_XASH_RENDER_IRAM)
    list(APPEND renderer_options --hot-iram)
endif()
add_custom_command(OUTPUT "${renderer}/libref_soft_private.a"
    COMMAND "${python}" "${CMAKE_CURRENT_LIST_DIR}/../../compile_ref_soft.py"
            "${xash}" "${renderer}" --private --compact --paged-edicts ${renderer_profile} ${renderer_options}
            --engine-headers "${entity_headers}" --cc "${CMAKE_C_COMPILER}"
            --ar "${CMAKE_AR}" --nm "${CMAKE_NM}" --objcopy "${CMAKE_OBJCOPY}"
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/../../compile_ref_soft.py" "${edict_generator}" "profile_esp32.h"
            "${entity_headers}/cl_entity.h" "${entity_headers}/r_efx.h"
            "${entity_headers}/com_model.h" ${renderer_sources}
    VERBATIM)
add_custom_target(lakeshark_renderer_archive DEPENDS "${renderer}/libref_soft_private.a")
add_prebuilt_library(lakeshark_soft_renderer "${renderer}/libref_soft_private.a")
add_dependencies(lakeshark_soft_renderer lakeshark_renderer_archive)
target_link_libraries(${COMPONENT_LIB} PRIVATE lakeshark_soft_renderer)

if(LAKESHARK_XASH_MAINUI)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAKESHARK_XASH_MAINUI=1)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=UI_LoadProgs")
endif()
