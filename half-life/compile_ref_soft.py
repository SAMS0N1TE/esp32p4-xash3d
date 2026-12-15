"""Compile Xash3D's software renderer and shared renderer code for ESP32-P4."""

from argparse import ArgumentParser
from pathlib import Path
import subprocess
import sys


def adapt(source, destination, anchors):
    text = source.read_text(encoding="utf-8")
    for before, after in anchors.items():
        if text.count(before) != 1:
            raise ValueError(f"Unexpected software renderer source: {before}")
        text = text.replace(before, after)
    destination.write_text(text, encoding="utf-8")
    return destination


def compact_textures(source, destination):
    return adapt(source, destination, {
        "#define TEXTURES_HASH_SIZE ( MAX_TEXTURES >> 2 )": """#define TEXTURES_HASH_SIZE ( MAX_TEXTURES >> 2 )
#define TEXTURE_NAME_CAPACITY 256
#define STOCK_SKY_SIDE 256
#define SOFT_SKY_SIDE ( STOCK_SKY_SIDE / 2 )

byte *GL_ResampleIndexedTexture( const byte *source, const byte *palette,
	int inWidth, int inHeight, int outWidth, int outHeight );

static qboolean GL_IsStudioTexture( const char *name )
{
	if( !name ) return false;
	const size_t length = strlen( name );
	return length > 4 && !strcmp( name + length - 4, ".mdl" );
}""",
        "GL_TextureForName( const char *name )": "GL_TextureForName( const char *name, qboolean skybox )",
        "if( !Q_stricmp( tex->name, name ))\n\t\t\treturn tex;": """if( !Q_stricmp( tex->name, name ))
		{
			if( !skybox ) tex->skyboxOnly = false;
			return tex;
		}""",
        "if(( tex = GL_TextureForName( name )))\n\t\treturn( tex - r_images );\n\n\tif( FBitSet":
            "if(( tex = GL_TextureForName( name, flags == ( TF_CLAMP | TF_SKY ) )))\n\t\treturn( tex - r_images );\n\n\tif( FBitSet",
        "if(( tex = GL_TextureForName( name )) && !update )": "if(( tex = GL_TextureForName( name, false )) && !update )",
        "if(( tex = GL_TextureForName( name )))\n\t\treturn( tex - r_images );\n\n\treturn 0;":
            "if(( tex = GL_TextureForName( name, false )))\n\t\treturn( tex - r_images );\n\n\treturn 0;",
        "tex->flags = flags;": "tex->flags = flags;\n\ttex->skyboxOnly = flags == ( TF_CLAMP | TF_SKY );",
        "int maxTextureSize = 1024;": """int maxTextureSize = 1024;
	// TF_SKY includes flags shared by fonts and other 2D textures.
	if( FBitSet( tex->flags, TF_SKYSIDE ))
		maxTextureSize = SOFT_SKY_SIDE;
	else if( tex->name && !strncmp( tex->name, "resource/background/", 20 ))
		// Steam's layout uses original tile dimensions; the handheld only samples a fraction of them.
		maxTextureSize = Q_max( 1, Q_max( width, height ) / 4 );
	else if( GL_IsStudioTexture( tex->name ))
		maxTextureSize = !strncmp( tex->name, "#models/v_", 10 ) ? 256 : 128;""",
        "int mipCount = 4;": """// Studio meshes use normalized UVs and sample mip zero.
	int mipCount = GL_IsStudioTexture( tex->name ) || FBitSet( tex->flags, TF_NOMIPMAP | TF_SKYSIDE ) ? 1 : 4;""",
        "static qboolean GL_UploadTexture( image_t *tex, rgbdata_t *pic )": """static inline pixel_t GL_PackSoftwarePixel( unsigned int red, unsigned int green, unsigned int blue )
{
	const unsigned int r = red * BIT( 5 ) / 256;
	const unsigned int g = green * BIT( 6 ) / 256;
	const unsigned int b = blue * BIT( 5 ) / 256;
	const unsigned int major = (( r >> 2 ) << 5 ) | (( g >> 3 ) << 2 ) | ( b >> 3 );
	const unsigned int minor = MOVE_BIT( r, 1, 5 ) | MOVE_BIT( r, 0, 2 ) |
		MOVE_BIT( g, 2, 7 ) | MOVE_BIT( g, 1, 4 ) | MOVE_BIT( g, 0, 1 ) |
		MOVE_BIT( b, 2, 6 ) | MOVE_BIT( b, 1, 3 ) | MOVE_BIT( b, 0, 0 );
	return ( major << 8 ) | minor;
}

static qboolean GL_UploadTextureWithPalette( image_t *tex, rgbdata_t *pic, const byte *palette )""",
        """	for( int i = 0; i < 4; i++ )
		if( tex->pixels[i] )
			Mem_Free( tex->pixels[i] );
	if( tex->alpha_pixels )
		Mem_Free( tex->alpha_pixels );""": '\tGL_ReleaseUploadedPixels( tex );',
        'static inline pixel_t GL_PackSoftwarePixel': """static void GL_ReleaseUploadedPixels( image_t *tex )
{
	for( int i = 0; i < 4; i++ )
	{
		if( tex->pixels[i] ) Mem_Free( tex->pixels[i] );
		tex->pixels[i] = NULL;
	}
	if( tex->alpha_pixels ) Mem_Free( tex->alpha_pixels );
	tex->alpha_pixels = NULL;
	tex->size = tex->numMips = 0;
}

static inline pixel_t GL_PackSoftwarePixel""",
        '\t// mips will be auto-generated if desired': """	// The source image and resampler own the input for this upload.
	const qboolean boundPixels = tex->pixels[0] && r_affinetridesc.pskin == tex->pixels[0];
	const qboolean boundAlpha = tex->alpha_pixels && r_affinetridesc.pskin == tex->alpha_pixels;
	GL_ReleaseUploadedPixels( tex );

	// mips will be auto-generated if desired""",
        """		tex->numMips++;
	}
""": """		tex->numMips++;
	}
	if( boundPixels || boundAlpha )
	{
		r_affinetridesc.pskin = boundAlpha && tex->alpha_pixels ? tex->alpha_pixels : tex->pixels[0];
		r_affinetridesc.skinwidth = tex->width;
		r_affinetridesc.skinheight = tex->height;
	}
""",
        "\t\tdata = GL_ResampleTexture( buf, pic->width, pic->height, tex->width, tex->height, normalMap );": """	{
		if( palette )
		{
			data = GL_ResampleIndexedTexture( buf, palette, pic->width, pic->height, tex->width, tex->height );
			palette = NULL; // The resampler returns averaged RGBA pixels.
		}
		else data = GL_ResampleTexture( buf, pic->width, pic->height, tex->width, tex->height, normalMap );
	}""",
        """			unsigned int r, g, b, major, minor;
			// seems to look better
			r = data[i * 4 + 0] * BIT( 5 ) / 256;
			g = data[i * 4 + 1] * BIT( 6 ) / 256;
			b = data[i * 4 + 2] * BIT( 5 ) / 256;

			// 565 to 332
			major = ((( r >> 2 ) & MASK( 3 )) << 5 ) | (((( g >> 3 ) & MASK( 3 )) << 2 )) | ((( b >> 3 ) & MASK( 2 )));

			// save minor GBRGBRGB
			minor = MOVE_BIT( r, 1, 5 ) | MOVE_BIT( r, 0, 2 ) | MOVE_BIT( g, 2, 7 ) | MOVE_BIT( g, 1, 4 ) | MOVE_BIT( g, 0, 1 ) | MOVE_BIT( b, 2, 6 ) | MOVE_BIT( b, 1, 3 ) | MOVE_BIT( b, 0, 0 );

			tex->pixels[j][i] = major << 8 | ( minor & 0xFF );""": """			const byte *rgba = palette ? palette + 4 * data[i] : data + i * 4;
			tex->pixels[j][i] = GL_PackSoftwarePixel( rgba[0], rgba[1], rgba[2] );""",
        "data[i * 4 + 3] * 8 / 256": "rgba[3] * 8 / 256",
        "data[i * 4 + 3] < 128": "rgba[3] < 128",
        "\n/*\n===============\nGL_ProcessImage": """
static qboolean GL_UploadTexture( image_t *tex, rgbdata_t *pic )
{
	return GL_UploadTextureWithPalette( tex, pic, NULL );
}

/*
===============
GL_ProcessImage""",
        "\n/*\n================\nGL_LoadTexture\n": """
static int GL_LoadStockSkyTexture( const char *name, texFlags_t flags )
{
	// Uncompressed BGR24, no palette or ID, 256 x 256 pixels, bottom origin.
	static const byte stockHeader[] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 24, 0 };
	const size_t length = strlen( name );
	if( length <= 12 || Q_strnicmp( name, "gfx/env/", 8 ) || Q_stricmp( name + length - 4, ".tga" ))
		return 0;

	file_t *file = gEngfuncs.fsapi->Open( name, "rb", false );
	if( !file ) return 0;

	byte header[sizeof( stockHeader )];
	if( gEngfuncs.fsapi->Read( file, header, sizeof( header )) != sizeof( header ) ||
		memcmp( header, stockHeader, sizeof( header )))
	{
		gEngfuncs.fsapi->Close( file );
		return 0;
	}

	pixel_t *pixels = Mem_Malloc( r_temppool, SOFT_SKY_SIDE * SOFT_SKY_SIDE * sizeof( *pixels ));
	uint reflectivity[3] = { 0, 0, 0 };
	for( int y = SOFT_SKY_SIDE - 1; y >= 0; y-- )
	{
		byte rows[2][STOCK_SKY_SIDE * 3];
		if( gEngfuncs.fsapi->Read( file, rows, sizeof( rows )) != sizeof( rows ))
		{
			gEngfuncs.fsapi->Close( file );
			Mem_Free( pixels );
			return 0;
		}

		// Quarter- and three-quarter-pixel sampling selects the four pixels of
		// each 2 x 2 block. The source rows arrive in bottom-to-top order.
		for( int x = 0; x < SOFT_SKY_SIDE; x++ )
		{
			const byte *a = rows[0] + x * 6;
			const byte *b = rows[1] + x * 6;
			const uint red = a[2] + a[5] + b[2] + b[5];
			const uint green = a[1] + a[4] + b[1] + b[4];
			const uint blue = a[0] + a[3] + b[0] + b[3];
			reflectivity[0] += red;
			reflectivity[1] += green;
			reflectivity[2] += blue;
			pixels[y * SOFT_SKY_SIDE + x] = GL_PackSoftwarePixel( red >> 2, green >> 2, blue >> 2 );
		}
	}
	gEngfuncs.fsapi->Close( file );
	gEngfuncs.Image_ClearForceFlags();

	image_t *tex = GL_AllocTexture( name, flags );
	GL_SetTextureDimensions( tex, STOCK_SKY_SIDE, STOCK_SKY_SIDE, 1 );
	VectorDivide( reflectivity, STOCK_SKY_SIDE * STOCK_SKY_SIDE, tex->fogParams );
	tex->numMips = 1;
	tex->size = GL_CalcTextureSize( tex->width, tex->height, tex->depth );
	tex->pixels[0] = pixels;
	return tex - r_images;
}

/*
================
GL_LoadTexture
""",
        "\tif( FBitSet( flags, TF_NOFLIP_TGA ))": """	if( !buf && !size && flags == ( TF_CLAMP | TF_SKY ))
	{
		const int skyTexture = GL_LoadStockSkyTexture( name, flags );
		if( skyTexture ) return skyTexture;
	}

	if( FBitSet( flags, TF_NOFLIP_TGA ))""",
        "\tif( FBitSet( flags, TF_KEEP_SOURCE ) && !FBitSet( flags, TF_EXPAND_SOURCE ))": """	// Embedded studio buffers have a 32-bit palette supplied by the image loader.
	const qboolean indexedStudio = name[0] == '#' && buf && size && GL_IsStudioTexture( name ) &&
		!FBitSet( flags, TF_KEEP_SOURCE | TF_EXPAND_SOURCE );
	if( indexedStudio || ( FBitSet( flags, TF_KEEP_SOURCE ) && !FBitSet( flags, TF_EXPAND_SOURCE )))""",
        """	GL_ProcessImage( tex, pic );

	if( !GL_UploadTexture( tex, pic ))""": """	GL_ProcessImage( tex, pic );

	const byte *palette = indexedStudio && pic->type == PF_INDEXED_32 ? pic->palette : NULL;
	if( !GL_UploadTextureWithPalette( tex, pic, palette ))""",
        "if( len >= sizeof( r_images->name ))": "if( len >= TEXTURE_NAME_CAPACITY )",
        "\t\tif( !tex->name[0] )\n\t\t\tbreak;": "\t\tif( !tex->name )\n\t\t\tbreak;",
        "\tQ_strncpy( tex->name, name, sizeof( tex->name ));": """	const size_t nameSize = strlen( name ) + 1;
	tex->name = Mem_Malloc( r_temppool, nameSize );
	memcpy( tex->name, name, nameSize );""",
        """	// already freed?
	if( !tex->pixels[0] )
		return;

	// debug
	if( !tex->name[0] )
	{
		gEngfuncs.Con_Printf( S_ERROR "%s: trying to free unnamed texture\\n", __func__ );
		return;
	}""": """	// A named texture can be registered before it has any pixel data.
	if( !tex->name )
		return;""",
        "\n\tmemset( tex, 0, sizeof( *tex ));": "\n\tMem_Free( tex->name );\n\tmemset( tex, 0, sizeof( *tex ));",
        """		memset( tex, 0, sizeof( image_t ));
		gEngfuncs.FS_FreeImage( pic ); // release source texture""": """		GL_DeleteTexture( tex );
		gEngfuncs.FS_FreeImage( pic ); // release source texture""",
        """		memset( tex, 0, sizeof( image_t ));
		return 0;""": """		GL_DeleteTexture( tex );
		return 0;""",
        "\tif( texnum <= 0 )\n\t\treturn;\n\n\tGL_DeleteTexture":
            "\tif( texnum == 0 || texnum >= MAX_TEXTURES )\n\t\treturn;\n\n\tGL_DeleteTexture",
        "\timage_t *image = &r_images[texnum];\n\n\t// select mode": """	image_t *image = &r_images[texnum];
	if( !image->name ) return;

	// select mode""",
        "\t\tif( !image->pixels )\n\t\t\tcontinue;": "\t\tif( !image->name )\n\t\t\tcontinue;",
        """	Q_strncpy( r_images->name, "*unused*", sizeof( r_images->name ));
	r_images->hashValue = COM_HashKey( r_images->name, TEXTURES_HASH_SIZE );
	r_images->nextHash = r_imagesHashTable[r_images->hashValue];
	r_imagesHashTable[r_images->hashValue] = r_images;
	r_numImages = 1;""": """	GL_AllocTexture( "*unused*", 0 );""",
    })


