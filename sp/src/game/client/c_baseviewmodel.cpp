//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Client side view model implementation. Responsible for drawing
//			the view model.
//
// $NoKeywords: $
//=============================================================================//
#include "cbase.h"
#include "c_baseviewmodel.h"
#include "model_types.h"
#include "hud.h"
#include "view_shared.h"
#include "iviewrender.h"
#include "view.h"
#include "mathlib/vmatrix.h"
#include "cl_animevent.h"
#include "eventlist.h"
#include "tools/bonelist.h"
#include <KeyValues.h>
#include "hltvcamera.h"
#include "gh_viewmodel_trace.h"
#include "gh_viewmodel_restore_state.h"
#include "tier0/threadtools.h"

#if defined( REPLAY_ENABLED )
#include "replay/replaycamera.h"
#include "replay/ireplaysystem.h"
#include "replay/ienginereplay.h"
#endif

// NVNT haptics system interface
#include "haptics/ihaptics.h"


// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static ConVar gh_optimize_viewmodel_restore( "gh_optimize_viewmodel_restore", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Initialize empty client viewmodel facing history before weapon lag after creation or restore." );
bool GhOptimizeViewModelRestoreEnabled() { return gh_optimize_viewmodel_restore.GetBool(); }

// The bounded research trace is developer-only. Release builds expose no trace commands.
#if defined(GH_DEVELOPER_VIEWMODEL_TRACE)
namespace {
struct GhVMTraceRow {
	unsigned sequence, flags, bits[16], curtime, frametime;
	int frame, tick, entity, count; double realtime; const void *identity; const char *stage;
};
static GhVMTraceRow s_vmTrace[4096];
static unsigned s_vmTraceRows = 0, s_vmTraceOverflows = 0;
static bool s_vmTraceEnabled = false;
}
bool GhViewModelTraceActive( int slot, const void *owner ) {
	return s_vmTraceEnabled && ThreadInMainThread() && slot == 0 && owner && owner == C_BasePlayer::GetLocalPlayer();
}
void GhViewModelTraceRecord( const char *stage, int entity, const void *identity, unsigned flags, const float *values, int count ) {
	if ( !s_vmTraceEnabled || !ThreadInMainThread() ) return;
	GhVMTraceRow &r = s_vmTrace[s_vmTraceRows % ARRAYSIZE(s_vmTrace)];
	memset(&r, 0, sizeof(r)); r.sequence = s_vmTraceRows++; r.stage = stage; r.entity = entity; r.identity = identity; r.flags = flags;
	r.frame = gpGlobals->framecount; r.tick = gpGlobals->tickcount; r.realtime = Plat_FloatTime(); r.count = clamp(count, 0, 16);
	memcpy(&r.curtime, &gpGlobals->curtime, 4); memcpy(&r.frametime, &gpGlobals->frametime, 4);
	if ( r.count ) memcpy(r.bits, values, r.count * sizeof(float));
	if ( s_vmTraceRows > ARRAYSIZE(s_vmTrace) ) ++s_vmTraceOverflows;
}
CON_COMMAND( gh_optimize_viewmodel_trace_begin, "Begin bounded passive local slot-0 viewmodel trace (diagnostic)." ) {
	if ( !ThreadInMainThread() ) return;
	s_vmTraceRows = s_vmTraceOverflows = 0; s_vmTraceEnabled = true;
	Msg("[GH vm] begin version=1 capacity=4096 float_encoding=ieee754_hex\n");
}
CON_COMMAND( gh_optimize_viewmodel_trace_end, "Stop viewmodel trace without dumping." ) {
	if ( ThreadInMainThread() ) s_vmTraceEnabled = false;
}
CON_COMMAND( gh_optimize_viewmodel_trace_dump, "Freeze and dump bounded viewmodel trace (after capture only)." ) {
	if ( !ThreadInMainThread() ) return;
	s_vmTraceEnabled = false;
	Msg("[GH vm] dump version=1 rows=%u overwritten=%u schema=seq,frame,tick,realtime,curtime_hex,frametime_hex,stage,entity,identity,flags,count,v0..v15_hex\n", s_vmTraceRows, s_vmTraceOverflows);
	const unsigned first = s_vmTraceRows > ARRAYSIZE(s_vmTrace) ? s_vmTraceRows - ARRAYSIZE(s_vmTrace) : 0;
	for ( unsigned i = first; i < s_vmTraceRows; ++i ) {
		const GhVMTraceRow &r = s_vmTrace[i % ARRAYSIZE(s_vmTrace)];
		char line[768]; int n = Q_snprintf(line, sizeof(line), "[GH vm] row %u %d %d %.9f %08x %08x %s %d %p %u %d", r.sequence, r.frame, r.tick, r.realtime, r.curtime, r.frametime, r.stage, r.entity, r.identity, r.flags, r.count);
		for ( int j = 0; j < 16; ++j ) n += Q_snprintf(line+n, sizeof(line)-n, " %08x", r.bits[j]);
		Msg("%s\n", line);
	}
	Msg("[GH vm] end\n");
}

