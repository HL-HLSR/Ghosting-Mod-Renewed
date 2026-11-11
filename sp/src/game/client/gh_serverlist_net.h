#pragma once
//=============================================================================
// gh_serverlist_net - the "Servers" dialog's own UDP socket (Winsock), kept in
// a translation unit of its own so windows.h never meets the VGUI headers
// (its CreateFont / PostMessage / GetClassName macros would rename their
// methods). Non-blocking: nothing here ever waits.
//=============================================================================

// Opens the socket on first use (WSAStartup, a UDP socket bound to an
// ephemeral port, non-blocking, ICMP "port unreachable" not reported as a
// receive error). True when it is open.
bool GhSlNet_Open();

// Closes the socket and gives Winsock back. Safe when nothing is open.
void GhSlNet_Close();

// One datagram to ip:port. False when the socket is not open or Windows
// refused it (a full send buffer included: the caller's retry handles it).
bool GhSlNet_Send( const unsigned char ip[4], unsigned short port, const void *pData, int nBytes );

// One waiting datagram into pBuf, with its source. Returns its length, 0 when
// nothing is waiting, -1 for one to skip (too large for pBuf, or a stale ICMP
// error), -2 when the socket is not usable.
int GhSlNet_Recv( unsigned char *pBuf, int nBufSize, unsigned char ip[4], unsigned short &port );