def compact_texture_resampling(source, destination):
    signature = ("byte *GL_ResampleTexture( const byte *source, int inWidth, int inHeight, "
                 "int outWidth, int outHeight, qboolean isNormalMap )")
    return adapt(source, destination, {
        signature: """static byte *GL_ResampleTextureWithPalette( const byte *source, int inWidth,
	int inHeight, int outWidth, int outHeight, qboolean isNormalMap, const byte *palette )""",
        "uint\t\tp1[0x1000], p2[0x1000];": "static uint\tp1[0x1000], p2[0x1000];",
        "const uint fracStep = inWidth * 0x10000 / outWidth;": """const uint fracStep = inWidth * 0x10000 / outWidth;
	const uint stride = palette ? 1 : 4;""",
        "p1[i] = 4 * (frac >> 16);": "p1[i] = stride * (frac >> 16);",
        "p2[i] = 4 * (frac >> 16);": "p2[i] = stride * (frac >> 16);",
        """	else
	{
		for( int y = 0; y < outHeight; y++, out += outWidth )
		{
			uint *inRow1 = in + inWidth * (int)(((float)y + 0.25f) * inHeight / outHeight);
			uint *inRow2 = in + inWidth * (int)(((float)y + 0.75f) * inHeight / outHeight);

			for( int x = 0; x < outWidth; x++ )
			{
				byte *pix1 = (byte *)inRow1 + p1[x];
				byte *pix2 = (byte *)inRow1 + p2[x];
				byte *pix3 = (byte *)inRow2 + p1[x];
				byte *pix4 = (byte *)inRow2 + p2[x];""": """	else
	{
		for( int y = 0; y < outHeight; y++, out += outWidth )
		{
			const byte *inRow1 = source + stride * inWidth * (int)(((float)y + 0.25f) * inHeight / outHeight);
			const byte *inRow2 = source + stride * inWidth * (int)(((float)y + 0.75f) * inHeight / outHeight);

			for( int x = 0; x < outWidth; x++ )
			{
				const byte *pix1 = inRow1 + p1[x];
				const byte *pix2 = inRow1 + p2[x];
				const byte *pix3 = inRow2 + p1[x];
				const byte *pix4 = inRow2 + p2[x];
				if( palette )
				{
					pix1 = palette + 4 * *pix1;
					pix2 = palette + 4 * *pix2;
					pix3 = palette + 4 * *pix3;
					pix4 = palette + 4 * *pix4;
				}""",
        "\n\treturn scaledImage;\n}\n": """
	return scaledImage;
}

""" + signature + """
{
	return GL_ResampleTextureWithPalette( source, inWidth, inHeight, outWidth, outHeight, isNormalMap, NULL );
}

byte *GL_ResampleIndexedTexture( const byte *source, const byte *palette,
	int inWidth, int inHeight, int outWidth, int outHeight )
{
	return GL_ResampleTextureWithPalette( source, inWidth, inHeight, outWidth, outHeight, false, palette );
}
""",
    })


def compact_blending(source_dir, output):
    header = adapt(source_dir / "r_local.h", output / "r_local.h", {
        "// #define SEPARATE_BLIT": "#define SEPARATE_BLIT",
        "#define MAX_TEXTURES    1024": "#define MAX_TEXTURES    2048",
        "byte           numMips;": "byte           skyboxOnly;\n\tbyte           numMips;",
        "char           name[256];": "char           *name;",
        "extern viddef_t vid;": "extern viddef_t vid;\n#include \"profile_esp32.h\"",
        """extern unsigned short r_leafkeys[MAX_MAP_LEAFS];
#else
extern int            r_leafkeys[MAX_MAP_LEAFS];
#endif""": """typedef unsigned short leafkey_t;
#else
typedef int leafkey_t;
#endif
extern leafkey_t *r_leafkeys;
void R_ForgetLeafKeys( const model_t *mod );""",
        "void R_SetupFinalVert( finalvert_t *fv, float x, float y, float z, int light, int s, int t );":
            """void R_SetupFinalVert( finalvert_t *fv, float x, float y, float z, int light, int s, int t );
void R_BeginStudioProjection( void );
void R_EmitStudioVertex( const float *xyz, unsigned int index );""",
        "pixel_t      alphamap[3 * 1024 * 256];":
            "uint32_t     alpha_background[3][1024], alpha_foreground[3][256];",
        "#define SURFCACHE_SIZE_AT_320X240 1024 * 768":
            "#define SURFCACHE_SIZE_AT_320X240 (224 * 1024)",
        next(line for line in (source_dir / "r_local.h").read_text().splitlines()
             if line.startswith("#define BLEND_ALPHA_LOW")): """
static inline pixel_t R_AlphaBlendLow( unsigned int alpha, pixel_t src, pixel_t dst )
{
	const uint32_t sum = vid.alpha_foreground[alpha][src >> 8]
		+ vid.alpha_background[alpha][dst >> 6];
	const unsigned int r = sum >> 16, g = ( sum >> 8 ) & 255, b = sum & 255;
	const unsigned int major = ( ( r >> 2 ) << 5 ) | ( ( g >> 3 ) << 2 ) | ( b >> 3 );
	return ( major << 8 ) | ( ( g & 4 ) << 5 ) | ( ( b & 4 ) << 4 ) | ( dst & 63 );
}
#define BLEND_ALPHA_LOW( alpha, src, dst ) R_AlphaBlendLow( alpha, src, dst )""",
    })
    blit = source_dir / "r_glblit.c"
    text = blit.read_text(encoding="utf-8")
    start = text.index("\n\tfor( unsigned int i = 0; i < 1024; i++ )")
    end = text.index("\n}\n\nstatic qboolean R_AllocScreen", start)
    scanout_start = text.index("void R_BlitScreen( void )")
    scanout_end = text.index("qboolean GAME_EXPORT VID_ScreenShot", scanout_start)
    adapt(blit, output / blit.name, {
        "if( gpGlobals->height < 128 )\n\t\tgpGlobals->height = 128;":
            "if( gpGlobals->height < 120 )\n\t\tgpGlobals->height = 120;",
        text[start:end]: """
	// Pack each channel into its own byte. The two weighted terms never carry
	// into the neighboring channel, and retain the original division rounding.
	for( unsigned int i = 0; i < 1024; ++i )
	{
		const unsigned int color = ( i << 6 ) | 56;
		const unsigned int r = (( color >> 13 ) << 2 ) | (( color >> 4 ) & 2 );
		const unsigned int g = (( color >> 7 ) & 56 ) | (( color >> 5 ) & 4 ) | (( color >> 3 ) & 2 );
		const unsigned int b = (( color >> 5 ) & 24 ) | (( color >> 4 ) & 4 ) | (( color >> 2 ) & 2 );
		for( unsigned int k = 0; k < 3; ++k )
		{
			const unsigned int w = 5 - k;
			vid.alpha_background[k][i] = ( r * w / 7 << 16 ) | ( g * w / 7 << 8 ) | ( b * w / 7 );
		}
	}
	for( unsigned int i = 0; i < 256; ++i )
	{
		const unsigned int r = (( i >> 5 ) << 2 ) | 4;
		const unsigned int g = (( i >> 2 ) & 7 ) * 8 | 3;
		const unsigned int b = ( i & 3 ) * 8 | 3;
		for( unsigned int k = 0; k < 3; ++k )
		{
			const unsigned int w = k + 2;
			vid.alpha_foreground[k][i] = ( r * w / 7 << 16 ) | ( g * w / 7 << 8 ) | ( b * w / 7 );
		}
	}""", text[scanout_start:scanout_end]: """static inline pixel_t R_Output565( pixel_t pixel )
{
	return vid.screen_major[pixel >> 8] | vid.screen_minor[pixel & 255];
}

static void R_ConvertScreen( pixel_t *buffer )
{
	// Same per-pixel R_Output565 mapping; the host splits the rows across both cores.
	xash_convert_screen( buffer, swblit.stride, vid.buffer, vid.rowbytes, vid.width, vid.height,
		vid.screen_major, vid.screen_minor );
}

void R_BlitScreen( void )
{
	pixel_t *buffer = swblit.pLockBuffer();
	if( !buffer || gpGlobals->width != vid.width || gpGlobals->height != vid.height )
	{
		R_AllocScreen();
		return;
	}

	// The Waveshare PPA rotates and scales the landscape RGB565 frame.
	XASH_PROFILE( PROFILE_BLIT, R_ConvertScreen( buffer ) );
	swblit.pUnlockBuffer();
}

static uint32_t Get8888PixelAt( int u, int start )
{
	const pixel_t color = R_Output565( vid.buffer[start + u] );
	const uint32_t red = (((color >> 11) & 31) * 527 + 23) >> 6;
	const uint32_t green = (((color >> 5) & 63) * 259 + 33) >> 6;
	const uint32_t blue = ((color & 31) * 527 + 23) >> 6;
	return 0xff000000 | (red << 16) | (green << 8) | blue;
}

"""})
    return header


def move_renderer_scratch(source_dir, output):
    main = source_dir / "r_main.c"
    text = main.read_text(encoding="utf-8")
    start = text.index("\tedge_t ledges[NUMSTACKEDGES")
    end = text.index("\n\n", start)
    declarations = text[start:end]
    if text.count(declarations) != 2:
        raise ValueError("Expected edge scratch in both brush and world passes")
    text = text.replace(declarations + "\n\n", "")
    scratch = "\n".join(f"static {line.lstrip()}" if line.lstrip().startswith(("edge_t", "surf_t"))
                        else line for line in declarations.splitlines())
    text = text.replace("extern qboolean alphaspans;",
                        "extern qboolean alphaspans;\n\n"
                        "// The software renderer serializes world and brush passes.\n"
                        + scratch)
    text = text.replace("\tR_EdgeDrawing();", "\tXASH_PROFILE( PROFILE_WORLD, R_EdgeDrawing() );")
    text = text.replace("\tR_DrawEntitiesOnList();",
                        "\tXASH_PROFILE( PROFILE_ENTITIES, R_DrawEntitiesOnList() );")
    first = text.index("void R_DrawBrushModel( cl_entity_t *pent )")
    last = text.index("static void R_EdgeDrawing( void )", first)
    brush = text[first:last]
    previous = brush
    begin = "\tR_BeginEdgeFrame();\n\n\tvec3_t oldorigin = Vec3( tr.modelorg );\n\tinsubmodel = true;\n\n"
    brush = brush.replace(begin, "")
    brush = brush.replace("\talphaspans = true;", begin + "\talphaspans = true;")
    brush = brush.replace("\tR_ScanEdges();", "\tif( edge_p != r_edges || sw_drawflat.value ) R_ScanEdges();")
    if previous == brush or brush.count(begin) != 1:
        raise ValueError("Unexpected standalone brush pass")
    text = text[:first] + brush + text[last:]
    (output / main.name).write_text(text, encoding="utf-8")
    adapt(source_dir / "r_polyse.c", output / "r_polyse.c", {
        "spanpackage_t spans[DPS_MAXSPANS];": "static spanpackage_t spans[DPS_MAXSPANS];",
    })
    adapt(source_dir / "r_edge.c", output / "r_edge.c", {
        "void R_ScanEdges( void )": "extern qboolean alphaspans;\n\nvoid R_ScanEdges( void )",
        "byte basespans[MAXSPANS * sizeof( espan_t ) + CACHE_SIZE];":
            "static byte basespans[MAXSPANS * sizeof( espan_t ) + CACHE_SIZE];",
        "int bottom = RI.vrectbottom - 1;\n\n\tfor( iv = 0; iv < bottom; iv++ )": """
	int top = 0, bottom = RI.vrectbottom - 1;
	if( alphaspans && !sw_drawflat.value )
	{
		// Each emitted edge is inserted on its first row and removed on its
		// last row. No background pixels are drawn by the translucent pass.
		top = RI.vrect.y;
		while( top <= bottom && !newedges[top] ) ++top;
		if( top > bottom ) return;
		while( bottom > top && !removeedges[bottom] ) --bottom;
	}

	for( iv = top; iv < bottom; iv++ )""",
    })