#endif // GH_DEVELOPER_VIEWMODEL_TRACE

#if defined( CSTRIKE_DLL ) || defined( HL2_CLIENT_DLL )
	// gh: opened up to HL2. Everything the flip needs was already here and
	// already unconditional - the matrix mirror in ApplyBoneMatrixTransform and
	// the winding-order flip in InternalDrawModel. Only the cvar and the test
	// below sat behind the Counter-Strike define, so the mod is not adding a
	// feature so much as removing an #ifdef.
	//
	// The name is Valve's own, deliberately: a line copied out of any CS guide
	// works here unchanged, the same reasoning as viewmodel_offset_x/y/z.
	ConVar cl_righthand( "cl_righthand", "1", FCVAR_ARCHIVE, "Use right-handed view models. 0 puts the weapon in the left hand." );
#endif

#ifdef TF_CLIENT_DLL
	ConVar cl_flipviewmodels( "cl_flipviewmodels", "0", FCVAR_USERINFO | FCVAR_ARCHIVE | FCVAR_NOT_CONNECTED, "Flip view models." );
#endif

void PostToolMessage( HTOOLHANDLE hEntity, KeyValues *msg );

void FormatViewModelAttachment( Vector &vOrigin, bool bInverse )
{
	// Presumably, SetUpView has been called so we know our FOV and render origin.
	const CViewSetup *pViewSetup = view->GetPlayerViewSetup();
	
	float worldx = tan( pViewSetup->fov * M_PI/360.0 );
	float viewx = tan( pViewSetup->fovViewmodel * M_PI/360.0 );

	// aspect ratio cancels out, so only need one factor
	// the difference between the screen coordinates of the 2 systems is the ratio
	// of the coefficients of the projection matrices (tan (fov/2) is that coefficient)
	float factorX = worldx / viewx;

	float factorY = factorX;
	
	// Get the coordinates in the viewer's space.
	Vector tmp = vOrigin - pViewSetup->origin;
	Vector vTransformed( MainViewRight().Dot( tmp ), MainViewUp().Dot( tmp ), MainViewForward().Dot( tmp ) );

	// Now squash X and Y.
	if ( bInverse )
	{
		if ( factorX != 0 && factorY != 0 )
		{
			vTransformed.x /= factorX;
			vTransformed.y /= factorY;
		}
		else
		{
			vTransformed.x = 0.0f;
			vTransformed.y = 0.0f;
		}
	}
	else
	{
		vTransformed.x *= factorX;
		vTransformed.y *= factorY;
	}



	// Transform back to world space.
	Vector vOut = (MainViewRight() * vTransformed.x) + (MainViewUp() * vTransformed.y) + (MainViewForward() * vTransformed.z);
	vOrigin = pViewSetup->origin + vOut;
}


void C_BaseViewModel::FormatViewModelAttachment( int nAttachment, matrix3x4_t &attachmentToWorld )
{
	Vector vecOrigin;
	MatrixPosition( attachmentToWorld, vecOrigin );
	::FormatViewModelAttachment( vecOrigin, false );
	PositionMatrix( vecOrigin, attachmentToWorld );
}


