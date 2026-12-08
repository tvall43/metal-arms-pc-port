//////////////////////////////////////////////////////////////////////////////////////
// weapon_laser.h - Mining Laser weapon.
//
// Author: Justin Link
//////////////////////////////////////////////////////////////////////////////////////
// THIS CODE IS PROPRIETARY PROPERTY OF SWINGIN' APE STUDIOS, INC.
// Copyright (c) 2002
//
// The contents of this file may not be disclosed to third
// parties, copied or duplicated in any form, in whole or in part,
// without the prior written permission of Swingin' Ape Studios, Inc.
//////////////////////////////////////////////////////////////////////////////////////
// Modification History:
//
// Date     Who         Description
// -------- ----------  --------------------------------------------------------------
// 06/19/02 Link		Created.
//////////////////////////////////////////////////////////////////////////////////////

#ifndef _WEAPON_LASER_H_
#define _WEAPON_LASER_H_ 1

#include "fang.h"
#include "weapon.h"
#include "fworld.h"
#include "fmesh.h"
#include "tracer.h"
#include "eproj.h"
#include "fforce.h"
#include "MuzzleFlash.h"
#include "fdecal.h"
#include "fparticle.h"
#include "explosion.h"


class CBot;
class CLaserBeam;
class CDamageProfile;
class CFWorldLightItem;