def compact_lighting(source_dir, output, fuse_light_rb=False):
    header = output / "r_local.h"
    adapt(header, header, {
        "pixel_t      colormap[32 * 8192];               // 8192 * light levels":
            "uint16_t     light_components[8192];\n"
            "\tpixel_t      light_r[32][32], light_g[32][64], light_b[32][32];",
        "#include \"profile_esp32.h\"": """#include "profile_esp32.h"

static inline pixel_t R_LightPixel( pixel_t source, int light )
{
	const unsigned int level = ( (unsigned int)light >> 8 ) & 31;
	const unsigned int components = vid.light_components[source >> 3];
	return vid.light_r[level][components & 31]
		| vid.light_g[level][( components >> 5 ) & 63]
		| vid.light_b[level][components >> 11] | ( source & 7 );
}""",
    })
    blit = output / "r_glblit.c"
    text = blit.read_text(encoding="utf-8")
    start = text.index("\tfor( unsigned int i = 0; i < 8192; i++ )")
    end = text.index("\t// Pack each channel into its own byte.", start)
    adapt(blit, blit, {text[start:end]: """	// The original shade table applies independent scales to each channel.
	for( unsigned int i = 0; i < 8192; ++i )
	{
		const unsigned int major = i >> 5, minor = ( i & 31 ) << 3;
		const unsigned int r = ( ( major >> 5 ) << 2 ) | MOVE_BIT( minor, 5, 1 );
		const unsigned int g = ( ( ( major >> 2 ) & 7 ) << 3 )
			| MOVE_BIT( minor, 7, 2 ) | MOVE_BIT( minor, 4, 1 );
		const unsigned int b = ( ( major & 3 ) << 3 )
			| MOVE_BIT( minor, 6, 2 ) | MOVE_BIT( minor, 3, 1 );
		vid.light_components[i] = r | ( g << 5 ) | ( b << 11 );
	}
	for( unsigned int level = 0; level < 32; ++level )
	{
		for( unsigned int value = 0; value < 32; ++value )
		{
			const unsigned int shade = value * level >> 5;
			vid.light_r[level][value] = ( ( shade >> 2 ) << 13 )
				| MOVE_BIT( shade, 1, 5 ) | MOVE_BIT( shade, 0, 2 );
			vid.light_b[level][value] = ( ( shade >> 3 ) << 8 )
				| MOVE_BIT( shade, 2, 6 ) | MOVE_BIT( shade, 1, 3 ) | ( shade & 1 );
		}
		for( unsigned int value = 0; value < 64; ++value )
		{
			const unsigned int shade = value * level >> 5;
			vid.light_g[level][value] = ( ( shade >> 3 ) << 10 )
				| MOVE_BIT( shade, 2, 7 ) | MOVE_BIT( shade, 1, 4 ) | MOVE_BIT( shade, 0, 1 );
		}
	}

"""})
    if fuse_light_rb:
        adapt(header, header, {
            "pixel_t      light_r[32][32], light_g[32][64], light_b[32][32];":
                "pixel_t      light_rb[32][256], light_g[32][32];",
            """	return vid.light_r[level][components & 31]
		| vid.light_g[level][( components >> 5 ) & 63]
		| vid.light_b[level][components >> 11] | ( source & 7 );""": """	return vid.light_rb[level][components & 255]
		| vid.light_g[level][components >> 8] | ( source & 7 );""",
        })
        text = blit.read_text(encoding="utf-8")
        start = text.index("\t\tvid.light_components[i] = r | ( g << 5 ) | ( b << 11 );")
        end = text.index("\t// Pack each channel into its own byte.", start)
        adapt(blit, blit, {text[start:end]: """		// The source's low three bits are carried through separately. Each
		// decoded channel above is even, so store its index divided by two.
		vid.light_components[i] = ( r >> 1 ) | ( ( b >> 1 ) << 4 ) | ( ( g >> 1 ) << 8 );
	}
	for( unsigned int level = 0; level < 32; ++level )
	{
		for( unsigned int r = 0; r < 16; ++r )
		{
			const unsigned int shade_r = ( 2 * r * level ) >> 5;
			const unsigned int packed_r = ( ( shade_r >> 2 ) << 13 )
				| MOVE_BIT( shade_r, 1, 5 ) | MOVE_BIT( shade_r, 0, 2 );
			for( unsigned int b = 0; b < 16; ++b )
			{
				const unsigned int shade_b = ( 2 * b * level ) >> 5;
				const unsigned int packed_b = ( ( shade_b >> 3 ) << 8 )
					| MOVE_BIT( shade_b, 2, 6 ) | MOVE_BIT( shade_b, 1, 3 ) | ( shade_b & 1 );
				vid.light_rb[level][r | ( b << 4 )] = packed_r | packed_b;
			}
		}
		for( unsigned int g = 0; g < 32; ++g )
		{
			const unsigned int shade = ( 2 * g * level ) >> 5;
			vid.light_g[level][g] = ( ( shade >> 3 ) << 10 )
				| MOVE_BIT( shade, 2, 7 ) | MOVE_BIT( shade, 1, 4 ) | MOVE_BIT( shade, 0, 1 );
		}
	}

"""})
    poly = output / "r_polyse.c"
    adapt(poly, poly, {
        "vid.colormap[( src >> 3 ) | (( llight & 0x1F00 ) << 5 )] | ( src & 7 )":
            "R_LightPixel( src, llight )",
    })
    adapt(source_dir / "r_surf.c", output / "r_surf.c", {
        "vid.colormap[( pix >> 3 ) | (( light & 0x1f00 ) << 5 )] | ( pix & 7 )":
            "R_LightPixel( pix, light )",
    })


def grow_surface_cache(output):
    header = output / "r_local.h"
    adapt(header, header, {
        "void R_InitCaches( void );": """void R_InitCaches( void );
void R_LakeSharkSurfaceCacheFrame( void );
void R_LakeSharkSurfaceCacheUnloaded( void );""",
    })
    surface = output / "r_surf.c"
    adapt(surface, surface, {
        "void R_InitCaches( void )\n{": """static int ls_base_surface_cache;
static qboolean ls_checked_surface_cache;
static void R_ResizeSurfaceCache( int size );

void R_InitCaches( void )
{""",
        "\tgEngfuncs.Con_Printf( \"%s surface cache\\n\", Q_memprint( size ));\n\n\tsc_size = size;": """\tls_base_surface_cache = size;
	R_ResizeSurfaceCache( size );
}

void R_LakeSharkSurfaceCacheFrame( void )
{
	if( ls_checked_surface_cache || !sc_base )
		return;
	ls_checked_surface_cache = true;
	const int target = 2 * 1024 * 1024;
	if( !sw_surfcacheoverride.value && sc_size < target && xash_surface_cache_can_grow( sc_size, target ))
		R_ResizeSurfaceCache( target );
}

void R_LakeSharkSurfaceCacheUnloaded( void )
{
	ls_checked_surface_cache = false;
	if( sc_base && sc_size > ls_base_surface_cache )
		R_ResizeSurfaceCache( ls_base_surface_cache );
}

static void R_ResizeSurfaceCache( int size )
{
	gEngfuncs.Con_Printf( "%s surface cache\\n", Q_memprint( size ));""",
        "\tsc_base = (surfcache_t *)Mem_Calloc( r_temppool, size );":
            "\tsc_size = size;\n\tsc_base = (surfcache_t *)Mem_Calloc( r_temppool, size );",
    })
    main = output / "r_main.c"
    adapt(main, main, {
        "\tR_RenderScene();": """\tif( FBitSet( RI.rvp.flags, RF_DRAW_WORLD ))
		R_LakeSharkSurfaceCacheFrame();
	R_RenderScene();""",
    })
    context = output / "r_context.c"
    adapt(context, context, {
        "\ttr.map_unload = true;": "\ttr.map_unload = true;\n\tR_LakeSharkSurfaceCacheUnloaded();",
    })


def optimize_vertex_and_clip(source_dir, output):
    tri = source_dir / "r_triapi.c"
    text = tri.read_text(encoding="utf-8")
    start = text.index("void GAME_EXPORT TriTexCoord2f( float u, float v )")
    end = text.index("\n\n/*", start)
    adapt(tri, output / tri.name, {text[start:end]: """static inline short R_ScaleModelUV( float coord, int dimension )
{
	if( coord >= 0 && coord <= 1 )
	{
		coord = bound( 0.01f, coord, 0.99f );
		const float product = coord * dimension;
		const int texel = (int)product;
		// Correct a rounded-up integer to match the original double calculation.
		return texel - ( (float)texel == product && __builtin_fmaf( coord, dimension, -product ) < 0 );
	}
	coord = fmodf( coord, 10 );
	if( !( coord < 1000 && coord > -1000 ))
		return dimension * (double)0.01f;
	// Scrolling beam and sprite coordinates land here every vertex, and the
	// double wrap below is soft-float. Wrap in float (within 2^-24 of the double
	// value) and keep the answer only when it is clear of a texel edge or the
	// clamp edges by far more than that error; otherwise take the exact path.
	float wf = coord;
	while( wf < 0 ) wf += 1;
	while( wf > 1 ) wf -= 1;
	if( wf > 0.0101f && wf < 0.9899f )
	{
		const float pf = wf * dimension;
		const float frac = pf - (int)pf;
		if( frac > 0.001f && frac < 0.999f )
			return (short)(int)pf;
	}
	else if( wf < 0.0099f || wf > 0.9901f )
	{
		static int clamp_dimension = -1;
		static short clamp_low, clamp_high;
		if( dimension != clamp_dimension )
		{
			clamp_dimension = dimension;
			// The renderer builds with -fsingle-precision-constant: bound()
			// below multiplies by the float constants widened to double.
			clamp_low = dimension * (double)0.01f;
			clamp_high = dimension * (double)0.99f;
		}
		return wf < 0.5f ? clamp_low : clamp_high;
	}
	double wrapped = coord;
	while( wrapped < 0 ) wrapped += 1;
	while( wrapped > 1 ) wrapped -= 1;
	return dimension * bound( 0.01, wrapped, 0.99 );
}

void GAME_EXPORT TriTexCoord2f( float u, float v )
{
	s = R_ScaleModelUV( u, r_affinetridesc.skinwidth );
	t = R_ScaleModelUV( v, r_affinetridesc.skinheight );
}"""})

    projected = output / tri.name
    text = projected.read_text(encoding="utf-8")
    start = text.index("void GAME_EXPORT TriVertex3f( float x, float y, float z )")
    end = text.index("\n\n/*", start)
    vertex = text[start:end].replace(
        "void GAME_EXPORT TriVertex3f( float x, float y, float z )",
        "static void R_SubmitTriVertex( float x, float y, float z, const finalvert_t *projected )",
    )
    for slot in ("vertcount", "n"):
        vertex = vertex.replace(
            f"R_SetupFinalVert( &triv[{slot}], x, y, z, light << 8, s, t );",
            f"R_AssignTriVertex( &triv[{slot}], x, y, z, projected );",
        )
    adapt(projected, projected, {text[start:end]: """static inline void R_AssignTriVertex(
	finalvert_t *vertex, float x, float y, float z, const finalvert_t *projected )
{
	if( projected )
	{
		*vertex = *projected;
		vertex->l = light << 8;
		vertex->s = s << 16;
		vertex->t = t << 16;
	}
	else
		R_SetupFinalVert( vertex, x, y, z, light << 8, s, t );
}

""" + vertex + """

void GAME_EXPORT TriVertex3f( float x, float y, float z )
{
	R_SubmitTriVertex( x, y, z, NULL );
}

enum { STUDIO_PROJECTION_SLOTS = 512 };
static struct
{
	unsigned int epoch, index;
	finalvert_t vertex;
} studio_projection[STUDIO_PROJECTION_SLOTS];
static unsigned int studio_projection_epoch;

void R_BeginStudioProjection( void )
{
	if( ++studio_projection_epoch == 0 )
	{
		memset( studio_projection, 0, sizeof( studio_projection ) );
		studio_projection_epoch = 1;
	}
}

// Each worker owns its indices. Never wrap into another worker's slot.
void R_PreprojectStudioVertex( const float *xyz, unsigned int index )
{
	if( index >= STUDIO_PROJECTION_SLOTS )
		return;
	R_SetupFinalVert( &studio_projection[index].vertex, xyz[0], xyz[1], xyz[2], 0, 0, 0 );
	studio_projection[index].index = index;
	studio_projection[index].epoch = studio_projection_epoch;
}

void R_EmitStudioVertex( const float *xyz, unsigned int index )
{
	if( vid.is2d )
	{
		TriVertex3f( xyz[0], xyz[1], xyz[2] );
		return;
	}
	const unsigned int slot = index & ( STUDIO_PROJECTION_SLOTS - 1 );
	if( studio_projection[slot].index != index ||
		studio_projection[slot].epoch != studio_projection_epoch )
	{
		R_SetupFinalVert( &studio_projection[slot].vertex, xyz[0], xyz[1], xyz[2], 0, 0, 0 );
		studio_projection[slot].index = index;
		studio_projection[slot].epoch = studio_projection_epoch;
	}
	R_SubmitTriVertex( 0, 0, 0, &studio_projection[slot].vertex );
}"""})

    studio = source_dir / "r_studio.c"
    adapt(studio, output / studio.name, {
        "void R_StudioDrawPoints( void )\n{":
            "void R_StudioDrawPoints( void )\n{\n\tR_BeginStudioProjection();",
        "TriTexCoord2f( ptricmds[2] * s, ptricmds[3] * t );\n\t\t\tTriVertex3fv( g_studio.verts[ptricmds[0]] );":
            "TriTexCoord2f( ptricmds[2] * s, ptricmds[3] * t );\n\t\t\tR_EmitStudioVertex( g_studio.verts[ptricmds[0]], ptricmds[0] );",
    })

    bsp = source_dir / "r_bsp.c"
    adapt(bsp, output / bsp.name, {
        """#if XASH_LOW_MEMORY
unsigned short r_leafkeys[MAX_MAP_LEAFS];
#else
int r_leafkeys[MAX_MAP_LEAFS];
#endif""": """leafkey_t *r_leafkeys;
static const model_t *leafkey_world;

void R_ForgetLeafKeys( const model_t *mod )
{
	if( leafkey_world == mod )
	{
		// The engine releases the owning model pool after this callback.
		leafkey_world = NULL;
		r_leafkeys = NULL;
	}
}

static void R_SetupLeafKeys( model_t *world )
{
	if( leafkey_world == world ) return;

	// numleafs on a published world is the visibility count. Brush leaves
	// outside that count can still be reached through the BSP's child links.
	size_t count = 1;
	for( int i = 0; i < world->numnodes; ++i )
	{
		for( int side = 0; side < 2; ++side )
		{
			mnode_t *child = node_child( &world->nodes[i], side, world );
			if( child->contents >= 0 ) continue;
			size_t index = (mleaf_t *)child - world->leafs;
			if( index >= MAX_MAP_LEAFS )
			{
				gEngfuncs.Host_Error( "BSP leaf index exceeds renderer limit" );
				return;
			}
			if( count <= index ) count = index + 1;
		}
	}
	r_leafkeys = Mem_Calloc( world->mempool, count * sizeof( *r_leafkeys ));
	leafkey_world = world;
}""",
        "RI.currentmodel = WORLDMODEL;": "RI.currentmodel = WORLDMODEL;\n\tR_SetupLeafKeys( RI.currentmodel );",
        "double d, dot;": "float dot;",
        """d = DotProduct( rejectpt, qfrustum.view_clipplanes[i].normal );
			d -= qfrustum.view_clipplanes[i].dist;

			if( d <= 0 )""":
            """if( DotProduct( rejectpt, qfrustum.view_clipplanes[i].normal ) <= qfrustum.view_clipplanes[i].dist )""",
        """d = DotProduct( acceptpt, qfrustum.view_clipplanes[i].normal );
			d -= qfrustum.view_clipplanes[i].dist;

			if( d >= 0 )""":
            """if( DotProduct( acceptpt, qfrustum.view_clipplanes[i].normal ) >= qfrustum.view_clipplanes[i].dist )""",
    })
    context = source_dir / "r_context.c"
    adapt(context, output / context.name, {
        "static void Mod_BrushUnloadTextures( model_t *mod )": """static void R_ReleaseSkyFaces( void )
{
	for( int i = 0; i < SKYBOX_MAX_SIDES; ++i )
	{
		int handle = tr.skyboxTextures[i];
		tr.skyboxTextures[i] = 0;
		if( handle <= 0 || handle >= MAX_TEXTURES || handle == tr.defaultTexture )
			continue;
		// The same handle may appear on multiple faces.
		for( int j = i + 1; j < SKYBOX_MAX_SIDES; ++j )
			if( tr.skyboxTextures[j] == handle ) tr.skyboxTextures[j] = 0;
		if( R_GetTexture( handle )->skyboxOnly )
			GL_FreeTexture( handle );
	}
}

static void Mod_BrushUnloadTextures( model_t *mod )""",
        "gEngfuncs.Con_Printf( \"Unloading world\\n\" );": """if( FBitSet( mod->flags, MODEL_WORLD ))
		R_ReleaseSkyFaces();
	gEngfuncs.Con_Printf( "Unloading world\\n" );""",
        """	// TODO: R_UnloadSkybox();
	if( !skyboxTextures )
	{
		memset( tr.skyboxTextures, 0, sizeof( tr.skyboxTextures ));""": """	if( !skyboxTextures )
	{
		R_ReleaseSkyFaces();""",
        "Mod_UnloadTextures( mod );": "R_ForgetLeafKeys( mod );\n\t\tMod_UnloadTextures( mod );",
        "// Mod_StudioUnloadTextures( mod->cache.data );": "Mod_StudioUnloadTextures( mod->cache.data );",
        "return R_GetTexture( texnum )->name;": """static const char emptyName[2] = { 0 };
	const char *name = R_GetTexture( texnum )->name;
	return name ? name : emptyName;""",
    })