bool C_BaseViewModel::IsViewModel() const
{
	return true;
}

void C_BaseViewModel::UncorrectViewModelAttachment( Vector &vOrigin )
{
	// Unformat the attachment.
	::FormatViewModelAttachment( vOrigin, true );
}


//-----------------------------------------------------------------------------
// Purpose
//-----------------------------------------------------------------------------
void C_BaseViewModel::FireEvent( const Vector& origin, const QAngle& angles, int event, const char *options )
{
	// We override sound requests so that we can play them locally on the owning player
	if ( ( event == AE_CL_PLAYSOUND ) || ( event == CL_EVENT_SOUND ) )
	{
		// Only do this if we're owned by someone
		if ( GetOwner() != NULL )
		{
			CLocalPlayerFilter filter;
			EmitSound( filter, GetOwner()->GetSoundSourceIndex(), options, &GetAbsOrigin() );
			return;
		}
	}

	// Otherwise pass the event to our associated weapon
	C_BaseCombatWeapon *pWeapon = GetActiveWeapon();
	if ( pWeapon )
	{
		// NVNT notify the haptics system of our viewmodel's event
		if ( haptics )
			haptics->ProcessHapticEvent(4,"Weapons",pWeapon->GetName(),"AnimationEvents",VarArgs("%i",event));

		bool bResult = pWeapon->OnFireEvent( this, origin, angles, event, options );
		if ( !bResult )
		{
			BaseClass::FireEvent( origin, angles, event, options );
		}
	}
}

bool C_BaseViewModel::Interpolate( float currentTime )
{
	CStudioHdr *pStudioHdr = GetModelPtr();
	// Make sure we reset our animation information if we've switch sequences
	UpdateAnimationParity();

	bool bret = BaseClass::Interpolate( currentTime );

	// Hack to extrapolate cycle counter for view model
	float elapsed_time = currentTime - m_flAnimTime;
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();

	// Predicted viewmodels have fixed up interval
	if ( GetPredictable() || IsClientCreated() )
	{
		Assert( pPlayer );
		float curtime = pPlayer ? pPlayer->GetFinalPredictedTime() : gpGlobals->curtime;
		elapsed_time = curtime - m_flAnimTime;
		// Adjust for interpolated partial frame
		if ( !engine->IsPaused() )
		{
			elapsed_time += ( gpGlobals->interpolation_amount * TICK_INTERVAL );
		}
	}

	// Prediction errors?	
	if ( GhViewModelTraceActive(ViewModelIndex(), GetOwner()) ) { const float v[] = { elapsed_time, m_flAnimTime, currentTime, float(GetPredictable()), float(GetSequence()), GetCycle(), float(m_nOldAnimationParity), float(m_nAnimationParity), gpGlobals->interpolation_amount }; GhViewModelTraceRecord("interp_elapsed", entindex(), this, 0, v, ARRAYSIZE(v)); }
	if ( elapsed_time < 0 )
	{
		elapsed_time = 0;
	}

	float dt = elapsed_time * GetSequenceCycleRate( pStudioHdr, GetSequence() ) * GetPlaybackRate();
	if ( dt >= 1.0f )
	{
		if ( !IsSequenceLooping( GetSequence() ) )
		{
			dt = 0.999f;
		}
		else
		{
			dt = fmod( dt, 1.0f );
		}
	}

	SetCycle( dt );
	if ( GhViewModelTraceActive(ViewModelIndex(), GetOwner()) ) GhViewModelTraceRecord("interp_cycle", entindex(), this, 0, &dt, 1);
	return bret;
}