FCLASS_ALIGN_PREFIX class CWeaponLaser : public CWeapon {
//----------------------------------------------------------------------------------------------------------------------------------
// Public Definitions:
//----------------------------------------------------------------------------------------------------------------------------------
public:

	typedef enum {
		_MESH_WEAPON,

		_MESH_COUNT
	} _Mesh_e;


	typedef enum {
		_ANIM_RELOAD_OPEN,
		_ANIM_RELOAD_CLOSE,
		_ANIM_DEPLOY,
		_ANIM_STOW,

		_ANIM_COUNT
	} _Anim_e;





//----------------------------------------------------------------------------------------------------------------------------------
// Protected Definitions:
//----------------------------------------------------------------------------------------------------------------------------------
protected:

	ENTITY_CLASS_HIERARCHY_BITDEF




//----------------------------------------------------------------------------------------------------------------------------------
// Private Definitions:
//----------------------------------------------------------------------------------------------------------------------------------
private:

	typedef struct {						// NOTE: If you change this structure, you must also change _Anim_e and m_aUserPropVocab
		cchar *apszMeshName[_MESH_COUNT];	// Mesh names

		f32 fClipAmmoMax;					// Maximum number of clip rounds (<0 means infinite)
		f32 fReserveAmmoMax;				// Maximum number of reserve rounds (<0 means infinite)
		f32 fRoundsPerSec;					// Maximum fire rate
		f32 fOORoundsPerSec;				// 1.0f / fRoundsPerSec

		f32 fWeaponCullDist;				// Don't draw the weapon if it's this far from the camera

		f32 fRocketsInPoolCount;			// The number of rockets in the projectile pool
		f32 fMaxLiveRange;					// The maximum distance the rocket can travel before self-destructing
		f32 fUnitRecoil;					// amount of recoil this weapon generates

		f32 fRocketCullDist;				// Don't draw the rocket if it's this far from the camera

		f32 fRechargeRate;					// Rate at which the weapon will recharge (this % per second)
		f32 fOORechargeRate;

		// Retail w_laser.csv field 10: the laser's per-shot aim perturb in
		// world-space units. XBE 0x001431d0 passes this straight into the
		// tracer spawner (0x00142290) for normal bolts.
		f32 fAimPerturb;

		f32 fRocketSpeed;					// Rocket's linear speed
		f32 fTracerLength;					// The length of the tracer in the world.
		f32 fTracerWidth;					// The width of the tracer in the world.

		f32 fDistFromWeaponOrigToMuzzle;	// Distance from the weapon's origin to where the projectiles come out
		f32 fMinTargetAssistDist;			// The minimum targeting assistance distance (closer than this gets clamped)
		f32 fMaxTargetAssistDist;			// The maximum targeting assistance distance (farther will not get assisted) (0=no targeting assistance)

		cchar *pszL12_TexName;				// Texture to use for the tracer.

		cchar *pszMuzzleTex;				// Texture to use for the muzzle flash.
		f32 fMuzzleWidth;					// Width of the muzzle flash.
		f32 fMuzzleHeight;					// Height of the muzzle flash.

		cchar *pszDamageProfile;			// Damage profile string (references a damage profile in damage.csv)

		// Retail charged-shot damage tiers: entries 60-62 (LaserL*x).
		CDamageProfile *apChargedDamageProfile[3];

		// Sound group - retail's vocab flags are 0x81000 =
		// STRING_TO_SOUND_GROUP|NONE_TO_NULL; w_laser.csv field 65 holds the
		// group name 'LaserFire' (snd_wpn.csv -> SFX 'Fire Laser EUK1'), not
		// a raw bank SFX name.
		CFSoundGroup *pSoundGroupFire;		// The sound made when firing

		// Retail additions for the L2 charge/burst path (w_laser.csv fields
		// 68-72). The source drop predates them; they are parsed and used by
		// the charged-shot path below.
		CFSoundGroup *pSoundGroupCharge;	// 'LaserCharge'
		CFSoundGroup *pSoundGroupBurst1;	// 'LaserBurst1'
		CFSoundGroup *pSoundGroupBurst2;	// 'LaserBurst2'
		CFSoundGroup *pSoundGroupBurstBeep;	// 'LaserBrstBeep'

		FDecalDefHandle_t hDecalDef;		// decal def

		// Retail L2 charge/burst particles (w_laser.csv entries 48-50).
		FParticle_DefHandle_t hRetailChargeParticle;
		FParticle_DefHandle_t hRetailBurstParticle;
		FParticle_DefHandle_t hRetailEndParticle;

		// Retail w_laser.csv field 20: the charged-burst aim perturb. The
		// retail value is zero (bursts are exact), but keep it data-driven.
		f32 fAimPerturbBurst;

		// Retail L2 charge/burst timing, energy and burst tracer shape.
		// Columns (0-based): 34 (cooldown), 35 (pre-charge delay), 36
		// (charge time), 38/40 (ready and post-burst energy), 21-23 (burst
		// shape).
		f32 fRetailBurstCooldown;
		f32 fRetailChargeDelay;
		f32 fRetailChargeTime;
		f32 fRetailReadyEnergy;
		f32 fRetailEnergyAfterBurst;
		f32 fRetailBurstSpeed;
		f32 fRetailBurstLength;
		f32 fRetailBurstWidth;

		// Retail charged-burst impact package (w_laser.csv columns 48,
		// 52-53, 64-65, 70 and 73).
		FParticle_DefHandle_t hRetailBurstAttachParticle1;		// 'Laser04'
		FParticle_DefHandle_t hRetailFiringSmokeParticle;		// 'LsrSmoke3'/'LsrSmoke1'
		FParticle_DefHandle_t hRetailBurstAttachParticle2;		// 'LsrSmoke4'/'LsrSmoke2'
		FExplosion_GroupHandle_t hRetailBurstHitExplosion;		// 'LsrBrstHit'
		FExplosion_GroupHandle_t hRetailBurstRicExplosion;		// 'LsrBrstRic'
		CFSoundGroup *pSoundGroupRic;							// 'LaserRic'
		FDecalDefHandle_t hRetailBurstDecal;					// 'LaserBurstL2'/'LaserBurstL3'
	} _UserProps_t;


	typedef struct {
		CFWorldMesh *m_pWorldMesh;						// This EUK's world mesh
	} _ResourceData_t;




//----------------------------------------------------------------------------------------------------------------------------------
// Private Data:
//----------------------------------------------------------------------------------------------------------------------------------
private:

	static _UserProps_t m_aUserProps[EUK_COUNT_LASER];
	static CDamageProfile *m_apDamageProfile[EUK_COUNT_LASER];
	static CFSoundGroup *m_pSoundGroupImpactEnergy;			// retail material-class energy impact sound ('Energy')

	static const FGameData_TableEntry_t m_aUserPropVocab[];
	static const FGameDataMap_t m_aUserPropMapTable[];

	static TracerDef_t m_aoTracerDef[EUK_COUNT_LASER];		// Tracer definition
	static TracerDef_t m_aoBurstTracerDef[EUK_COUNT_LASER];	// L2 charged burst tracer

	static CFTexInst m_aTracerTexInst[EUK_COUNT_LASER];

	_ResourceData_t m_aResourceData[EUK_COUNT_LASER];
	_ResourceData_t *m_pResourceData;

	TracerGroupHandle_t m_hTracerGroup;				// Our tracer group for all 3 EUKs

	f32 m_fSecondsCountdownTimer;					// Used to measure time between rounds, reloads, etc.
													// AKA: seconds until next fire.

	CFAudioEmitter *m_pSoundEmitter;

	f32 m_fRechargeCntDn;							// This much time until the next energy recharge.
	f32 m_L3_fDrainCntDn;							// This much time until the next energy drain (used when firing).

	//CFVec3A m_vecFireUnitDir;
	CFVec3A m_vTargetPos_WS;
	const CFVec3A *m_pvecBuddyFirePos_WS;

	BOOL m_bFireThisFrame;
	BOOL m_bRechargeThisFrame;
	BOOL m_bFiredLastFrame;

	// Charged shot. XBE 0x00142d10 arms the charge on any partial analog
	// trigger; a full 1.0 pull stays on the rapid-fire path. The keyboard's
	// generic Ctrl+fire modifier supplies that partial value, and releasing
	// it fires the burst tracer.
	BOOL m_bCharging;
	BOOL m_bBurstThisFrame;
	u32 m_nBurstDamageTier;
	BOOL m_bChargeSoundStarted;
	BOOL m_bChargeReadySoundPlayed;
	f32 m_fChargeDelayTimer;
	f32 m_fChargeUnit;

	CFAudioEmitter *m_pChargeSoundEmitter;
	FParticle_EmitterHandle_t m_hChargeParticle;
	CFWorldLightItem *m_pChargeLight;
	CFVec3A m_vChargeMuzzle_WS;
	u16 m_nChargeStartAmmo;
	u16 m_nChargeCost;

	//////////////////////////////////////////////////////////////////////
	// Special things that are only used for the level 3 laser.
	CFVec3A m_vecL3_EndPoint;
	CLaserBeam *m_apL3_LaserBeam[2];
	//
	//////////////////////////////////////////////////////////////////////

	FForceHandle_t m_hForce;						// Force feedback handle so we can kill it when we need to

	// EUK-level-specific:


//----------------------------------------------------------------------------------------------------------------------------------
// Public Functions:
//----------------------------------------------------------------------------------------------------------------------------------
public:

	// System:
	static BOOL InitSystem( void );
	static void UninitSystem( void );

	CWeaponLaser();
	virtual ~CWeaponLaser();


	// Creation:
	BOOL Create( cchar *pszEntityName=NULL, const CFMtx43A *pMtx=NULL, cchar *pszAIBuilderName=NULL );


	// Collision:
	virtual void AppendTrackerSkipList(u32& nTrackerSkipListCount=FWorld_nTrackerSkipListCount, CFWorldTracker ** apTrackerSkipList=&FWorld_apTrackerSkipList[0]);

	// Targeting
	virtual f32 GetProjectileSpeed(void) const;


	// Firing:
	virtual void ComputeMuzzlePoint_WS( CFVec3A *pMuzzlePoint_WS ) const;
	virtual u32 TriggerWork( f32 fUnitTriggerVal1, f32 fUnitTriggerVal2, const CFVec3A *pTargetPos_WS, const CFVec3A *pBuddyFirePos_WS = NULL );
	virtual BOOL IsCharging( void ) const { return m_bCharging; }


	// Rumble:
	virtual void KillRumble( void );


	// Item inst:
	virtual void SetItemInst( CItemInst *pItemInst, BOOL bUpdateItemInstAmmoFromWeaponAmmo=FALSE );

	FINLINE virtual CFWorldMesh *GetMesh( void ) const { FASSERT( IsCreated() ); if( m_pResourceData ) return m_pResourceData->m_pWorldMesh; else return NULL; }

//----------------------------------------------------------------------------------------------------------------------------------
// Protected Functions:
//----------------------------------------------------------------------------------------------------------------------------------
protected:

	virtual void ClassHierarchyDestroy( void );

	virtual BOOL ClassHierarchyBuild( void );
	virtual BOOL ClassHierarchyBuilt( void );
	virtual CEntityBuilder *GetLeafClassBuilder( void );

	virtual void ClassHierarchyWork( void );
	virtual void ClassHierarchyAddToWorld( void );
	virtual void ClassHierarchyRemoveFromWorld( void );
	virtual void ClassHierarchyRelocated( void *pIdentifier );

	virtual void ClassHierarchyDrawEnable( BOOL bDrawingHasBeenEnabled );

	virtual void ClassHierarchyResetToState( void );

	virtual void ClassHierarchySetUpgradeLevel( u32 nPreviousUpgradeLevel );
	virtual void NotifyAmmoMightHaveChanged( void );




//----------------------------------------------------------------------------------------------------------------------------------
// Private Functions:
//----------------------------------------------------------------------------------------------------------------------------------
private:

	void _ClearDataMembers( void );
	void _StopChargeEffects( void );
	void _UpdateChargeAmmo( void );
	u32 _TriggerWorkNormal( f32 fUnitTriggerVal1, const CFVec3A *pvTargetPos_WS, const CFVec3A *pBuddyFirePos_WS );
	u32 _TriggerWorkCharged( f32 fUnitTriggerVal1, const CFVec3A *pvTargetPos_WS, const CFVec3A *pBuddyFirePos_WS );
	static void _TracerKilledCallback( TracerDef_t *pTracerDef, TracerKillReason_e nKillReason, const FCollImpact_t *pImpact );

	FCLASS_STACKMEM_ALIGN( CWeaponLaser );
} FCLASS_ALIGN_SUFFIX;




//**********************************************************************************************************************************
//**********************************************************************************************************************************
//
// CWeaponLaserBuilder
//
//**********************************************************************************************************************************
//**********************************************************************************************************************************

FCLASS_ALIGN_PREFIX class CWeaponLaserBuilder : public CWeaponBuilder {
//----------------------------------------------------------------------------------------------------------------------------------
// Public Functions:
//----------------------------------------------------------------------------------------------------------------------------------
public:

	FINLINE CWeaponLaserBuilder() {}
	virtual void SetDefaults( u64 nEntityTypeBits, u64 nEntityLeafTypeBit, cchar *pszEntityType );




//----------------------------------------------------------------------------------------------------------------------------------
// Protected Functions:
//----------------------------------------------------------------------------------------------------------------------------------
protected:

	virtual BOOL InterpretTable( void );
	virtual BOOL PostInterpretFixup( void );


	FCLASS_STACKMEM_ALIGN( CWeaponLaserBuilder );
} FCLASS_ALIGN_SUFFIX;

#endif