def single_precision_rounding(source_dir, output):
    # The P4 FPU is single precision. floor/ceil of a float expression promote
    # to soft-float double; floorf/ceilf return the same integers.
    poly = output / "r_polyse.c"
    adapt(poly, poly, {
        "x = floor( numer / denom );": "x = floorf( numer / denom );",
        "r = (int)floor( numer - ( x * denom ));": "r = (int)floorf( numer - ( x * denom ));",
        "x = floor( -numer / denom );": "x = floorf( -numer / denom );",
        "r = (int)floor( -numer - ( x * denom ));": "r = (int)floorf( -numer - ( x * denom ));",
        # Every front-facing triangle rounds two light gradients. fcvt.w.s with
        # round-up gives the integer ceilf would; out of range and NaN saturate
        # the same way as the truncating conversion of ceilf's result.
        "ceil(( t1 * p01_minus_p21 - t0 * p11_minus_p21 ) * xstepdenominv );":
            "R_CeilToInt(( t1 * p01_minus_p21 - t0 * p11_minus_p21 ) * xstepdenominv );",
        "ceil(( t1 * p00_minus_p20 - t0 * p10_minus_p20 ) * ystepdenominv );":
            "R_CeilToInt(( t1 * p00_minus_p20 - t0 * p10_minus_p20 ) * ystepdenominv );",
        "static void FloorDivMod( float numer, float denom, int *quotient, int *rem )":
            """static inline int R_CeilToInt( float value )
{
#if defined( __riscv ) && defined( __riscv_flen )
	int result;
	__asm__( "fcvt.w.s %0, %1, rup" : "=r"( result ) : "f"( value ));
	return result;
#else
	return (int)ceilf( value );
#endif
}

static void FloorDivMod( float numer, float denom, int *quotient, int *rem )""",
    })
    adapt(source_dir / "r_rast.c", output / "r_rast.c", {
        "ceilv0 = (int) ceil( v0 );": "ceilv0 = (int) ceilf( v0 );",
        "r_ceilv1 = (int) ceil( r_v1 );": "r_ceilv1 = (int) ceilf( r_v1 );",
    })
    # Per vertex and local light: hardware fsqrt.s instead of soft sqrt + divide.
    studio = output / "r_studio.c"
    adapt(studio, studio, {
        "( r2 * sqrt( r2 ))": "( r2 * sqrtf( r2 ))",
    })


SINCOS_DOUBLE = "\t*sine = sin( radians );\n\t*cosine = cos( radians );"
SINCOS_FLOAT = "\t*sine = sinf( radians );\n\t*cosine = cosf( radians );"


# Vector lengths and normals took sqrt of a float in double (soft-float). For a
# float argument, sqrtf equals (float)sqrt exactly; the length macros become float.
FLOAT_SQRT = {
    "#define VectorLength(a) ( sqrt( DotProduct( a, a )))":
        "#define VectorLength(a) ( sqrtf( DotProduct( a, a )))",
    "#define VectorDistance(a, b) (sqrt( VectorDistance2( a, b )))":
        "#define VectorDistance(a, b) (sqrtf( VectorDistance2( a, b )))",
    "#define VectorNormalize( v ) { float ilength = (float)sqrt(DotProduct((v), (v)));":
        "#define VectorNormalize( v ) { float ilength = sqrtf(DotProduct((v), (v)));",
    "#define VectorNormalize2( v, dest ) {float ilength = (float)sqrt(DotProduct((v),(v)));":
        "#define VectorNormalize2( v, dest ) {float ilength = sqrtf(DotProduct((v),(v)));",
}


def float_sincos(root, output):
    # SinCos takes and returns floats but called double sin/cos, which are
    # soft-float on the P4. The output directory is first on the include path.
    adapt(root / "public/xash3d_mathlib.h", output / "xash3d_mathlib.h",
          {SINCOS_DOUBLE: SINCOS_FLOAT, **FLOAT_SQRT})


def fast_skybox(output):
    # The skybox is sampled per pixel. Face selection used fabs() on floats,
    # which promotes to soft-float double on the P4 three times per pixel, and
    # every pixel looked its face texture up by handle. Use fabsf (identical
    # results: the float-to-double conversion is exact), inline the same
    # projection and divides, and fetch the six faces once per surface.
    edge = output / "r_edge.c"
    adapt(edge, edge, {
        "static void D_SkyboxFillSurface( surf_t *surf )\n{\n": """static inline int D_SkyboxAxisFast( const float *dir )
{
	const float av0 = fabsf( dir[0] ), av1 = fabsf( dir[1] ), av2 = fabsf( dir[2] );

	if( av0 > av1 && av0 > av2 )
		return ( dir[0] < 0 ) ? 1 : 0;
	else if( av1 > av2 && av1 > av0 )
		return ( dir[1] < 0 ) ? 3 : 2;
	return ( dir[2] < 0 ) ? 5 : 4;
}

static inline pixel_t D_SkyboxSampleFast( const float *dir, const image_t *const faces[SKYBOX_MAX_SIDES] )
{
	const int axis = D_SkyboxAxisFast( dir );
	int j = vec_to_st[axis][2];
	const float dv = ( j > 0 ) ? dir[j - 1] : -dir[-j - 1];

	if( dv == 0.0f )
		return 0;

	j = vec_to_st[axis][0];
	float s = ( j < 0 ) ? -dir[-j - 1] / dv : dir[j - 1] / dv;
	j = vec_to_st[axis][1];
	float t = ( j < 0 ) ? -dir[-j - 1] / dv : dir[j - 1] / dv;

	s = ( s + 1.0f ) * 0.5f;
	t = 1.0f - ( t + 1.0f ) * 0.5f;
	s = bound( 0.0f, s, 1.0f );
	t = bound( 0.0f, t, 1.0f );

	const image_t *tex = faces[axis];
	const int tx = Q_min((int)( s * tex->width ), tex->width - 1 );
	const int ty = Q_min((int)( t * tex->height ), tex->height - 1 );
	return tex->pixels[0][ty * tex->width + tx];
}

static void D_SkyboxFillSurface( surf_t *surf )
{
	// Skies like Xen's "black" are one colour on every face: fill those spans
	// flat. The check rescans the faces only when the skybox changes.
	static int known_ids[SKYBOX_MAX_SIDES];
	static int flat_color = -1;
	const image_t *faces[SKYBOX_MAX_SIDES];
	qboolean same = true;
	for( int i = 0; i < SKYBOX_MAX_SIDES; i++ )
	{
		const int id = tr.skyboxTextures[r_skyTexOrder[i]];
		faces[i] = R_GetTexture( id );
		if( id != known_ids[i] )
			same = false;
	}
	if( !same )
	{
		flat_color = faces[0]->pixels[0] ? faces[0]->pixels[0][0] : -1;
		for( int i = 0; i < SKYBOX_MAX_SIDES; i++ )
		{
			known_ids[i] = tr.skyboxTextures[r_skyTexOrder[i]];
			const pixel_t *p = faces[i]->pixels[0];
			const int n = faces[i]->width * faces[i]->height;
			for( int k = 0; flat_color >= 0 && k < n; k++ )
				if( !p || p[k] != flat_color )
					flat_color = -1;
		}
	}
	if( flat_color >= 0 )
	{
		for( espan_t *span = surf->spans; span; span = span->pnext )
		{
			pixel_t *pdest = d_viewbuffer + r_screenwidth * span->v + span->u;
			for( int u = 0; u < span->count; u++ )
				pdest[u] = (pixel_t)flat_color;
		}
		return;
	}

""",
        "\t\t\tpdest[u] = D_SkyboxSample( dir );\n": "\t\t\tpdest[u] = D_SkyboxSampleFast( dir, faces );\n",
    })