inline bool C_BaseViewModel::ShouldFlipViewModel()
{
#ifdef CSTRIKE_DLL
	// If cl_righthand is set, then we want them all right-handed.
	CBaseCombatWeapon *pWeapon = m_hWeapon.Get();
	if ( pWeapon )
	{
		const FileWeaponInfo_t *pInfo = &pWeapon->GetWpnData();
		return pInfo->m_bAllowFlipping && pInfo->m_bBuiltRightHanded != cl_righthand.GetBool();
	}
#elif defined( HL2_CLIENT_DLL )
	// No per-weapon data to consult, and none needed: every Half-Life 2 view
	// model is built right-handed, so the answer is the cvar itself. Counter-
	// Strike carries m_bBuiltRightHanded and m_bAllowFlipping because its
	// weapons disagree with each other - HL2's do not.
	//
	// Not gated on a weapon pointer either. Between two weapons m_hWeapon is
	// briefly empty, and returning false there would un-mirror the model for
	// those frames, which reads as the gun jumping across the screen.
	return !cl_righthand.GetBool();
#endif

#ifdef TF_CLIENT_DLL
	CBaseCombatWeapon *pWeapon = m_hWeapon.Get();
	if ( pWeapon )
	{
		return pWeapon->m_bFlipViewModel != cl_flipviewmodels.GetBool();
	}
#endif

	return false;
}


void C_BaseViewModel::ApplyBoneMatrixTransform( matrix3x4_t& transform )
{
	if ( ShouldFlipViewModel() )
	{
		matrix3x4_t viewMatrix, viewMatrixInverse;

		// We could get MATERIAL_VIEW here, but this is called sometimes before the renderer
		// has set that matrix. Luckily, this is called AFTER the CViewSetup has been initialized.
		const CViewSetup *pSetup = view->GetPlayerViewSetup();
		AngleMatrix( pSetup->angles, pSetup->origin, viewMatrixInverse );
		MatrixInvert( viewMatrixInverse, viewMatrix );

		// Transform into view space.
		matrix3x4_t temp, temp2;
		ConcatTransforms( viewMatrix, transform, temp );
		
		// Flip it along X.
		
		// (This is the slower way to do it, and it equates to negating the top row).
		//matrix3x4_t mScale;
		//SetIdentityMatrix( mScale );
		//mScale[0][0] = 1;
		//mScale[1][1] = -1;
		//mScale[2][2] = 1;
		//ConcatTransforms( mScale, temp, temp2 );
		temp[1][0] = -temp[1][0];
		temp[1][1] = -temp[1][1];
		temp[1][2] = -temp[1][2];
		temp[1][3] = -temp[1][3];

		// Transform back out of view space.
		ConcatTransforms( viewMatrixInverse, temp, transform );
	}
}

