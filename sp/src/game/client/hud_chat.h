//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#ifndef HUD_CHAT_H
#define HUD_CHAT_H
#ifdef _WIN32
#pragma once
#endif

#include <hud_basechat.h>

class CHudChat : public CBaseHudChat
{
	DECLARE_CLASS_SIMPLE( CHudChat, CBaseHudChat );

public:
	CHudChat( const char *pElementName );

	virtual void	Init( void );

	void			MsgFunc_SayText(bf_read &msg);
	void			MsgFunc_SayText2( bf_read &msg );
	void			MsgFunc_TextMsg(bf_read &msg);

	// Ghost online chat (relayed by the dedicated ghost server)
	void			MsgFunc_GhostChat( bf_read &msg );
	void			MsgFunc_GhostOnlineState( bf_read &msg );

	virtual void	StartMessageMode( int iMessageModeType );
	virtual void	Send( void );
	virtual Color	GetClientColor( int clientIndex );

	// HL2DM parity: don't wipe chat history on level change / respawn,
	// and only offset for the input line while it's actually visible.
	virtual void	Reset( void );
	virtual int		GetChatInputOffset( void );

private:
	bool			m_bGhostOnline;
};

#endif	//HUD_CHAT_H