def occlude_studio_models(output):
    # A model wholly behind world geometry already drawn into the depth buffer
    # costs bones, lighting and triangles for no pixels. Project its world box
    # with the alias view transform and skip it only when every depth sample
    # under the widened rectangle is nearer than the box's nearest corner pulled
    # 10% closer. The view model, non-opaque models and boxes crossing the
    # camera plane are always drawn. r_studio_occlusion: 0 off, 1 count only, 2 cull.
    studio = output / "r_studio.c"
    adapt(studio, studio, {
        "static qboolean R_StudioComputeBBox( vec3_t bbox[8] )\n": """// Defined by the port (video_esp32.c) so diagnostics can read and set them.
extern int r_studio_occlusion;
extern unsigned xash_studio_tested, xash_studio_hidden;

static qboolean R_StudioOccluded( const vec3_t mins, const vec3_t maxs )
{
	cl_entity_t *e = RI.currententity;
	if( !d_pzbuffer || e == tr.viewent || e->curstate.rendermode != kRenderNormal )
		return false;
	float umin = 1e9f, umax = -1e9f, vmin = 1e9f, vmax = -1e9f, znear = 1e9f;
	for( int i = 0; i < 8; i++ )
	{
		vec3_t corner, local;
		corner[0] = ( i & 1 ) ? mins[0] : maxs[0];
		corner[1] = ( i & 2 ) ? mins[1] : maxs[1];
		corner[2] = ( i & 4 ) ? mins[2] : maxs[2];
		VectorSubtract( corner, RI.rvp.vieworigin, local );
		const float z = DotProduct( local, RI.vforward );
		if( z < 8.0f )
			return false;
		const float x = DotProduct( local, RI.vright ), y = -DotProduct( local, RI.vup );
		const float u = x * aliasxscale / z + aliasxcenter, v = y * aliasyscale / z + aliasycenter;
		if( u < umin ) umin = u;
		if( u > umax ) umax = u;
		if( v < vmin ) vmin = v;
		if( v > vmax ) vmax = v;
		if( z < znear ) znear = z;
	}
	int x0 = (int)umin - 2, x1 = (int)umax + 2, y0 = (int)vmin - 2, y1 = (int)vmax + 2;
	if( x0 < 0 ) x0 = 0;
	if( y0 < 0 ) y0 = 0;
	if( x1 > (int)d_zwidth - 1 ) x1 = (int)d_zwidth - 1;
	if( y1 > vid.height - 1 ) y1 = vid.height - 1;
	if( x0 > x1 || y0 > y1 )
		return false;
	const int nearest = (int)( (float)0x8000 / ( znear * 0.9f ));
	for( int y = y0; y <= y1; y++ )
	{
		const short *row = d_pzbuffer + y * d_zwidth;
		for( int x = x0; x <= x1; x++ )
			if( row[x] <= nearest )
				return false;
	}
	return true;
}

static qboolean R_StudioComputeBBox( vec3_t bbox[8] )
""",
        "\t\treturn false;  // model culled\n": """\t\treturn false;  // model culled
	if( !bbox && r_studio_occlusion )
	{
		xash_studio_tested++;
		if( R_StudioOccluded( studio_mins, studio_maxs ))
		{
			xash_studio_hidden++;
			if( r_studio_occlusion == 2 )
				return false;
		}
	}
""",
    })


def clip_brush_faces(output):
    # A large moving brush (the tram) straddles several leaves. Reject a
    # whole face before splitting it into those leaves, using the very same
    # model-space planes as R_RenderBmodelFace. Leave a margin for roundoff.
    # Projecting edge endpoints is a hot path. Keep the subtracted vector
    # in registers across the three dot products from r_misc.c.
    rast = output / "r_rast.c"
    adapt(rast, rast, {
        "static void R_EmitEdge( mvertex_t *pv0, mvertex_t *pv1 )":
            """static inline void R_EdgeTransform( const vec3_t in, vec3_t out )
{
	out[0] = DotProduct( in, RI.vright );
	out[1] = DotProduct( in, RI.vup );
	out[2] = DotProduct( in, RI.vforward );
}

static void R_EmitEdge( mvertex_t *pv0, mvertex_t *pv1 )""",
        "\n\t\tTransformVector( local, transformed );": "\n\t\tR_EdgeTransform( local, transformed );",
        "\n\tTransformVector( local, transformed );": "\n\tR_EdgeTransform( local, transformed );",
    })
    bsp = output / "r_bsp.c"
    adapt(bsp, bsp, {
        "static void R_RecursiveClipBPoly( model_t *mod, bedge_t *pedges, mnode_t *pnode, msurface_t *psurf )":
            """static qboolean R_BrushFaceOutside( const bedge_t *edges, int count )
{
	for( unsigned mask = r_clipflags & 15; mask; mask &= mask - 1 )
	{
		const clipplane_t *plane = &qfrustum.view_clipplanes[__builtin_ctz( mask )];
		int j = 0;
		// Every vertex is the start of an edge in the closed winding.
		while( j < count && DotProduct( edges[j].v[0]->position, plane->normal ) < plane->dist - 0.125f )
			++j;
		if( j == count )
			return true;
	}
	return false;
}

static void R_RecursiveClipBPoly( model_t *mod, bedge_t *pedges, mnode_t *pnode, msurface_t *psurf )""",
        "R_RecursiveClipBPoly( pmodel, pbedge, topnode, psurf );":
            """if( !R_BrushFaceOutside( pbedge, j ))
			R_RecursiveClipBPoly( pmodel, pbedge, topnode, psurf );""",
        "// clip edges to BSP plane":
            """// Adjacent edges of the input winding share a vertex. After a split
	// the list may be reversed or disconnected, so check identity first.
	mvertex_t *previous = NULL;
	float previous_dist = 0;
	// clip edges to BSP plane""",
        "lastdist = DotProduct( plastvert->position, tplane.normal )":
            "lastdist = plastvert == previous ? previous_dist : DotProduct( plastvert->position, tplane.normal )",
        "dist = DotProduct( pvert->position, tplane.normal ) - tplane.dist;":
            """dist = DotProduct( pvert->position, tplane.normal ) - tplane.dist;
		previous = pvert;
		previous_dist = dist;""",
    })


def defer_studio_attributes(output):
    # A studio vertex's colour and texture coordinate were computed for every
    # strip vertex, although most triangles are then rejected as back faces or
    # off screen. In normal render mode they set no TriAPI state the rasterizer
    # reads, so evaluate them when a triangle first needs them, with the same
    # functions, and leave the last vertex's state current after each mesh.
    header = output / "r_local.h"
    adapt(header, header, {
        "void R_EmitStudioVertex( const float *xyz, unsigned int index );":
            """void R_EmitStudioVertex( const float *xyz, unsigned int index );
void R_BeginStudioDeferredMesh( void ( *resolve )( const short *cmd ));
void R_DrawDeferredRun( const vec3_t *verts, const short *cmd, int count );""",
    })
    tri = output / "r_triapi.c"
    adapt(tri, tri, {
        "\tR_SubmitTriVertex( 0, 0, 0, &studio_projection[slot].vertex );\n}":
            """\tR_SubmitTriVertex( 0, 0, 0, &studio_projection[slot].vertex );
}

static void ( *studio_resolve )( const short *cmd );
static const finalvert_t *triv_pos[3];
static const short *triv_cmd[3]; // command of a vertex whose l, s, t are not set yet

void R_BeginStudioDeferredMesh( void ( *resolve )( const short *cmd ))
{
	studio_resolve = resolve;
	triv_cmd[0] = triv_cmd[1] = triv_cmd[2] = NULL;
}

static void R_ResolveStudioVertex( int slot )
{
	const short *cmd = triv_cmd[slot];
	if( !cmd )
		return;
	triv_cmd[slot] = NULL;
	if( triv_pos[slot] != &triv[slot] )
	{
		triv[slot] = *triv_pos[slot];
		triv_pos[slot] = &triv[slot];
	}
	studio_resolve( cmd );
	triv[slot].l = light << 8;
	triv[slot].s = s << 16;
	triv[slot].t = t << 16;
}

static void R_RenderStudioTriangle( int a, int b, int c )
{
	const finalvert_t *fa = triv_pos[a], *fb = triv_pos[b], *fc = triv_pos[c];

	if( fa->flags & fb->flags & fc->flags )
		return; // R_RenderTriangle draws nothing
	if( !( fa->flags | fb->flags | fc->flags ))
	{
		// The tests R_DrawTriangle makes before it reads any attribute.
		const int dv0_ab = fa->u - fb->u, dv1_ab = fa->v - fb->v;
		if( !( dv0_ab | dv1_ab ))
			return;
		const int dv0_ac = fa->u - fc->u, dv1_ac = fa->v - fc->v;
		if( !( dv0_ac | dv1_ac ))
			return;
		if( dv0_ac * dv1_ab - dv0_ab * dv1_ac >= 0 )
			return;
	}
	R_ResolveStudioVertex( a );
	R_ResolveStudioVertex( b );
	R_ResolveStudioVertex( c );
	R_RenderTriangle( &triv[a], &triv[b], &triv[c] );
}

static inline __attribute__((always_inline)) void R_EmitStudioVertexDeferred( const float *xyz, unsigned int index, const short *cmd )
{
	// Keep each projection live until the strip or fan releases it.
	const int dst = mode == TRI_TRIANGLE_STRIP ? n : vertcount;
	if( index < STUDIO_PROJECTION_SLOTS )
	{
		if( studio_projection[index].epoch != studio_projection_epoch ||
			studio_projection[index].index != index )
			R_PreprojectStudioVertex( xyz, index );
		triv_pos[dst] = &studio_projection[index].vertex;
	}
	else
	{
		R_SetupFinalVert( &triv[dst], xyz[0], xyz[1], xyz[2], 0, 0, 0 );
		triv_pos[dst] = &triv[dst];
	}
	triv_cmd[dst] = cmd;
	++vertcount;
	if( mode == TRI_TRIANGLE_STRIP )
	{
		if( ++n == 3 ) n = 0;
		if( vertcount >= 3 )
		{
			if( vertcount & 1 )
				R_RenderStudioTriangle( 0, 1, 2 );
			else
				R_RenderStudioTriangle( 2, 1, 0 );
		}
	}
	else if( vertcount == 3 )
	{
		R_RenderStudioTriangle( 0, 1, 2 );
		if( mode == TRI_TRIANGLE_FAN )
		{
			triv_pos[1] = triv_pos[2];
			if( triv_pos[1] == &triv[2] )
			{
				triv[1] = triv[2];
				triv_pos[1] = &triv[1];
			}
			triv_cmd[1] = triv_cmd[2];
			vertcount = 2;
		}
		else vertcount = 0;
	}
}

// Consume a whole fan or strip here. Keep the ring and the projection cache
// in the same translation unit, without a cross-file call for every vertex.
void R_DrawDeferredRun( const vec3_t *verts, const short *cmd, int count )
{
	for( ; count > 0; --count, cmd += 4 )
		R_EmitStudioVertexDeferred( verts[cmd[0]], cmd[0], cmd );
}""",
    })
    studio = output / "r_studio.c"
    text = studio.read_text(encoding="utf-8")
    start = text.index("static void R_StudioDrawNormalMesh( short *ptricmds, vec3_t *pstudionorms, float s, float t )")
    end = text.index("\n}\n", start) + 3
    light_strength = "R_LightStrength( pvertbone[i], pstudioverts[i], g_studio.lightpos[i] );"
    if text.count(light_strength) != 2:
        raise ValueError("Unexpected studio light strength calls")
    adapt(studio, studio, {
        text[start:end]: """static vec3_t *studio_mesh_norms;
static float studio_mesh_s, studio_mesh_t;

static void R_StudioResolveVertex( const short *ptricmds )
{
	R_StudioSetColorBegin( (short *)ptricmds, studio_mesh_norms );
	TriTexCoord2f( ptricmds[2] * studio_mesh_s, ptricmds[3] * studio_mesh_t );
}

static void R_StudioDrawNormalMesh( short *ptricmds, vec3_t *pstudionorms, float s, float t )
{
	const qboolean deferred = !vid.is2d && vid.rendermode == kRenderNormal;
	const short *last = NULL;
	int   i;

	if( deferred )
	{
		studio_mesh_norms = pstudionorms;
		studio_mesh_s = s;
		studio_mesh_t = t;
		R_BeginStudioDeferredMesh( R_StudioResolveVertex );
	}

	while(( i = *( ptricmds++ )))
	{
		if( i < 0 )
		{
			TriBegin( TRI_TRIANGLE_FAN );
			i = -i;
		}
		else
			TriBegin( TRI_TRIANGLE_STRIP );

		if( deferred )
		{
			R_DrawDeferredRun( g_studio.verts, ptricmds, i );
			ptricmds += 4 * i;
			last = ptricmds - 4;
			TriEnd();
			continue;
		}
		for( ; i > 0; i--, ptricmds += 4 )
		{
			R_StudioSetColorBegin( ptricmds, pstudionorms );

			TriTexCoord2f( ptricmds[2] * s, ptricmds[3] * t );
			R_EmitStudioVertex( g_studio.verts[ptricmds[0]], ptricmds[0] );
		}

		TriEnd();
	}

	// The eager loop left the last vertex's colour and texture coordinate set.
	if( last )
		R_StudioResolveVertex( last );
}
""",
    })
    # With no local lights R_LightStrength only stamps the bone's light age,
    # and a stale age just makes a later call recompute the bone positions.
    text = studio.read_text(encoding="utf-8")
    studio.write_text(text.replace(light_strength, "if( g_studio.numlocallights )\n\t\t\t\t" + light_strength),
                      encoding="utf-8")


