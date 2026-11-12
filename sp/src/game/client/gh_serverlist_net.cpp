//=============================================================================
// gh_serverlist_net - see gh_serverlist_net.h.
//=============================================================================
#include "cbase.h"
#include "gh_serverlist_net.h"

#pragma warning(push)
#pragma warning(disable: 4005)
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma warning(pop)
// client.dll does not link Winsock otherwise; server.dll's SFML does on its own.
#pragma comment(lib, "ws2_32.lib")

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Not in every SDK's headers: stop a UDP socket reporting an ICMP "port
// unreachable" (a server that is down) as WSAECONNRESET on the next receive.
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW( IOC_VENDOR, 12 )
#endif

static SOCKET s_Sock = INVALID_SOCKET;
static bool s_bWinsock = false;

bool GhSlNet_Open()
{
	if ( s_Sock != INVALID_SOCKET )
		return true;
	if ( !s_bWinsock )
	{
		WSADATA data;
		if ( WSAStartup( MAKEWORD( 2, 2 ), &data ) != 0 )
			return false;
		s_bWinsock = true;
	}
	SOCKET s = socket( AF_INET, SOCK_DGRAM, IPPROTO_UDP );
	if ( s == INVALID_SOCKET )
		return false;
	u_long nonBlocking = 1;
	if ( ioctlsocket( s, FIONBIO, &nonBlocking ) != 0 )
	{
		closesocket( s );
		return false;
	}
	// The LAN tab asks 255.255.255.255 (gh_serverlist.cpp, StartLanScan).
	BOOL bBroadcast = TRUE;
	setsockopt( s, SOL_SOCKET, SO_BROADCAST, (const char *)&bBroadcast, sizeof( bBroadcast ) );
	BOOL bReport = FALSE;
	DWORD nReturned = 0;
	WSAIoctl( s, SIO_UDP_CONNRESET, &bReport, sizeof( bReport ), NULL, 0, &nReturned, NULL, NULL );
	sockaddr_in local;
	memset( &local, 0, sizeof( local ) );
	local.sin_family = AF_INET;
	local.sin_addr.s_addr = htonl( INADDR_ANY );
	local.sin_port = 0;
	if ( bind( s, (const sockaddr *)&local, sizeof( local ) ) != 0 )
	{
		closesocket( s );
		return false;
	}
	s_Sock = s;
	return true;
}

void GhSlNet_Close()
{
	if ( s_Sock != INVALID_SOCKET )
	{
		closesocket( s_Sock );
		s_Sock = INVALID_SOCKET;
	}
	if ( s_bWinsock )
	{
		WSACleanup();
		s_bWinsock = false;
	}
}

bool GhSlNet_Send( const unsigned char ip[4], unsigned short port, const void *pData, int nBytes )
{
	if ( s_Sock == INVALID_SOCKET || !pData || nBytes <= 0 )
		return false;
	sockaddr_in to;
	memset( &to, 0, sizeof( to ) );
	to.sin_family = AF_INET;
	memcpy( &to.sin_addr.s_addr, ip, 4 );
	to.sin_port = htons( port );
	return sendto( s_Sock, (const char *)pData, nBytes, 0, (const sockaddr *)&to, sizeof( to ) ) == nBytes;
}

int GhSlNet_Recv( unsigned char *pBuf, int nBufSize, unsigned char ip[4], unsigned short &port )
{
	if ( s_Sock == INVALID_SOCKET )
		return -2;
	sockaddr_in from;
	int nFrom = sizeof( from );
	// Through tier0's VCR hook, as server.dll's SFML does (protected_things.h renames a bare
	// recvfrom); it is the plain call unless the engine is recording a VCR session.
	const int n = VCRHook_recvfrom( (int)s_Sock, (char *)pBuf, nBufSize, 0, (sockaddr *)&from, &nFrom );
	if ( n == SOCKET_ERROR )
	{
		const int err = WSAGetLastError();
		if ( err == WSAEWOULDBLOCK )
			return 0;
		if ( err == WSAEMSGSIZE || err == WSAECONNRESET )
			return -1;
		return -2;
	}
	if ( nFrom < (int)sizeof( sockaddr_in ) || from.sin_family != AF_INET )
		return -1;
	memcpy( ip, &from.sin_addr.s_addr, 4 );
	port = ntohs( from.sin_port );
	return n;
}