//-----------------------------------------------------------------------------
// Purpose: check if weapon viewmodel should be drawn
//-----------------------------------------------------------------------------
bool C_BaseViewModel::ShouldDraw()
{
	if ( engine->IsHLTV() )
	{
		return ( HLTVCamera()->GetMode() == OBS_MODE_IN_EYE &&
				 HLTVCamera()->GetPrimaryTarget() == GetOwner()	);
	}
#if defined( REPLAY_ENABLED )
	else if ( g_pEngineClientReplay->IsPlayingReplayDemo() )
	{
		return ( ReplayCamera()->GetMode() == OBS_MODE_IN_EYE &&
				 ReplayCamera()->GetPrimaryTarget() == GetOwner() );
	}
#endif
	else
	{
		const bool result = BaseClass::ShouldDraw();
		if ( GhViewModelTraceActive(ViewModelIndex(), GetOwner()) ) { const float v[] = { float(result), float(GetEffects()), float(GetModelIndex()), float(GetRenderMode()), float(IsDormant()), float(IsDynamicModelLoading()) }; GhViewModelTraceRecord("should_draw", entindex(), this, 0, v, ARRAYSIZE(v)); }
		return result;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Render the weapon. Draw the Viewmodel if the weapon's being carried
//			by this player, otherwise draw the worldmodel.
//-----------------------------------------------------------------------------
int C_BaseViewModel::DrawModel( int flags )
{
	const bool ghTrace = GhViewModelTraceActive(ViewModelIndex(), GetOwner());
	if ( ghTrace ) { const float v[] = { float(m_bReadyToDraw), float(GetSequence()), GetCycle(), float(m_nOldAnimationParity), float(m_nAnimationParity), m_flAnimTime, float(GetEffects()), float(GetModelIndex()) }; GhViewModelTraceRecord("draw_enter", entindex(), this, flags, v, ARRAYSIZE(v)); }
	if ( !m_bReadyToDraw )
	{
		if ( ghTrace ) GhViewModelTraceRecord("draw_not_ready", entindex(), this, flags, NULL, 0);
		return 0;
	}

	if ( flags & STUDIO_RENDER )
	{
		// Determine blending amount and tell engine
		float blend = (float)( GetFxBlend() / 255.0f );
		if ( ghTrace ) GhViewModelTraceRecord("draw_blend", entindex(), this, flags, &blend, 1);

		// Totally gone
		if ( blend <= 0.0f )
		{
			if ( ghTrace ) GhViewModelTraceRecord("draw_no_blend", entindex(), this, flags, NULL, 0);
			return 0;
		}

		// Tell engine
		render->SetBlend( blend );

		float color[3];
		GetColorModulation( color );
		render->SetColorModulation(	color );
	}
		
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	C_BaseCombatWeapon *pWeapon = GetOwningWeapon();
	int ret;
	// If the local player's overriding the viewmodel rendering, let him do it
	if ( pPlayer && pPlayer->IsOverridingViewmodel() )
	{
		ret = pPlayer->DrawOverriddenViewmodel( this, flags );
	}
	else if ( pWeapon && pWeapon->IsOverridingViewmodel() )
	{
		ret = pWeapon->DrawOverriddenViewmodel( this, flags );
	}
	else
	{
		ret = BaseClass::DrawModel( flags );
	}

	// Now that we've rendered, reset the animation restart flag
	if ( flags & STUDIO_RENDER )
	{
		if ( m_nOldAnimationParity != m_nAnimationParity )
		{
			m_nOldAnimationParity = m_nAnimationParity;
		}
		// Tell the weapon itself that we've rendered, in case it wants to do something
		if ( pWeapon )
		{
			pWeapon->ViewModelDrawn( this );
		}
	}

	if ( ghTrace ) { const float v[] = { float(ret), GetCycle(), float(m_nOldAnimationParity), float(m_nAnimationParity) }; GhViewModelTraceRecord("draw_exit", entindex(), this, flags, v, ARRAYSIZE(v)); }
	return ret;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
int C_BaseViewModel::InternalDrawModel( int flags )
{
	CMatRenderContextPtr pRenderContext( materials );
	if ( ShouldFlipViewModel() )
		pRenderContext->CullMode( MATERIAL_CULLMODE_CW );

	int ret = BaseClass::InternalDrawModel( flags );

	pRenderContext->CullMode( MATERIAL_CULLMODE_CCW );

	return ret;
}

//-----------------------------------------------------------------------------
// Purpose: Called by the player when the player's overriding the viewmodel drawing. Avoids infinite recursion.
//-----------------------------------------------------------------------------
int C_BaseViewModel::DrawOverriddenViewmodel( int flags )
{
	return BaseClass::DrawModel( flags );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : int
//-----------------------------------------------------------------------------
int C_BaseViewModel::GetFxBlend( void )
{
	// See if the local player wants to override the viewmodel's rendering
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	if ( pPlayer && pPlayer->IsOverridingViewmodel() )
	{
		pPlayer->ComputeFxBlend();
		return pPlayer->GetFxBlend();
	}

	C_BaseCombatWeapon *pWeapon = GetOwningWeapon();
	if ( pWeapon && pWeapon->IsOverridingViewmodel() )
	{
		pWeapon->ComputeFxBlend();
		return pWeapon->GetFxBlend();
	}

	return BaseClass::GetFxBlend();
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool C_BaseViewModel::IsTransparent( void )
{
	// See if the local player wants to override the viewmodel's rendering
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	if ( pPlayer && pPlayer->IsOverridingViewmodel() )
	{
		return pPlayer->ViewModel_IsTransparent();
	}

	C_BaseCombatWeapon *pWeapon = GetOwningWeapon();
	if ( pWeapon && pWeapon->IsOverridingViewmodel() )
		return pWeapon->ViewModel_IsTransparent();

	return BaseClass::IsTransparent();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
bool C_BaseViewModel::UsesPowerOfTwoFrameBufferTexture( void )
{
	// See if the local player wants to override the viewmodel's rendering
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	if ( pPlayer && pPlayer->IsOverridingViewmodel() )
	{
		return pPlayer->ViewModel_IsUsingFBTexture();
	}

	C_BaseCombatWeapon *pWeapon = GetOwningWeapon();
	if ( pWeapon && pWeapon->IsOverridingViewmodel() )
	{
		return pWeapon->ViewModel_IsUsingFBTexture();
	}

	return BaseClass::UsesPowerOfTwoFrameBufferTexture();
}

//-----------------------------------------------------------------------------
// Purpose: If the animation parity of the weapon has changed, we reset cycle to avoid popping
//-----------------------------------------------------------------------------
void C_BaseViewModel::UpdateAnimationParity( void )
{
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	
	// If we're predicting, then we don't use animation parity because we change the animations on the clientside
	// while predicting. When not predicting, only the server changes the animations, so a parity mismatch
	// tells us if we need to reset the animation.
	if ( m_nOldAnimationParity != m_nAnimationParity && !GetPredictable() )
	{
		if ( GhViewModelTraceActive(ViewModelIndex(), GetOwner()) ) { const float v[] = { float(m_nOldAnimationParity), float(m_nAnimationParity), GetCycle(), m_flAnimTime }; GhViewModelTraceRecord("parity_reset", entindex(), this, 0, v, ARRAYSIZE(v)); }
		float curtime = (pPlayer && IsIntermediateDataAllocated()) ? pPlayer->GetFinalPredictedTime() : gpGlobals->curtime;
		// FIXME: this is bad
		// Simulate a networked m_flAnimTime and m_flCycle
		// FIXME:  Do we need the magic 0.1?
		SetCycle( 0.0f ); // GetSequenceCycleRate( GetSequence() ) * 0.1;
		m_flAnimTime = curtime;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Update global map state based on data received
// Input  : bnewentity - 
//-----------------------------------------------------------------------------
void C_BaseViewModel::OnDataChanged( DataUpdateType_t updateType )
{
	SetPredictionEligible( true );
	BaseClass::OnDataChanged(updateType);
	if ( GhViewModelTraceActive(ViewModelIndex(), GetOwner()) ) { const float v[] = { float(GetSequence()), GetCycle(), float(m_nOldAnimationParity), float(m_nAnimationParity), m_flAnimTime }; GhViewModelTraceRecord(updateType == DATA_UPDATE_CREATED ? "created" : "data_changed", entindex(), this, GetEffects(), v, ARRAYSIZE(v)); }
}

void C_BaseViewModel::PostDataUpdate( DataUpdateType_t updateType )
{
	BaseClass::PostDataUpdate(updateType);
	OnLatchInterpolatedVariables( LATCH_ANIMATION_VAR );
}


//-----------------------------------------------------------------------------
// Purpose: Add entity to visible view models list
//-----------------------------------------------------------------------------
void C_BaseViewModel::AddEntity( void )
{
	// Server says don't interpolate this frame, so set previous info to new info.
	if ( IsNoInterpolationFrame() )
	{
		if ( GhViewModelTraceActive(ViewModelIndex(), GetOwner()) ) GhViewModelTraceRecord("reset_latched", entindex(), this, GetEffects(), NULL, 0);
		ResetLatched();
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void C_BaseViewModel::GetBoneControllers(float controllers[MAXSTUDIOBONECTRLS])
{
	BaseClass::GetBoneControllers( controllers );

	// Tell the weapon itself that we've rendered, in case it wants to do something
	C_BaseCombatWeapon *pWeapon = GetActiveWeapon();
	if ( pWeapon )
	{
		pWeapon->GetViewmodelBoneControllers( this, controllers );
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : RenderGroup_t
//-----------------------------------------------------------------------------
RenderGroup_t C_BaseViewModel::GetRenderGroup()
{
	return RENDER_GROUP_VIEW_MODEL_OPAQUE;
}