def studio_light_table(output):
    # Every studio normal ended in LightToTexGamma( illum * 4 ) / 1023.0f: a
    # float divide per normal on a value that only depends on an index 0..1023.
    # Build those 1024 results once per frame; the per-normal result is identical.
    studio = output / "r_studio.c"
    adapt(studio, studio, {
        "static void R_StudioLighting( float *lv, int bone, int flags, vec3_t normal )\n{\n":
            """static float studio_light_table[1024];
static int studio_light_frame = -1;

static void R_StudioLightTable( void )
{
	for( uint i = 0; i < 1024; i++ )
		studio_light_table[i] = LightToTexGamma( i ) / 1023.0f;
	studio_light_frame = tr.realframecount;
}

static void R_StudioLighting( float *lv, int bone, int flags, vec3_t normal )
{
""",
        "\t*lv = LightToTexGamma( illum * 4 ) / 1023.0f;\n":
            """	if( unlikely( studio_light_frame != tr.realframecount ))
		R_StudioLightTable();
	const uint index = illum * 4;	// as LightToTexGamma's argument conversion
	*lv = index < 1024 ? studio_light_table[index] : 0.0f;
""",
    })


def parallel_studio_vertices(output):
    # Core 1 is idle most of a frame. Split the per-vertex bone transform and the
    # per-normal lighting of large submodels across both cores (the port's
    # xash_parallel_for). Each item writes only its own output slot. Paths with
    # per-bone lazy caches (local dynamic lights, chrome) and bone-weighted
    # models stay serial. Same functions, same inputs: identical results.
    studio = output / "r_studio.c"
    adapt(studio, studio, {
        "static void R_StudioSetColorBegin( short *ptricmds, vec3_t *pstudionorms )\n{":
            """// Lighting depends on the normal's original mesh flags, even
// when texture sorting changes draw order. Save them in normal order.
static int pending_light[MAXSTUDIOVERTS];
static const byte *normal_bones;

static void R_StudioSetColorBegin( short *ptricmds, vec3_t *pstudionorms )
{
	const int index = ptricmds[1];
	if( pending_light[index] != -1 )
	{
		float value;
		R_StudioLighting( &value, normal_bones[index], pending_light[index], pstudionorms[index] );
		VectorScale( g_studio.lightcolor, value, g_studio.lightvalues[index] );
		pending_light[index] = -1;
	}""",
        "\t// fill in sortedmesh info": """	// Clear the eager meshes too, including chrome and weighted models.
		if( j == 0 ) normal_bones = pnormbone;
		memset( pending_light + k, -1, pmesh[j].numnorms * sizeof( pending_light[0] ));

		// fill in sortedmesh info""",
        "static void R_StudioDrawPoints( void )\n{\n": """// Port (video_esp32.c): fn over [0, count) on both cores, chunk items at a time.
extern void xash_parallel_for( void (*fn)( void *, int, int ), void *context, int count, int chunk );

static struct
{
	byte   *vertbone;
	vec3_t *verts;
	byte   *normbone;
	vec3_t *norms;
	int    flags;
	int    first;
	qboolean preproject;
} studio_par;

extern void R_PreprojectStudioVertex( const float *xyz, unsigned int index );

static void R_StudioTransformRange( void *context, int begin, int end )
{
	(void)context;
	for( int i = begin; i < end; i++ )
	{
		Matrix3x4_VectorTransform( g_studio.bonestransform[studio_par.vertbone[i]], studio_par.verts[i], g_studio.verts[i] );
		if( studio_par.preproject )
			R_PreprojectStudioVertex( g_studio.verts[i], i );
	}
}

static void R_StudioLightRange( void *context, int begin, int end )
{
	(void)context;
	for( int i = begin; i < end; i++ )
	{
		float lv;
		R_StudioLighting( &lv, studio_par.normbone[i], studio_par.flags, studio_par.norms[i] );
		VectorScale( g_studio.lightcolor, lv, g_studio.lightvalues[studio_par.first + i] );
	}
}

static void R_StudioDrawPoints( void )
{
""",
        """		for( i = 0; i < m_pSubModel->numverts; i++ )
		{
			Matrix3x4_VectorTransform( g_studio.bonestransform[pvertbone[i]], pstudioverts[i], g_studio.verts[i] );
			if( g_studio.numlocallights )
				R_LightStrength( pvertbone[i], pstudioverts[i], g_studio.lightpos[i] );
		}
""": """		if( !g_studio.numlocallights )
		{
			studio_par.vertbone = pvertbone;
			studio_par.verts = pstudioverts;
			studio_par.preproject = !vid.is2d && RI.currententity->curstate.renderfx != kRenderFxGlowShell;
			xash_parallel_for( R_StudioTransformRange, NULL, m_pSubModel->numverts, 64 );
		}
		else for( i = 0; i < m_pSubModel->numverts; i++ )
		{
			Matrix3x4_VectorTransform( g_studio.bonestransform[pvertbone[i]], pstudioverts[i], g_studio.verts[i] );
			if( g_studio.numlocallights )
				R_LightStrength( pvertbone[i], pstudioverts[i], g_studio.lightpos[i] );
		}
""",
        """		else
		{
			for( i = 0; i < pmesh[j].numnorms; i++, k++, pstudionorms++, pnormbone++ )
			{
				if( FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ))""": """		else if( !vid.is2d && vid.rendermode == kRenderNormal &&
			!FBitSet( g_nFaceFlags, STUDIO_NF_CHROME | STUDIO_NF_UV_COORDS ) &&
			!FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ))
		{
			// Light a normal on first use by a surviving triangle.
			for( i = 0; i < pmesh[j].numnorms; ++i )
				pending_light[k + i] = g_nFaceFlags;
			k += pmesh[j].numnorms;
			pstudionorms += pmesh[j].numnorms;
			pnormbone += pmesh[j].numnorms;
		}
		else if( pmesh[j].numnorms > 64 && !FBitSet( g_nFaceFlags, STUDIO_NF_CHROME )
			&& !FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ))
		{
			// R_StudioLighting rebuilds its gamma table lazily: do it before the split.
			if( studio_light_frame != tr.realframecount )
				R_StudioLightTable();
			studio_par.normbone = pnormbone;
			studio_par.norms = pstudionorms;
			studio_par.flags = g_nFaceFlags;
			studio_par.first = k;
			xash_parallel_for( R_StudioLightRange, NULL, pmesh[j].numnorms, 32 );
			k += pmesh[j].numnorms;
			pstudionorms += pmesh[j].numnorms;
			pnormbone += pmesh[j].numnorms;
		}
		else
		{
			for( i = 0; i < pmesh[j].numnorms; i++, k++, pstudionorms++, pnormbone++ )
			{
				if( FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ))""",
    })


def cache_entity_lighting(source_dir, output):
    # R_EntityDynamicLight runs for every visible studio model every frame: a sky
    # probe (an engine trace plus a surface trace) and up to six light probes,
    # each of which walks the world BSP and then every brush model in the
    # snapshot. The world never moves, so a model that has not moved repeats the
    # same world probes; only lightstyle scales differ between frames.
    adapt(source_dir / "ref_light.c", output / "ref_light.c", {
        "static float\tg_trace_fraction;\n": """static float\tg_trace_fraction;
static const msurface_t\t*g_trace_surf;\t// surface of the last lightmap hit
static const color24\t*g_trace_lm;\t// its luxel, NULL when it has no samples
static int\tg_trace_lmsize;\t\t// luxels per lightstyle map

// World probes repeat each frame for a model that has not moved. The world BSP,
// surfaces and lightmaps are fixed for a map, so a probe lands on the same luxel;
// store the luxel and weight it with the current lightstyles. R_NewMap clears.
#define LIGHT_PROBES\t\t256
#define LIGHT_PROBE_SURFACE\t1
#define LIGHT_PROBE_POINT\t2

typedef struct
{
\tconst model_t\t*model;
\tconst msurface_t\t*surf;
\tconst color24\t*lm;
\tvec3_t\t\tstart, end;
\tvec3_t\t\tlightspot;
\tfloat\t\tfraction;
\tint\t\tlmsize;
\tbyte\t\tkind;
\tbyte\t\thit;
} light_probe_t;

static light_probe_t r_light_probes[LIGHT_PROBES];

void R_ClearLightProbes( void )
{
\tmemset( r_light_probes, 0, sizeof( r_light_probes ));
}

static light_probe_t *R_LightProbe( int kind, const model_t *model, const vec3_t start, const vec3_t end, qboolean *found )
{
\tunsigned int hash = 2166136261u ^ (unsigned int)kind;

\tfor( int i = 0; i < 3; i++ )
\t{
\t\tunsigned int bits;

\t\tmemcpy( &bits, &start[i], sizeof( bits ));
\t\thash = ( hash ^ bits ) * 16777619u;
\t\tmemcpy( &bits, &end[i], sizeof( bits ));
\t\thash = ( hash ^ bits ) * 16777619u;
\t}

\tlight_probe_t *probe = &r_light_probes[( hash ^ ( hash >> 16 )) & ( LIGHT_PROBES - 1 )];
\t*found = probe->model == model && probe->kind == kind
\t\t&& VectorCompare( probe->start, start ) && VectorCompare( probe->end, end );
\treturn probe;
}

static void R_StoreLightProbe( light_probe_t *probe, int kind, const model_t *model, const vec3_t start, const vec3_t end )
{
\tmemset( probe, 0, sizeof( *probe ));
\tprobe->model = model;
\tprobe->kind = kind;
\tVectorCopy( start, probe->start );
\tVectorCopy( end, probe->end );
}

// Physent 0 is the world. Cache only while it has no offset or rotation.
static const physent_t *R_StaticWorldPhysent( void )
{
\tconst physent_t *pe = gEngfuncs.EV_GetPhysent( 0 );

\tif( !pe || !pe->model || pe->model != gp_cl->models[1] )
\t\treturn NULL;
\tif( !VectorIsNull( pe->origin ) || !VectorIsNull( pe->angles ))
\t\treturn NULL;
\treturn pe;
}
""",
        "\t\tcv->r = cv->g = cv->b = cv->a = 0;\n\n\t\tif( !surf->samples )\n\t\t\treturn true;":
            "\t\tcv->r = cv->g = cv->b = cv->a = 0;\n\n\t\tg_trace_surf = surf;\n\t\tg_trace_lm = NULL;\n"
            "\t\tif( !surf->samples )\n\t\t\treturn true;",
        "\t\tint size = smax * tmax;\n":
            "\t\tint size = smax * tmax;\n\t\tg_trace_lm = lm;\n\t\tg_trace_lmsize = size;\n",
        "static colorVec R_LightVecInternal( const vec3_t start, const vec3_t end, vec3_t lspot, vec3_t lvec )\n{":
            """// A light probe hits a brush model only on one of its faces. A face's lightmap
// rectangle can overhang the face by one luxel (16 texels), so widen the model
// bounds by enough for texture scales up to 8.
#define LIGHT_BMODEL_MARGIN 128.0f

static qboolean R_SegmentNearBModel( const model_t *model, const vec3_t offset, qboolean rotated, const vec3_t start, const vec3_t end )
{
\tvec3_t mins, maxs;

\tif( rotated )
\t{
\t\tfloat radius = 0.0f;

\t\tfor( int k = 0; k < 3; k++ )
\t\t\tradius = Q_max( radius, Q_max( fabsf( model->mins[k] ), fabsf( model->maxs[k] )));
\t\tradius *= 1.7321f;
\t\tfor( int k = 0; k < 3; k++ )
\t\t{
\t\t\tmins[k] = offset[k] - radius;
\t\t\tmaxs[k] = offset[k] + radius;
\t\t}
\t}
\telse
\t{
\t\tVectorAdd( offset, model->mins, mins );
\t\tVectorAdd( offset, model->maxs, maxs );
\t}

\tfor( int k = 0; k < 3; k++ )
\t{
\t\tif( Q_min( start[k], end[k] ) > maxs[k] + LIGHT_BMODEL_MARGIN )
\t\t\treturn false;
\t\tif( Q_max( start[k], end[k] ) < mins[k] - LIGHT_BMODEL_MARGIN )
\t\t\treturn false;
\t}
\treturn true;
}

static qboolean R_WorldLightPoint( const physent_t *pe, mnode_t *pnodes, colorVec *cv, const vec3_t start, const vec3_t end )
{
\tqboolean found;
\tlight_probe_t *probe;

\tif( pe != R_StaticWorldPhysent( ))
\t\treturn R_RecursiveLightPoint( pe->model, pnodes, 0.0f, 1.0f, cv, start, end );

\tprobe = R_LightProbe( LIGHT_PROBE_POINT, pe->model, start, end, &found );
\tif( found )
\t{
\t\tcv->r = cv->g = cv->b = cv->a = 0;
\t\tif( !probe->hit )
\t\t\treturn false;

\t\tVectorCopy( probe->lightspot, g_trace_lightspot );
\t\tg_trace_fraction = probe->fraction;
\t\tif( probe->lm )
\t\t{
\t\t\tconst color24 *lm = probe->lm;

\t\t\tfor( int map = 0; map < MAXLIGHTMAPS && probe->surf->styles[map] != 255; map++ )
\t\t\t{
\t\t\t\tuint scale = g_lightstylevalue[probe->surf->styles[map]];

\t\t\t\tcv->r += lm->r * scale;
\t\t\t\tcv->g += lm->g * scale;
\t\t\t\tcv->b += lm->b * scale;
\t\t\t\tlm += probe->lmsize;
\t\t\t}
\t\t}
\t\treturn true;
\t}

\tg_trace_surf = NULL;
\tg_trace_lm = NULL;

\tqboolean hit = R_RecursiveLightPoint( pe->model, pnodes, 0.0f, 1.0f, cv, start, end );

\t// A deluxemap also steers the light vector. Leave those probes uncached.
\tif( hit && ( !g_trace_surf || g_trace_surf->info->deluxemap ))
\t\treturn hit;

\tR_StoreLightProbe( probe, LIGHT_PROBE_POINT, pe->model, start, end );
\tprobe->hit = hit;
\tif( hit )
\t{
\t\tVectorCopy( g_trace_lightspot, probe->lightspot );
\t\tprobe->fraction = g_trace_fraction;
\t\tprobe->surf = g_trace_surf;
\t\tprobe->lm = g_trace_lm;
\t\tprobe->lmsize = g_trace_lmsize;
\t}
\treturn hit;
}

static msurface_t *R_TraceSkySurface( vec3_t start, vec3_t end )
{
\tconst physent_t *pe = R_StaticWorldPhysent();
\tqboolean found;
\tlight_probe_t *probe;

\tif( !pe )
\t\treturn gEngfuncs.EV_TraceSurface( 0, start, end );

\tprobe = R_LightProbe( LIGHT_PROBE_SURFACE, pe->model, start, end, &found );
\tif( found )
\t\treturn (msurface_t *)probe->surf;

\tmsurface_t *surf = gEngfuncs.EV_TraceSurface( 0, start, end );
\tR_StoreLightProbe( probe, LIGHT_PROBE_SURFACE, pe->model, start, end );
\tprobe->surf = surf;
\treturn surf;
}

static colorVec R_LightVecInternal( const vec3_t start, const vec3_t end, vec3_t lspot, vec3_t lvec )
{""",
        "\t\tVectorAdd( offset, pe->origin, offset );\n\t\tVectorSubtract( start, offset, start_l );\n"
        "\t\tVectorSubtract( end, offset, end_l );\n":
            "\t\tVectorAdd( offset, pe->origin, offset );\n"
            "\t\tif( i != 0 && !R_SegmentNearBModel( pe->model, offset, !VectorIsNull( pe->angles ), start, end ))\n"
            "\t\t\tcontinue; // the probe cannot reach this brush model\n"
            "\t\tVectorSubtract( start, offset, start_l );\n\t\tVectorSubtract( end, offset, end_l );\n",
        "\t\tif( !R_RecursiveLightPoint( pe->model, pnodes, 0.0f, 1.0f, &cv, start_l, end_l ))\n":
            "\t\tif( !( i == 0 ? R_WorldLightPoint( pe, pnodes, &cv, start_l, end_l )\n"
            "\t\t\t: R_RecursiveLightPoint( pe->model, pnodes, 0.0f, 1.0f, &cv, start_l, end_l )))\n",
        # With PM_WORLD_ONLY the trace can only report the world (ent 0 or -1), so it
        # always fell through to the world surface probe and its result was unused.
        """\t\tpmtrace_t trace = gEngfuncs.CL_TraceLine( vecSrc, vecEnd, PM_WORLD_ONLY );
\t\tmsurface_t *psurf;
\t\tif( trace.ent > 0 )
\t\t\tpsurf = gEngfuncs.EV_TraceSurface( trace.ent, vecSrc, vecEnd );
\t\telse
\t\t\tpsurf = gEngfuncs.EV_TraceSurface( 0, vecSrc, vecEnd );
""": "\t\tmsurface_t *psurf = R_TraceSkySurface( vecSrc, vecEnd );\n",
    })
    main = output / "r_main.c"
    adapt(main, main, {
        "void GAME_EXPORT R_NewMap( void )\n{":
            "void R_ClearLightProbes( void );\n\nvoid GAME_EXPORT R_NewMap( void )\n{\n\tR_ClearLightProbes();",
    })


