#pragma once
#ifndef WIN32
#include "tier1/interface.h"
#include <dlfcn.h>
#include <link.h>
#include <string.h>

inline CreateInterfaceFn GhPosixGetLoadedFactory( const char *pszSoName )
{
	if ( !pszSoName || !pszSoName[0] )
		return NULL;
	struct Ctx { const char *want; char path[1024]; } ctx;
	ctx.want = pszSoName;
	ctx.path[0] = 0;
	struct Helper {
		static int Cb( struct dl_phdr_info *info, size_t, void *data )
		{
			Ctx *c = static_cast<Ctx *>( data );
			if ( !info->dlpi_name || !info->dlpi_name[0] )
				return 0;
			const char *slash = strrchr( info->dlpi_name, '/' );
			const char *base = slash ? slash + 1 : info->dlpi_name;
			if ( strcmp( base, c->want ) != 0 )
				return 0;
			strncpy( c->path, info->dlpi_name, sizeof( c->path ) - 1 );
			c->path[sizeof( c->path ) - 1] = 0;
			return 1;
		}
	};
	dl_iterate_phdr( Helper::Cb, &ctx );
	if ( !ctx.path[0] )
		return NULL;
	void *handle = dlopen( ctx.path, RTLD_NOLOAD | RTLD_NOW );
	if ( !handle )
		return NULL;
	CreateInterfaceFn fn = reinterpret_cast<CreateInterfaceFn>( dlsym( handle, CREATEINTERFACE_PROCNAME ) );
	dlclose( handle );
	return fn;
}
#endif