def profile_renderer(output):
    main = output / "r_main.c"
    adapt(main, main, {
        "\tR_RenderScene();": """\tif( xash_profile_surface_cache_changed() )
		R_InitCaches();
	R_RenderScene();""",
        "\tR_DrawBEntitiesOnList();": """#ifdef LAKESHARK_XASH_DIAGNOSTICS
	if( !xash_bench_world_only )
#endif
		R_DrawBEntitiesOnList();""",
        "\tXASH_PROFILE( PROFILE_ENTITIES, R_DrawEntitiesOnList() );": """#ifdef LAKESHARK_XASH_DIAGNOSTICS
	if( !xash_bench_world_only )
#endif
		XASH_PROFILE( PROFILE_ENTITIES, R_DrawEntitiesOnList() );""",
        "\tR_MarkLeaves();": """#ifdef LAKESHARK_XASH_DIAGNOSTICS
	if( xash_bench_want_view && FBitSet( RI.rvp.flags, RF_DRAW_WORLD ))
		xash_bench_log_view( RI.rvp.vieworigin, RI.rvp.viewangles,
		                    RI.rvp.fov_x, RI.rvp.fov_y, RI.rvp.viewport );
#endif""",
        "\tXASH_PROFILE( PROFILE_WORLD, R_EdgeDrawing() );":
            "\tXASH_PROFILE( PROFILE_WORLD, { R_MarkLeaves(); R_EdgeDrawing(); } );",
    })
    depth = output / "r_glblit.c"
    adapt(depth, depth, {
        "d_pzbuffer = malloc( vid.width * vid.height * 2 + 64 );":
            "d_pzbuffer = xash_profile_alloc_buffer( vid.width * vid.height * 2 + 64, 1 );",
        "vid.buffer = malloc( vid.width * vid.height * sizeof( pixel_t ));":
            "vid.buffer = xash_profile_alloc_buffer( vid.width * vid.height * sizeof( pixel_t ), 0 );",
    })
    surface = output / "r_surf.c"
    adapt(surface, surface, {
        "// round up to page size\n\tsize =":
            "size = xash_profile_surface_cache_size( size );\n\n\t// round up to page size\n\tsize =",
        "&& cache->lightadj[3] == r_drawsurf.lightadj[3] )\n\t\treturn cache;":
            "&& cache->lightadj[3] == r_drawsurf.lightadj[3] )\n\t{\n"
            "\t\t++xash_surface_cache_hits;\n\t\treturn cache;\n\t}\n\t++xash_surface_cache_rebuilds;",
    })
    studio = output / "r_studio.c"
    text = studio.read_text(encoding="utf-8")
    calls = (
        ("R_StudioSetupBones( RI.currententity )", "BONES", 2),
        ("R_StudioMergeBones( RI.currententity, RI.currentmodel )", "BONES", 1),
        ("R_StudioMergeBones( RI.currententity, pweaponmodel )", "BONES", 1),
        ("R_EntityDynamicLight( RI.currententity, &lighting, FBitSet( RI.rvp.flags, RF_DRAW_WORLD ), "
         "g_studio.time, g_studio.lightspot, g_studio.lightvec )", "LIGHT", 2),
        ("R_StudioEntityLight( &lighting )", "LIGHT", 2),
        ("R_StudioSetupLighting( &lighting )", "LIGHT", 3),
        ("R_StudioRenderModel( )", "DRAW", 2),
        ("R_StudioRenderModel()", "DRAW", 1),
    )
    for call, phase, count in calls:
        if text.count(call + ";") != count:
            raise ValueError(f"Unexpected Studio call sites for {call}")
        text = text.replace(call + ";", f"XASH_PROFILE( PROFILE_STUDIO_{phase}, {call} );")
    studio.write_text(text, encoding="utf-8")
    api = "qboolean R_StudioFillAPI( engine_studio_api_t *api, r_studio_interface_t *pDefaultDraw )"
    adapt(studio, studio, {
        api: """static void R_ProfileStudioDrawPoints( void )
{
	XASH_PROFILE( PROFILE_STUDIO_DRAW, R_StudioDrawPoints() );
}

static void R_ProfileStudioEntityLight( alight_t *lighting )
{
	XASH_PROFILE( PROFILE_STUDIO_LIGHT, R_StudioEntityLight( lighting ) );
}

static void R_ProfileStudioSetupLighting( alight_t *lighting )
{
	XASH_PROFILE( PROFILE_STUDIO_LIGHT, R_StudioSetupLighting( lighting ) );
}

""" + api,
        "api->StudioDrawPoints        = R_StudioDrawPoints;":
            "api->StudioDrawPoints        = R_ProfileStudioDrawPoints;",
        "api->StudioEntityLight       = R_StudioEntityLight;":
            "api->StudioEntityLight       = R_ProfileStudioEntityLight;",
        "api->StudioSetupLighting     = R_StudioSetupLighting;":
            "api->StudioSetupLighting     = R_ProfileStudioSetupLighting;",
        "pStudioDraw->StudioDrawPlayer( flags, R_StudioGetPlayerState( e->index - 1 ));":
            "XASH_PROFILE( PROFILE_STUDIO_CLIENT, pStudioDraw->StudioDrawPlayer( flags, R_StudioGetPlayerState( e->index - 1 )) );",
        "pStudioDraw->StudioDrawModel( flags );":
            "XASH_PROFILE( PROFILE_STUDIO_CLIENT, pStudioDraw->StudioDrawModel( flags ) );",
        "R_EntityDynamicLight( ent, plight, FBitSet( RI.rvp.flags, RF_DRAW_WORLD ), "
        "g_studio.time, g_studio.lightspot, g_studio.lightvec );":
            "XASH_PROFILE( PROFILE_STUDIO_LIGHT, R_EntityDynamicLight( ent, plight, "
            "FBitSet( RI.rvp.flags, RF_DRAW_WORLD ), g_studio.time, g_studio.lightspot, g_studio.lightvec ) );",
    })


def wide_span_steps(source, output):
    # World spans paid one float divide, two conversions and four clamps per 8
    # pixels, about as much as the 8 pixels themselves. Step 16 pixels per divide
    # as Quake's own fast span drawer did; the perspective error stays sub-texel
    # at this resolution. Only D_DrawSpans16 changes (the blend/alpha variants
    # in the same file share these lines).
    text = (source / "r_scan.c").read_text(encoding="utf-8")
    start = text.index("void D_DrawSpans16( espan_t *pspan )")
    end = text.index("void D_AlphaSpans16( espan_t *pspan )")
    body = text[start:end]
    for before, after in {
        "sdivz8stepu = d_sdivzstepu * 8;": "sdivz8stepu = d_sdivzstepu * 16;",
        "tdivz8stepu = d_tdivzstepu * 8;": "tdivz8stepu = d_tdivzstepu * 16;",
        "zi8stepu = d_zistepu * 8;": "zi8stepu = d_zistepu * 16;",
        "if( count >= 8 )\n\t\t\t\tspancount = 8;": "if( count >= 16 )\n\t\t\t\tspancount = 16;",
        "sstep = ( snext - s ) >> 3;": "sstep = ( snext - s ) >> 4;",
        "tstep = ( tnext - t ) >> 3;": "tstep = ( tnext - t ) >> 4;",
    }.items():
        if body.count(before) != 1:
            raise ValueError(f"Unexpected software renderer source: {before}")
        body = body.replace(before, after)
    (output / "r_scan.c").write_text(text[:start] + body + text[end:], encoding="utf-8")


def centred_dither(output):
    # sw_texfilt's 2x2 kernel offset samples by 0..0.75 texel and then took a
    # whole texel off (folding texels 0 and 1), so dithered textures sat half a
    # texel off and their first row and column doubled; it also dithered
    # distant surfaces, where it only adds sparkle. Use offsets centred on the
    # sample (-3/8..+3/8 texel), clamp to the surface, and dither only while a
    # texel covers more than a pixel. D_DrawSpans16 (opaque world) only.
    scan = output / "r_scan.c"
    text = scan.read_text(encoding="utf-8")
    start = text.index("void D_DrawSpans16( espan_t *pspan )")
    end = text.index("void D_AlphaSpans16( espan_t *pspan )")
    body = text[start:end]
    old = """			else
			{
				do
				{
					int idiths = s;
					int iditht = t;

					int X = ( pspan->u + spancount ) & 1;
					int Y = ( pspan->v ) & 1;

					// Using the kernel
					idiths += kernel[X][Y][0];
					iditht += kernel[X][Y][1];

					idiths = idiths >> 16;
					idiths = idiths ? idiths - 1 : idiths;


					iditht = iditht >> 16;
					iditht = iditht ? iditht - 1 : iditht;


					*pdest++ = *( pbase + idiths + iditht * cachewidth );
					s += sstep;
					t += tstep;
				}
				while( --spancount > 0 );
			}
"""
    new = """			else if( sstep >= 0x10000 || sstep <= -0x10000 || tstep >= 0x10000 || tstep <= -0x10000 )
			{
				// Texels smaller than pixels: dithering would only sparkle.
				do
				{
					*pdest++ = *( pbase + ( s >> 16 ) + ( t >> 16 ) * cachewidth );
					s += sstep;
					t += tstep;
				}
				while( --spancount > 0 );
			}
			else
			{
				// The same 2x2 pattern, centred: offsets average zero.
				static const int centred[2][2][2] = {
					{ { -8192, -24576 }, { 24576, 8192 } },
					{ { 8192, 24576 }, { -24576, -8192 } },
				};
				const int Y = pspan->v & 1;
				do
				{
					const int X = ( pspan->u + spancount ) & 1;
					int ds = s + centred[X][Y][0], dt = t + centred[X][Y][1];
					ds = ds < 0 ? 0 : ds > bbextents ? bbextents : ds;
					dt = dt < 0 ? 0 : dt > bbextentt ? bbextentt : dt;
					*pdest++ = *( pbase + ( ds >> 16 ) + ( dt >> 16 ) * cachewidth );
					s += sstep;
					t += tstep;
				}
				while( --spancount > 0 );
			}
"""
    if body.count(old) != 1:
        raise ValueError("Unexpected D_DrawSpans16 dither loop")
    scan.write_text(text[:start] + body.replace(old, new) + text[end:], encoding="utf-8")



def parallel_world_spans(output):
    # Freeze opaque span gradients and drain the queue before cache writes.
    scan = output / "r_scan.c"
    text = scan.read_text(encoding="utf-8")
    bodies = {}
    for name in ("D_DrawSpans16", "D_DrawZSpans"):
        start = text.index("void " + name + "( espan_t *pspan )")
        begin = text.index("\n{", start) + 2
        end = text.index("\n}", begin)
        bodies[name] = text[begin:end]
    fields = {
        "float": "d_sdivzstepu d_tdivzstepu d_zistepu d_sdivzstepv d_tdivzstepv d_zistepv "
                 "d_sdivzorigin d_tdivzorigin d_ziorigin",
        "int": "sadjust tadjust bbextents bbextentt cachewidth",
        "pixel_t *": "cacheblock",
        "espan_t *": "pspan",
    }
    members = [(kind, field) for kind, names in fields.items() for field in names.split()]
    decl = "".join(f"\t{kind} {field};\n" for kind, field in members)
    init = ", ".join(field for _, field in members)
    # Keep the original rounding and dither in both raster loops.
    packet = "\ntypedef struct {\n" + decl + "} span_job_t;\n"
    for name, body in bodies.items():
        packet += f"\nstatic void {name}Job( const span_job_t *job )\n{{\n"
        packet += "".join(f"\t{kind} {field} = job->{field};\n"
                          for kind, field in members if field in body)
        packet += body + "\n}\n"
    packet += """
extern void xash_parallel_for( void (*fn)( void *, int, int ), void *context, int count, int chunk );
static span_job_t span_jobs[128];
static int span_count;

static void D_DrawSpanJobs( void *context, int begin, int end )
{
	for( int i = begin; i < end; ++i )
	{
		D_DrawSpans16Job( &span_jobs[i] );
		D_DrawZSpansJob( &span_jobs[i] );
	}
}

void D_FinishSolidSpans( void )
{
	if( span_count >= 8 )
		xash_parallel_for( D_DrawSpanJobs, NULL, span_count, 2 );
	else if( span_count )
		D_DrawSpanJobs( NULL, 0, span_count );
	span_count = 0;
}

void D_QueueSolidSpans( espan_t *pspan )
{
	span_jobs[span_count++] = (span_job_t){ """ + init + """ };
	if( span_count == sizeof( span_jobs ) / sizeof( span_jobs[0] ))
		D_FinishSolidSpans();
}
"""
    scan.write_text(text + packet, encoding="utf-8")
    edge = output / "r_edge.c"
    adapt(edge, edge, {
        "static void D_SolidSurf( surf_t *s )":
            "extern void D_QueueSolidSpans( espan_t * );\nextern void D_FinishSolidSpans( void );\n\n"
            "static void D_SolidSurf( surf_t *s )",
        "\tD_DrawSpans16( s->spans );\n\n\tD_DrawZSpans( s->spans );":
            "\tD_QueueSolidSpans( s->spans );",
        "\t\t\t\tD_SolidSurf( s );\n\t\t}":
            "\t\t\t\tD_SolidSurf( s );\n\t\t}\n\t\tD_FinishSolidSpans();",
    })
    surf = output / "r_surf.c"
    adapt(surf, surf, {
        "\tif( surface->dlightframe == tr.framecount )\n\t{\n\t\t// invalidate dlight cache":
            "\textern void D_FinishSolidSpans( void );\n\tD_FinishSolidSpans();\n\n"
            "\tif( surface->dlightframe == tr.framecount )\n\t{\n\t\t// invalidate dlight cache",
    })


def fast_screen_fade(source, output):
    # Alpha 1..3 keeps the screen's low six bits, 4..6 keeps the source's.
    anchor = "\tR_DrawStretchPicImplementation( x + vid.offset2d[0]"
    adapt(source / "r_draw.c", output / "r_draw.c", {
        anchor: """	if( texnum == tr.whiteTexture && !pic->alpha_pixels && pic->pixels[0] &&
		vid.rendermode == kRenderTransTexture && x + vid.offset2d[0] == 0 &&
		y + vid.offset2d[1] == 0 && w == vid.width && h == vid.height &&
		s1 == 0 && t1 == 0 && s2 == 1 && t2 == 1 && width > 0 && height > 0 )
	{
		const int alpha = vid.alpha;
		if( !alpha ) return;
		pixel_t src = pic->pixels[0][0];
		// Confirm the texture is still uniform if a mod replaced it.
		for( int i = 1; i < width * height; ++i )
			if( pic->pixels[0][i] != src ) goto generic;
		if( vid.color != COLOR_WHITE )
			src = vid.modmap[( src & 0xff00 ) | ( vid.color >> 8 )] << 8 |
				( src & vid.color & 0xff ) | (( src & 0xff ) >> 3 );
		if( alpha == 7 )
		{
			for( int v = 0; v < vid.height; ++v )
				for( int u = 0; u < vid.width; ++u )
					vid.buffer[v * vid.rowbytes + u] = src;
			return;
		}

		static pixel_t lut[1024];
		const unsigned shift = alpha > 3 ? 8 : 6;
		const unsigned mask = alpha > 3 ? 0 : 63;
		for( unsigned i = 0; i < ( 65536U >> shift ); ++i )
		{
			const pixel_t screen = i << shift;
			lut[i] = BLEND_ALPHA( alpha, src, screen );
		}
		for( int v = 0; v < vid.height; ++v )
		{
			pixel_t *dst = vid.buffer + v * vid.rowbytes;
			for( int u = 0; u < vid.width; ++u )
			{
				const pixel_t screen = dst[u];
				dst[u] = lut[screen >> shift] | ( screen & mask );
			}
		}
		return;
	}
generic:
""" + anchor,
    })


def move_hot_code_to_iram(source, output):
    signatures = {
        "r_scan.c": (
            "static void D_DrawSpans16Job( const span_job_t *job )",
            "static void D_DrawZSpansJob( const span_job_t *job )",
            "void D_DrawZSpans( espan_t *pspan )",
        ),
        "r_polyse.c": ("void R_PolysetFillSpans8( spanpackage_t *pspanpackage )",),
        "r_studio.c": ("static void R_StudioDrawPoints( void )",),
    }
    for filename, functions in signatures.items():
        dest = output / filename
        adapt(dest, dest, {  # wide_span_steps already wrote r_scan.c
            f"{function}\n{{": f'__attribute__((section(".iram1.lakeshark_render"))) {function}\n{{'
            for function in functions
        })


def main():
    cli = ArgumentParser(description=__doc__)
    cli.add_argument("xash", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--cc", default="riscv32-esp-elf-gcc")
    cli.add_argument("--ar", default="riscv32-esp-elf-ar")
    cli.add_argument("--nm", default="riscv32-esp-elf-nm")
    cli.add_argument("--objcopy", default="riscv32-esp-elf-objcopy")
    cli.add_argument("--private", action="store_true",
                     help="Isolate renderer symbols when linking into the engine")
    cli.add_argument("--compact", action="store_true",
                     help="Use the P4 texture budget for studio models")
    cli.add_argument("--fuse-light-rb", action="store_true",
                     help="Fuse red and blue lookups in compact software shading")
    cli.add_argument("--profile", action="store_true", help="Time major renderer passes on the P4")
    cli.add_argument("--hot-iram", action="store_true", help="Place hot raster routines in internal instruction RAM")
    cli.add_argument("--engine-headers", type=Path, help="Headers defining the engine's client layout")
    cli.add_argument("--paged-edicts", action="store_true", help="Use the host's paged client entity storage")
    args = cli.parse_args()
    if args.paged_edicts and not args.compact:
        cli.error("--paged-edicts requires --compact")
    root = args.xash.resolve()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)

    suffix = root / "3rdparty/library_suffix/include"
    header = (suffix / "build.h").read_text(encoding="utf-8")
    anchor = "#if defined _WIN32\n\t#define XASH_WIN32 1"
    if header.count(anchor) != 1:
        raise ValueError("Unexpected library-suffix platform detection")
    header = header.replace(anchor, "#if defined LAKESHARK_ESP32\n\t#define XASH_ESP32 1\n#elif defined _WIN32\n\t#define XASH_WIN32 1")
    (output / "build.h").write_text(header, encoding="utf-8")

    include = [output, suffix, *(root / path for path in (
        "ref/soft", "ref/common", "engine", "engine/common", "engine/common/imagelib",
        "filesystem", "common", "public", "pm_shared",
    ))]
    if args.engine_headers:
        include.insert(1, args.engine_headers.resolve())
    flags = [
        "-march=rv32imafc_zicsr_zifencei", "-mabi=ilp32f", "-msmall-data-limit=0",
        "-DLAKESHARK_ESP32=1", "-DXASH_LOW_MEMORY=2", "-DREF_DLL=1",
        *("-I" + str(path) for path in include),
    ]
    if args.compact:
        flags += ["-O3", "-fno-math-errno", "-fsingle-precision-constant"]
        flags += ["-I" + str(Path(__file__).resolve().parent / "app/main")]
        if args.profile:
            flags.append("-DLAKESHARK_XASH_DIAGNOSTICS=1")
    else:
        flags.append("-Os")
    objects = []
    if args.compact:
        compact_header = compact_blending(root / "ref/soft", output)
        if args.paged_edicts:
            subprocess.run([
                sys.executable, str(Path(__file__).with_name("compile_client_edicts.py")),
                str(compact_header), str(compact_header),
            ], check=True)
        move_renderer_scratch(root / "ref/soft", output)
        compact_lighting(root / "ref/soft", output, args.fuse_light_rb)
        optimize_vertex_and_clip(root / "ref/soft", output)
        single_precision_rounding(root / "ref/soft", output)
        clip_brush_faces(output)
        defer_studio_attributes(output)
        occlude_studio_models(output)
        studio_light_table(output)
        parallel_studio_vertices(output)
        fast_skybox(output)
        wide_span_steps(root / "ref/soft", output)
        centred_dither(output)
        parallel_world_spans(output)
        fast_screen_fade(root / "ref/soft", output)
        float_sincos(root, output)
        grow_surface_cache(output)
        cache_entity_lighting(root / "ref/common", output)
        if args.profile:
            profile_renderer(output)
        if args.hot_iram:
            move_hot_code_to_iram(root / "ref/soft", output)
        compact_textures(root / "ref/soft/r_image.c", output / "r_image.c")
        compact_resample = compact_texture_resampling(root / "ref/common/ref_image.c", output / "ref_image.c")
    for directory in (root / "ref/soft", root / "ref/common"):
        sources = sorted(directory.glob("*.c"))
        if not sources:
            raise ValueError(f"No Xash renderer sources in {directory}")
        for source in sources:
            obj = output / (source.stem + ".o")
            overrides = []
            if args.compact and directory.name == "soft":
                overrides = ["-include", str(compact_header)]
                if source.name in {
                    "r_main.c", "r_glblit.c", "r_image.c", "r_edge.c", "r_polyse.c",
                    "r_bsp.c", "r_context.c", "r_triapi.c", "r_studio.c", "r_surf.c", "r_rast.c",
                    "r_scan.c", "r_draw.c",
                }:
                    source = output / source.name
            elif args.compact and source.name == "ref_image.c":
                source = compact_resample
            elif args.compact and source.name == "ref_light.c":
                source = output / source.name
            subprocess.run([args.cc, *flags, *overrides, "-c", str(source), "-o", str(obj)], check=True)
            objects.append(str(obj))
    archive = output / "libref_soft_rv32.a"
    subprocess.run([args.ar, "rcs", str(archive), *objects], check=True)
    print(f"Compiled {len(objects)} Xash3D software-renderer objects to {archive}")
    if args.private:
        symbols = subprocess.check_output([
            args.nm, "-g", "--defined-only", "--format=posix", str(archive)
        ], text=True)
        definitions = {
            fields[0]
            for line in symbols.splitlines()
            if len(fields := line.split()) >= 3 and len(fields[1]) == 1
        }
        definitions.discard("GetRefAPI")
        mapping = output / "renderer-symbols.txt"
        mapping.write_text(
            "".join(f"{symbol} xash_ref_{symbol}\n" for symbol in sorted(definitions)),
            encoding="ascii",
        )
        subprocess.run([
            args.objcopy, "--redefine-syms", str(mapping),
            "--redefine-sym", "Q_stricmp=strcasecmp",
            "--redefine-sym", "Q_strnicmp=strncasecmp",
            str(archive), str(output / "libref_soft_private.a"),
        ], check=True)


if __name__ == "__main__":
    main()
