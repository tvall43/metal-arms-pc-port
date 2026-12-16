//////////////////////////////////////////////////////////////////////////////////////
// wpr_levelcomplete.cpp - The End Of Level Screens
//
// Author: Michael Starich
//////////////////////////////////////////////////////////////////////////////////////
// THIS CODE IS PROPRIETARY PROPERTY OF SWINGIN' APE STUDIOS, INC.
// Copyright (c) 2003
//
// The contents of this file may not be disclosed to third
// parties, copied or duplicated in any form, in whole or in part,
// without the prior written permission of Swingin' Ape Studios, Inc.
//////////////////////////////////////////////////////////////////////////////////////
// Modification History:
//
// Date     Who         Description
// -------- ----------  --------------------------------------------------------------
// 03/30/03 Starich       Created.
//////////////////////////////////////////////////////////////////////////////////////
#include "fang.h"
#include "wpr_levelcomplete.h"
#include "launcher.h"
#include "gameloop.h"
#include "player.h"
#include "game.h"
#include "difficulty.h"
#include "fresload.h"
#include "floop.h"
#include "wpr_datatypes.h"
#include "gamepad.h"
#include "wpr_drawutils.h"
#include "frenderer.h"
#include "MultiplayerMgr.h"
#include "fperf.h"
#include "wpr_system.h"
#include "msgbox.h"
#include "fcamanim.h"
#include "eparticlepool.h"
#include "gamecam.h"
#include "flightgroup.h"
#include "fDataStreaming.h"

#define _SHOW_SELL_SHEET_INSTEAD	( LAUNCHER_GO_DIRECTLY_TO_E3_WRAPPERS )	
#define _LEVEL_NAMES_CSV			"pick_level$"
#define _LEVEL_NAMES_TABLE			"Level_Names"
#define _WRAPPER_CSV				"wrappers$"
#define _CHARACTERS_PER_SECOND		25.0f
#define _SECS_TO_WAIT_FOR_VALUE		0.45f
#define _TEXT_LEFT_EDGE				0.10f
#define _LINE_1_Y					0.40f
#define _LINE_2_Y					0.45f
#define _LINE_3_Y					0.50f
#define _LINE_4_Y					0.540f
#define _LINE_5_Y					0.575f
#define _LINE_6_Y					0.610f
#define _LINE_7_Y					0.645f
#define _VALUES_X					0.54f
#define _VALUE_COLOR				L"85900575"
#define _LINE_COLOR					L"70757885"
#define _SECS_TO_FADE_IN			0.55f

typedef enum {
	// the saving states are drawn over a plain black background
	_STATE_SAVING = 0,
	_STATE_WAITING_FOR_SAVE,
	
	// the following states are over the 3d environment
	_STATE_FADE_IN,
	_STATE_TYPING_LINE_1,
	_STATE_WAITING_FOR_VALUE_1,
	_STATE_TYPING_LINE_2,
	_STATE_WAITING_FOR_VALUE_2,
	_STATE_TYPING_LINE3,
	_STATE_WAITING_FOR_VALUE_3,
	_STATE_TYPING_LINE_4,
	_STATE_WAITING_FOR_VALUE_4,
	_STATE_TYPING_LINE_5,
	_STATE_WAITING_FOR_VALUE_5,
	_STATE_TYPING_LINE_6,
	_STATE_WAITING_FOR_VALUE_6,
	_STATE_TYPING_LINE_7,
	_STATE_WAITING_FOR_VALUE_7,
	_STATE_WAITING_FOR_BUTTON,

	_STATE_COUNT
} _States_e;

#define _STRING_LEN		64

FCLASS_ALIGN_PREFIX class CScreenInfo {
public:
	CFMtx43A CamMtx;
	
	f32 fTimer;
	FViewport_t *pViewportOrtho3D;
	cwchar *pwszLevelName;
	GamepadMap_e nPrevGamePadMap;
	CCamManualInfo CamInfo;
	CFCamAnimInst *pCamAnimInst;
	
#if _SHOW_SELL_SHEET_INSTEAD
	CFTexInst *pBackgroundTexInst;	
#endif
	wchar wszLocation[_STRING_LEN];
	wchar wszTagName[_STRING_LEN];
	BOOL8 bPrevGovernorState;
	u8 nState;
	u8 nLettersToPrint;	
	
	FCLASS_STACKMEM_ALIGN( CScreenInfo );
} FCLASS_ALIGN_SUFFIX;

/////////////////////
// private variables

// stats cached from the player before dumping the level (can't be dynamically allocated)
static u16 _nEnemiesDestroyed;
static u16 _nWashersCollected;
static u16 _nChipsThisRun;
static u8 _nHoursToComplete;
static u8 _nMinsToComplete;
static u8 _nSecsToComplete;
static u8 _nControllerIndex;
static CPlayerProfile *_pPlayerProfile;
static FResFrame_t _ResFrame;
static FMemFrame_t _MemFrame;

static CScreenInfo *_pScreenInfo = NULL;// if non NULL then we are inside this system

//////////////////////
// private prototypes

#if _SHOW_SELL_SHEET_INSTEAD
	static BOOL _SellSheet_Init( void );
	static BOOL _SellSheet_UnloadAndExit( BOOL bLoadNextLevel );
	static BOOL _SellSheet_Work( void );
	static BOOL _SellSheet_Draw( void );
#endif

	static BOOL _SP_Init( void );
static void _UnloadAndExit( BOOL bLoadNextLevel );
static u32 _HowManyLettersShouldAppear( u32 nStringLen, f32 &rfTimer, f32 fCharsPerSec );
static BOOL _SP_Work( void );
static BOOL _SP_Draw( void );
static void _PrintLine( f32 fX, f32 fY, s32 nCharsToPrint, cwchar *pwszLine );
static void _PrintLineScaled( f32 fX, f32 fY, s32 nCharsToPrint, cwchar *pwszLine, f32 fScale );
static void _PrintRegValue( f32 fX, f32 fY, u32 nValue );
static void _PrintChipsValue( f32 fX, f32 fY );
static void _PrintPressButton( f32 fX, f32 fY, s32 nCharsToPrint );

////////////////////
// public functions

BOOL wpr_levelcomplete_InitSystem( void ) {
	_pScreenInfo = NULL;
	return TRUE;
}

void wpr_levelcomplete_UninitSystem( void ) {
#if _SHOW_SELL_SHEET_INSTEAD
	_SellSheet_UnloadAndExit( FALSE );
#else
	_UnloadAndExit( FALSE );
#endif
}

void wpr_levelcomplete_ScheduleSinglePlayerScreen( void ) {
	FASSERT( !_pScreenInfo );
	FASSERT( MultiplayerMgr.IsSinglePlayer() );

#if _SHOW_SELL_SHEET_INSTEAD
	gameloop_SetLoopHandlers( _SellSheet_Work, _SellSheet_Draw, _SellSheet_Init );
#else
	gameloop_SetLoopHandlers( _SP_Work, _SP_Draw, _SP_Init );
#endif
}

////////////////////
// private functions

//////////////////////////////////////////////////////////////////////////////
// R132b: secret-chip multiplayer-unlock progression.
//
// The leak loads the retail "level_unlocking" table (first field: number of
// free MP levels; remaining fields: chips needed to unlock each further MP
// level) and gates the MP level list on profile.nNumMPLevelsUnlocked, but no
// code ever advanced that counter -- the unlock-everything cheat was its
// only writer, so every multiplayer level past the freebies stayed locked
// for honest playthroughs. profile.nTotalSecretChipsGathered was likewise
// only ever initialized, never updated. Both tables live in pick_level$
// (Level_Names: 6 fields per level, where fields +3/+4 are the level's chip
// total and its time-to-beat). Unlock rule from the retail table layout:
// threshold [i] unlocks the (nNumFreebies + i)-th MP level once
// CountEarnedSecretChips() reaches it.

static u8 _anChipsToUnlock[ LEVEL_MULTIPLAYER_COUNT ];
static u32 _nNumUnlockThresholds = 0;
static u32 _nNumFreebies = 0;
static f32 _fLevelChips = 0.0f;		// chips obtainable on the completed level
static f32 _fTimeToBeat = 0.0f;		// per-level time-to-beat (0 = no Speed Chip)
static f32 _fRunSecs = 0.0f;		// completed level: this run's finishing time
static Level_e _nCompletedLevel = (Level_e)-1;
static BOOL _bNewMPUnlock = FALSE;
static BOOL _bNewSpeedChip = FALSE;

#define _CHIPS_UNLOCK_TABLE		"level_unlocking"

static BOOL _LoadCompletionData( Level_e nLevel ) {
	FMemFrame_t Frame;
	FGameDataFileHandle_t hFile;
	FGameDataTableHandle_t hTable;
	FGameData_VarType_e nDataType;
	u32 nNumFields, nIndex, i, nNumUnlockFields;

	_nNumUnlockThresholds = 0;
	_nNumFreebies = 0;
	fang_MemZero( _anChipsToUnlock, sizeof( _anChipsToUnlock ) );
	_fLevelChips = 0.0f;
	_fTimeToBeat = 0.0f;

	if( (u32)nLevel >= LEVEL_SINGLE_PLAYER_COUNT ) {
		return FALSE;
	}

	Frame = fmem_GetFrame();

	hFile = fgamedata_LoadFileToFMem( _LEVEL_NAMES_CSV );
	if( hFile == FGAMEDATA_INVALID_FILE_HANDLE ) {
		DEVPRINTF( "levelcomplete : Could not load '%s', secret-chip rewards unavailable.\n", _LEVEL_NAMES_CSV );
		fmem_ReleaseFrame( Frame );
		return FALSE;
	}

	// per-level chip total + time to beat
	hTable = fgamedata_GetFirstTableHandle( hFile, _LEVEL_NAMES_TABLE );
	if( hTable != FGAMEDATA_INVALID_TABLE_HANDLE ) {
		nNumFields = fgamedata_GetNumFields( hTable );
		nIndex = (u32)nLevel * 6;
		if( ( (nNumFields % 6) == 0 ) && ( nIndex + 4 < nNumFields ) ) {
			_fLevelChips = *(f32 *)fgamedata_GetPtrToFieldData( hTable, nIndex + 3, nDataType );
			_fTimeToBeat = *(f32 *)fgamedata_GetPtrToFieldData( hTable, nIndex + 4, nDataType );
		} else {
			DEVPRINTF( "levelcomplete : '%s' has %d fields, level row %d missing.\n", _LEVEL_NAMES_TABLE, nNumFields, nIndex );
		}
	} else {
		DEVPRINTF( "levelcomplete : Could not find table '%s'.\n", _LEVEL_NAMES_TABLE );
	}
	DEVPRINTF( "levelcomplete : level %d chips %.0f time-to-beat %.0f\n", nLevel, _fLevelChips, _fTimeToBeat );

	// unlock thresholds
	hTable = fgamedata_GetFirstTableHandle( hFile, _CHIPS_UNLOCK_TABLE );
	if( hTable != FGAMEDATA_INVALID_TABLE_HANDLE ) {
		nNumFields = fgamedata_GetNumFields( hTable );
		if( nNumFields >= 2 ) {
			_nNumFreebies = (u32)( *(f32 *)fgamedata_GetPtrToFieldData( hTable, 0, nDataType ) );
			nNumUnlockFields = LEVEL_MULTIPLAYER_COUNT - _nNumFreebies;
			if( nNumFields == (nNumUnlockFields + 1) ) {
				for( i=0; i < nNumUnlockFields; i++ ) {
					_anChipsToUnlock[i] = (u8)( *(f32 *)fgamedata_GetPtrToFieldData( hTable, i + 1, nDataType ) );
				}
				_nNumUnlockThresholds = nNumUnlockFields;
			} else {
				DEVPRINTF( "levelcomplete : The '%s' table does not have the expected field count.\n", _CHIPS_UNLOCK_TABLE );
			}
		}
	} else {
		DEVPRINTF( "levelcomplete : Could not find table '%s', secret-chip rewards unavailable.\n", _CHIPS_UNLOCK_TABLE );
	}

	fmem_ReleaseFrame( Frame );
	return TRUE;
}

static f32 _SpeedChipTimeBonus( const CPlayerProfile *pProfile ) {
	if( !pProfile ) {
		return 0.0f;
	}

	u32 nDifficulty = pProfile->m_Data.nDifficulty;
	if( nDifficulty >= CDifficulty::DIFFICULTY_COUNT ) {
		nDifficulty = CDifficulty::DEFAULT_DIFFICULTY_LEVEL;
	}
	return CDifficulty::GetInfoForLevel( nDifficulty )->m_fSpeedChipTimeBonusSecs;
}

static void _ProcessCompletionRewards( CPlayerProfile *pProfile, Level_e nLevel, f32 fRunSecs ) {
	u32 nEarned;
	f32 fTimeToBeat = _fTimeToBeat + _SpeedChipTimeBonus( pProfile );

	_bNewMPUnlock = FALSE;
	_bNewSpeedChip = FALSE;
	if( !pProfile ) {
		return;
	}

	// Award the Speed Chip first so it also counts toward unlock thresholds.
	if( (u32)nLevel < LEVEL_SINGLE_PLAYER_COUNT
		&& fTimeToBeat > 0.0f
		&& fRunSecs <= fTimeToBeat
		&& !pProfile->m_Data.aLevelProgress[nLevel].nBonusSecretChipEarned ) {
		pProfile->m_Data.aLevelProgress[nLevel].nBonusSecretChipEarned = 1;
		_bNewSpeedChip = TRUE;
	}

	// keep the profile's chip total in step with the earned count
	nEarned = pProfile->CountEarnedSecretChips();
	pProfile->m_Data.nTotalSecretChipsGathered = (u8)FMATH_MIN( nEarned, 255 );

	// advance MP unlocks against the retail thresholds
	if( _nNumUnlockThresholds ) {
		u32 nMaxUnlock = LEVEL_MULTIPLAYER_COUNT - _nNumFreebies;
		while( pProfile->m_Data.nNumMPLevelsUnlocked < nMaxUnlock
			&& nEarned >= _anChipsToUnlock[pProfile->m_Data.nNumMPLevelsUnlocked] ) {
			pProfile->m_Data.nNumMPLevelsUnlocked++;
			_bNewMPUnlock = TRUE;
		}
	}

	if( _bNewMPUnlock || _bNewSpeedChip ) {
		if( !pProfile->IsVirtual() ) {
			pProfile->m_SaveInfo.nFlags |= GAMESAVE_SAVE_INFO_FLAGS_NEEDS_SAVING;
		}
	}
}

//////////////////////////////////////////////////////////////////////////////
// R132d: the level-complete screen text. The retail master keeps these
// strings in a dedicated 'levelcompletephrases' table inside wrappers$ that
// the leak never reads:
//   0 'Completion Time:'  1 'Beat'  2 'to earn a Speed Chip!'
//   3 'Secret Chips:'     4 'more Chips to unlock'  5 'Chip Total:'
//   6 'Multiplayer Level Unlocked!'   7 'Speed Chip earned!'
//   8 'Speed Chip already earned!'    9 'a Multiplayer Level!'
//  10 'more Chip to unlock'
// The tip rows are copied into local buffers (the csv data lives in an fmem
// frame that gets released); status lines are precomposed at screen init.

#define _LC_PHRASE_COUNT		11
#define _LC_PHRASES_TABLE		"levelcompletephrases"

static wchar _awszLCPhrases[_LC_PHRASE_COUNT][_STRING_LEN];
static wchar _awszSpeedChipLine[_STRING_LEN];
static wchar _awszUnlockStatusLine[_STRING_LEN];

static void _CopyLCPhrase( u32 nRow, cwchar *pwszSrc ) {
	if( nRow >= _LC_PHRASE_COUNT ) {
		return;
	}
	fclib_wcsncpy( _awszLCPhrases[nRow], pwszSrc, _STRING_LEN - 1 );
	_awszLCPhrases[nRow][_STRING_LEN - 1] = 0;
}

static BOOL _LoadLevelCompletePhrases( void ) {
	FMemFrame_t Frame;
	FGameDataFileHandle_t hFile;
	FGameDataTableHandle_t hTable;
	FGameData_VarType_e nDataType;
	u32 nNumFields, i;

	fang_MemZero( _awszLCPhrases, sizeof( _awszLCPhrases ) );
	_awszSpeedChipLine[0] = 0;
	_awszUnlockStatusLine[0] = 0;

	Frame = fmem_GetFrame();

	hFile = fgamedata_LoadFileToFMem( _WRAPPER_CSV );
	if( hFile == FGAMEDATA_INVALID_FILE_HANDLE ) {
		DEVPRINTF( "levelcomplete : Could not load '%s', screen text rows unavailable.\n", _WRAPPER_CSV );
		fmem_ReleaseFrame( Frame );
		return FALSE;
	}
	hTable = fgamedata_GetFirstTableHandle( hFile, _LC_PHRASES_TABLE );
	if( hTable == FGAMEDATA_INVALID_TABLE_HANDLE ) {
		DEVPRINTF( "levelcomplete : Could not find table '%s'.\n", _LC_PHRASES_TABLE );
		fmem_ReleaseFrame( Frame );
		return FALSE;
	}
	nNumFields = fgamedata_GetNumFields( hTable );
	if( nNumFields != _LC_PHRASE_COUNT ) {
		DEVPRINTF( "levelcomplete : Table '%s' has %d fields, expected %d.\n", _LC_PHRASES_TABLE, nNumFields, _LC_PHRASE_COUNT );
		fmem_ReleaseFrame( Frame );
		return FALSE;
	}
	for( i=0; i < _LC_PHRASE_COUNT; i++ ) {
		_CopyLCPhrase( i, (cwchar *)fgamedata_GetPtrToFieldData( hTable, i, nDataType ) );
	}
	DEVPRINTF( "levelcomplete : '%s' loaded, %d rows.\n", _LC_PHRASES_TABLE, nNumFields );

	fmem_ReleaseFrame( Frame );
	return TRUE;
}

static void _ComposeCompletionMessages( void ) {
	u32 h, m, s;
	wchar wszNum[_STRING_LEN];
	u32 nEarned, nUnlocked, nNext;
	f32 fTimeToBeat = _fTimeToBeat + _SpeedChipTimeBonus( _pPlayerProfile );

	_awszSpeedChipLine[0] = 0;
	_awszUnlockStatusLine[0] = 0;
	if( !_pPlayerProfile || (u32)_nCompletedLevel >= LEVEL_SINGLE_PLAYER_COUNT ) {
		return;
	}
	DEVPRINTF( "levelcomplete : compose: earned %d unlocked %d thresholds %d flags sp %d mp %d\n",
		(u32)_pPlayerProfile->CountEarnedSecretChips(),
		(u32)_pPlayerProfile->m_Data.nNumMPLevelsUnlocked, _nNumUnlockThresholds,
		(u32)_bNewSpeedChip, (u32)_bNewMPUnlock );

	// Speed Chip status: made it this run, already earned, or how much time we lost
	if( fTimeToBeat > 0.0f ) {
		if( _bNewSpeedChip ) {
			fclib_wcscat( _awszSpeedChipLine, _awszLCPhrases[7] );
		} else if( _pPlayerProfile->m_Data.aLevelProgress[_nCompletedLevel].nBonusSecretChipEarned ) {
			fclib_wcscat( _awszSpeedChipLine, _awszLCPhrases[8] );
		} else {
			wpr_datatypes_BreakDownTimeUnits( fTimeToBeat, h, m, s );
			fclib_wcscat( _awszSpeedChipLine, _awszLCPhrases[1] );
			_snwprintf( wszNum, _STRING_LEN, L" %02d:%02d:%02d ", h, m, s );
			fclib_wcscat( _awszSpeedChipLine, wszNum );
			fclib_wcscat( _awszSpeedChipLine, _awszLCPhrases[2] );
		}
	}

	// unlock status: celebrate a fresh unlock, or show the gap to the next one
	if( _bNewMPUnlock ) {
		fclib_wcscat( _awszUnlockStatusLine, _awszLCPhrases[6] );
	} else {
		nUnlocked = _pPlayerProfile->m_Data.nNumMPLevelsUnlocked;
		if( _nNumUnlockThresholds
			&& nUnlocked < (LEVEL_MULTIPLAYER_COUNT - _nNumFreebies) ) {
			nEarned = _pPlayerProfile->CountEarnedSecretChips();
			nNext = (u32)_anChipsToUnlock[nUnlocked] > nEarned
					? (u32)_anChipsToUnlock[nUnlocked] - nEarned : 1;
			_snwprintf( wszNum, _STRING_LEN, L"%d ", nNext );
			fclib_wcscat( _awszUnlockStatusLine, wszNum );
			fclib_wcscat( _awszUnlockStatusLine, nNext == 1 ? _awszLCPhrases[10] : _awszLCPhrases[4] );
			fclib_wcscat( _awszUnlockStatusLine, L" " );
			fclib_wcscat( _awszUnlockStatusLine, _awszLCPhrases[9] );
		}
	}
}

static BOOL _SP_Init( void ) {
	Level_e nLevel;
	u32 nTemp1, nTemp2, nTemp3;
	
	FASSERT( !_pScreenInfo );

	gameloop_ShowFPS( FALSE );
	FPerf_nDisplayPerfType = FPERF_TYPE_NONE;

	// copy anything that we need from the player array before we dump the game
	Player_aPlayer[0].GetSPStats( nTemp1, nTemp2 );
	_nEnemiesDestroyed = nTemp1;
	_nWashersCollected = nTemp2;
	Player_aPlayer[0].GetSPSecretChips( nTemp3 );
	_nChipsThisRun = (u16)nTemp3;
	wpr_datatypes_BreakDownTimeUnits( Level_fSecsInLevel, nTemp1, nTemp2, nTemp3 );
	_nHoursToComplete = nTemp1;
	_nMinsToComplete = nTemp2;
	_nSecsToComplete = nTemp3;
	_fRunSecs = Level_fSecsInLevel;
	nLevel = Level_aInfo[Level_nLoadedIndex].nLevel;
	_nCompletedLevel = nLevel;
	_nControllerIndex = Player_aPlayer[0].m_nControllerIndex;
	_pPlayerProfile = Player_aPlayer[0].m_pPlayerProfile;

	// dump the loaded game
	game_UnloadLevel();

	// R132b: with the level unloaded, its chips / Speed Chip / finishing time
	// have been folded into the profile; reconcile thresholds here.
	if( _LoadCompletionData( nLevel ) ) {
		_ProcessCompletionRewards( _pPlayerProfile, nLevel, _fRunSecs );
	}
	// R132d: end-screen text rows + precomposed status lines
	_LoadLevelCompletePhrases();
	_ComposeCompletionMessages();

	DEVPRINTF( "******** LOAD MARKER - START LOADING LEVEL COMPLETE SCREEN***********.\n" );
#if !GAMELOOP_EXTERNAL_DEMO
	ffile_LogStart( "Level Complete Screen" );
#endif
	
	// grab memory frames...
	_ResFrame = fres_GetFrame();
	_MemFrame = fmem_GetFrame();
	
	// allocate our screen info structure
	_pScreenInfo = fnew CScreenInfo;
	if( !_pScreenInfo ) {
#if !GAMELOOP_EXTERNAL_DEMO
		ffile_LogStop();
#endif
		DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );	
		launcher_LoadFailure();
		return TRUE;
	}
	
	// reset some of our state vars
	_pScreenInfo->fTimer = 0.0f;
	_pScreenInfo->nState = _STATE_SAVING;
	_pScreenInfo->nLettersToPrint = 0;
	
	// setup the controller mapping
	_pScreenInfo->nPrevGamePadMap = gamepad_SetMapping( _nControllerIndex, GAMEPAD_MAP_MENU );

	// load the assets
	CGColl::LoadMaterialTable( "mset_std" );
	FDS_StreamMgr.Init( (u32)FDS_DEFAULT_LOCAL_CACHE_SIZE );
	fsh_Fog_Enable( FALSE );
	
	// load the world and camera file
	if( !fresload_Load( FWORLD_RESTYPE, "we_1victory" ) ) {
#if !GAMELOOP_EXTERNAL_DEMO
		ffile_LogStop();
#endif
		DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );		
		_UnloadAndExit( FALSE );
		launcher_LoadFailure();
		return TRUE;
	}
	eparticlepool_InitLevel();
	
	_pScreenInfo->pCamAnimInst = CFCamAnimInst::Load( "CE_1victory" );
	if( !_pScreenInfo->pCamAnimInst ) {
#if !GAMELOOP_EXTERNAL_DEMO
		ffile_LogStop();
#endif
		DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );		
		_UnloadAndExit( FALSE );
		launcher_LoadFailure();
		return TRUE;
	}
	CFQuatA Quat;
	CFVec3 Pos;
	_pScreenInfo->pCamAnimInst->UpdateUnitTime( 0.0f );
	_pScreenInfo->pCamAnimInst->ComputeFrame( _pScreenInfo->CamInfo.m_fHalfFOV, Quat, Pos );
	Quat.BuildMtx( _pScreenInfo->CamMtx );
	_pScreenInfo->CamMtx.m_vPos.Set( Pos );

	_pScreenInfo->CamInfo.m_pmtxMtx = &_pScreenInfo->CamMtx;

	// init the gamecam system
	gamecam_InitLevelCameras();
	gamecam_SwitchPlayerToManualCamera( GAME_CAM_PLAYER_1, &_pScreenInfo->CamInfo );
	gamecam_SetActiveCamera( GAME_CAM_PLAYER_1 );
	
	CEntity::ResolveEntityPointerFixups();

	// load the level name csv file
	if( nLevel < 0 || nLevel > LEVEL_SINGLE_PLAYER_COUNT ) {
		_pScreenInfo->pwszLevelName = NULL;
	} else {
		if( !wpr_system_CreateLoadHeading( nLevel, 
										NULL, 0, 
										_pScreenInfo->wszLocation, _STRING_LEN,
										_pScreenInfo->wszTagName, _STRING_LEN ) ) {
#if !GAMELOOP_EXTERNAL_DEMO
			ffile_LogStop();
#endif
			DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );											
			_UnloadAndExit( FALSE );
			launcher_LoadFailure();
			return TRUE;									
		}
		_pScreenInfo->pwszLevelName = _pScreenInfo->wszTagName;			
	}
		
	// NOTE: retail 1.20 never loads a 'Z' TFHarials$ font here (that font is
	// absent from the (USA,Japan) master and the load aborted the screen).
	// The print-outs below use handle '1' (tfharialw$), loaded at boot.
	_pScreenInfo->pViewportOrtho3D = fviewport_Create();
	if( !_pScreenInfo->pViewportOrtho3D ) {
#if !GAMELOOP_EXTERNAL_DEMO
		ffile_LogStop();
#endif
		DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );		
		_UnloadAndExit( FALSE );
		launcher_LoadFailure();
		return TRUE;
	}
	// Port fix (R132): the canvas is authored 4:3; a plain full-target init
	// made ftext push rows below y~0.56 off the bottom of widescreen modes.
	u32 nCanvasL, nCanvasT, nCanvasW, nCanvasH;
	fviewport_GetAuthored43SubRect( &nCanvasL, &nCanvasT, &nCanvasW, &nCanvasH );
	fviewport_InitOrtho3D( _pScreenInfo->pViewportOrtho3D, 0.1f, 100.0f,
						   nCanvasL, nCanvasT, nCanvasW, nCanvasH );

	_pScreenInfo->bPrevGovernorState = floop_IsGovernorEnabled();
	floop_EnableGovernor( TRUE );

	wpr_system_InitInGame();
	wpr_system_StartWrapperMusic();
	
#if !GAMELOOP_EXTERNAL_DEMO
	ffile_LogStop();
#endif
	DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );		
	
	return TRUE;
}

static void _UnloadAndExit( BOOL bLoadNextLevel ) {

	if( !_pScreenInfo ) {
		return;
	}
	// wpr_system_End clears the stream pointer and does not destroy an in-game stream, so the music stops first.
	wpr_system_StopWrapperMusic();
	wpr_system_End();

	_pScreenInfo->pCamAnimInst = NULL;
	gamecam_PostLevelCleanup();
	FDS_StreamMgr.Uninit();
	eparticlepool_UninitLevel();
	CGColl::ClearMaterialTable();

	floop_EnableGovernor( _pScreenInfo->bPrevGovernorState );
	
	// set the controller mapping back to its original state
	gamepad_SetMapping( _nControllerIndex, _pScreenInfo->nPrevGamePadMap );
	
	// delete our screen info object, this must be done right before releasing the frame
	fdelete( _pScreenInfo );
	_pScreenInfo = NULL;

	// release the mem frames
	fres_ReleaseFrame( _ResFrame );
	fmem_ReleaseFrame( _MemFrame );

	fparticle_KillAllEmitters();

	gameloop_ShowFPS( TRUE );

	// finally move to the next level
	if( bLoadNextLevel ) {
		launcher_EndOfGameDecisions( LAUNCHER_DECISION_LOAD_NEXT );
	}
}

static u32 _HowManyLettersShouldAppear( u32 nStringLen, f32 &rfTimer, f32 fCharsPerSec ) {
	u32 nChars;

	_pScreenInfo->fTimer += FLoop_fPreviousLoopSecs;

	nChars = (u32)( _pScreenInfo->fTimer * fCharsPerSec );
	FMATH_CLAMP( nChars, 0, nStringLen );
	
	return nChars;
}

static BOOL _SP_Work( void ) {
	u32 nStringLen;

	wpr_system_WrapperMusicWork();

	if( _pScreenInfo->nState >= _STATE_FADE_IN ) {
		gamepad_Sample();
				
		CEntity::CallAllAutoWorks();

		// do our camera work
		_pScreenInfo->pCamAnimInst->DeltaTime( FLoop_fPreviousLoopSecs * 0.1f, FALSE );

		CFQuatA Quat;
		CFVec3 Pos;
		_pScreenInfo->pCamAnimInst->ComputeFrame( _pScreenInfo->CamInfo.m_fHalfFOV, Quat, Pos );
		Quat.BuildMtx( _pScreenInfo->CamMtx );
		_pScreenInfo->CamMtx.m_vPos.Set( Pos );

		fsh_RegisterPlayerPos( _pScreenInfo->CamMtx.m_vPos );

		gamecam_Work();	

		CEntity::CallAllMarkedRemoveFromWorld();
		fparticle_Work();
		CFLightGroupMgr::Work();
	}
	
	switch( _pScreenInfo->nState ) {
	
	case _STATE_SAVING:
		if( _pPlayerProfile && !_pPlayerProfile->IsVirtual() ) {
			wpr_system_IG_SaveGame( _pPlayerProfile );
		}
		_pScreenInfo->nState++;    
		break;

	case _STATE_WAITING_FOR_SAVE:
		// should automatically advance...
		_pScreenInfo->nState = _STATE_FADE_IN;
		_pScreenInfo->fTimer = 0.0f;
		break;
		
	case _STATE_FADE_IN:
		_pScreenInfo->fTimer += FLoop_fPreviousLoopSecs;
		if( _pScreenInfo->fTimer >= _SECS_TO_FADE_IN ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;	
	
	case _STATE_TYPING_LINE_1:
		nStringLen = fclib_wcslen( Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;
		
	case _STATE_WAITING_FOR_VALUE_1:
	case _STATE_WAITING_FOR_VALUE_2:
	case _STATE_WAITING_FOR_VALUE_3:
	case _STATE_WAITING_FOR_VALUE_4:
	case _STATE_WAITING_FOR_VALUE_5:
	case _STATE_WAITING_FOR_VALUE_6:
	case _STATE_WAITING_FOR_VALUE_7:
		// wait for a spell before the value comes on
		_pScreenInfo->fTimer += FLoop_fPreviousLoopSecs;
		if( _pScreenInfo->fTimer >= _SECS_TO_WAIT_FOR_VALUE ) {
			_pScreenInfo->fTimer = 0.0f;
			// move to the next state
			_pScreenInfo->nState++;
		}
		break;

	case _STATE_TYPING_LINE_2:
		nStringLen = fclib_wcslen( Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;

	case _STATE_TYPING_LINE3:
		nStringLen = fclib_wcslen( Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;

	case _STATE_TYPING_LINE_4:
		// R132d: Speed Chip status line (may be empty when there is no target)
		nStringLen = fclib_wcslen( _awszSpeedChipLine );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;

	case _STATE_TYPING_LINE_5:
		// R132d: 'Secret Chips:' label
		nStringLen = fclib_wcslen( _awszLCPhrases[3] );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;

	case _STATE_TYPING_LINE_6:
		// R132d: 'Chip Total:' label
		nStringLen = fclib_wcslen( _awszLCPhrases[5] );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;

	case _STATE_TYPING_LINE_7:
		// R132d: unlock status line (empty string types instantly and moves on)
		nStringLen = fclib_wcslen( _awszUnlockStatusLine );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen ) {
			_pScreenInfo->nState++;
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		break;

	case _STATE_WAITING_FOR_BUTTON:
		nStringLen = fclib_wcslen( Game_apwszPhrases[GAMEPHRASE_PRESS_A_TO_CONTINUE] );

		_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
		if( _pScreenInfo->nLettersToPrint >= nStringLen && _pScreenInfo->fTimer > 4.0f ) {
			_pScreenInfo->fTimer = 0.0f;
			_pScreenInfo->nLettersToPrint = 0;
		}
		
		if( Gamepad_aapSample[_nControllerIndex][GAMEPAD_MENU_ACCEPT]->uLatches & GAMEPAD_BUTTON_1ST_PRESS_MASK ) {
			// done
			_UnloadAndExit( TRUE );
			return TRUE;
		}
		break;
	}

	return TRUE;
}

static BOOL _SP_Draw( void ) {
	FViewport_t *pPrevViewport;
	
	fviewport_Clear( FVIEWPORT_CLEARFLAG_ALL, 0.0f, 0.0f, 0.0f, 1.0f, 0 );

	if( _pScreenInfo->nState >= _STATE_FADE_IN ) {
		fvis_FrameBegin();
		ftex_HandleRenderTargets();
		// setup the 3d viewport and init the camera stack
		gamecam_SetViewportAndInitCamStack();
		fvis_Draw( NULL, FALSE, 0 );
		fvis_SetupShadows();
		fvis_FrameEnd();
		
		pPrevViewport = fviewport_SetActive( _pScreenInfo->pViewportOrtho3D );
		FXfm_Identity.InitStackWithView();

		// print the level name
		if( _pScreenInfo->pwszLevelName ) {
			ftext_Printf( _TEXT_LEFT_EDGE, 0.075f, "~f3~w1~aL~C30207599~s1.35%ls", _pScreenInfo->pwszLevelName ); 
		} else {
			ftext_Printf( _TEXT_LEFT_EDGE, 0.075f, "~f3~w1~aL~C30207599~s1.35Development Level" ); 
		}

		// print the screen heading
		ftext_Printf( _TEXT_LEFT_EDGE, 0.16f,
						L"~f3~C90502099~w1~aL~s1.05%ls",
						Game_apwszPhrases[GAMEPHRASE_LEVEL_COMPLETE] );
	}

	switch( _pScreenInfo->nState ) {
	
	case _STATE_SAVING:
	case _STATE_WAITING_FOR_SAVE:
		// nothing to draw, cause we aren't calling the draw function
		break;
		
	case _STATE_FADE_IN:
		ftext_ClearAllPending();
		game_DrawSolidFullScreenOverlay( _pScreenInfo->fTimer * (1.0f/_SECS_TO_FADE_IN), 0.0f );
		break;

	case _STATE_TYPING_LINE_1:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, _pScreenInfo->nLettersToPrint, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		break;

	case _STATE_WAITING_FOR_VALUE_1:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		break;

	case _STATE_TYPING_LINE_2:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, _pScreenInfo->nLettersToPrint, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		break;
		
	case _STATE_WAITING_FOR_VALUE_2:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		break;
		
	case _STATE_TYPING_LINE3:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, _pScreenInfo->nLettersToPrint, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		break;

	case _STATE_WAITING_FOR_VALUE_3:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		break;

	case _STATE_TYPING_LINE_4:
		// R132d: Speed Chip status line
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, _pScreenInfo->nLettersToPrint, _awszSpeedChipLine, 0.80f );
		break;

	case _STATE_WAITING_FOR_VALUE_4:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		break;

	case _STATE_TYPING_LINE_5:
		// R132d: 'Secret Chips:' label
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_5_Y, _pScreenInfo->nLettersToPrint, _awszLCPhrases[3] );
		break;

	case _STATE_WAITING_FOR_VALUE_5:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_5_Y, -1, _awszLCPhrases[3] );
		break;

	case _STATE_TYPING_LINE_6:
		// R132d: 'Chip Total:' label; the chips value comes on with it
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_5_Y, -1, _awszLCPhrases[3] );
		_PrintChipsValue( _VALUES_X, _LINE_5_Y );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_6_Y, _pScreenInfo->nLettersToPrint, _awszLCPhrases[5] );
		break;

	case _STATE_WAITING_FOR_VALUE_6:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_5_Y, -1, _awszLCPhrases[3] );
		_PrintChipsValue( _VALUES_X, _LINE_5_Y );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_6_Y, -1, _awszLCPhrases[5] );
		break;

	case _STATE_TYPING_LINE_7:
		// R132d: unlock status line; the chip total value comes on with it
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_5_Y, -1, _awszLCPhrases[3] );
		_PrintChipsValue( _VALUES_X, _LINE_5_Y );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_6_Y, -1, _awszLCPhrases[5] );
		if( _pPlayerProfile ) _PrintRegValue( _VALUES_X + 0.15f, _LINE_6_Y, _pPlayerProfile->m_Data.nTotalSecretChipsGathered );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_7_Y, _pScreenInfo->nLettersToPrint, _awszUnlockStatusLine, 0.80f );
		break;

	case _STATE_WAITING_FOR_VALUE_7:
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_5_Y, -1, _awszLCPhrases[3] );
		_PrintChipsValue( _VALUES_X, _LINE_5_Y );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_6_Y, -1, _awszLCPhrases[5] );
		if( _pPlayerProfile ) _PrintRegValue( _VALUES_X + 0.15f, _LINE_6_Y, _pPlayerProfile->m_Data.nTotalSecretChipsGathered );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_7_Y, -1, _awszUnlockStatusLine, 0.80f );
		break;

	case _STATE_WAITING_FOR_BUTTON:
		// print everything
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_1_Y, -1, Game_apwszPhrases[GAMEPHRASE_ENEMIES_DESTROYED] );
		_PrintRegValue( _VALUES_X, _LINE_1_Y, _nEnemiesDestroyed );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_2_Y, -1, Game_apwszPhrases[GAMEPHRASE_WASHERS_COLLECTED] );
		_PrintRegValue( _VALUES_X, _LINE_2_Y, _nWashersCollected );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_3_Y, -1, Game_apwszPhrases[GAMEPHRASE_TIME_TO_COMPETE] );
		// values
		ftext_Printf( _VALUES_X, _LINE_3_Y, 
				L"~f1~C%ls~w0~aL~s0.95%02d:%02d:%02d",
				_VALUE_COLOR,
				_nHoursToComplete, _nMinsToComplete, _nSecsToComplete );
		// R132d: chip rows and unlock status
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_4_Y, -1, _awszSpeedChipLine, 0.80f );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_5_Y, -1, _awszLCPhrases[3] );
		_PrintChipsValue( _VALUES_X, _LINE_5_Y );
		_PrintLine( _TEXT_LEFT_EDGE, _LINE_6_Y, -1, _awszLCPhrases[5] );
		if( _pPlayerProfile ) _PrintRegValue( _VALUES_X + 0.15f, _LINE_6_Y, _pPlayerProfile->m_Data.nTotalSecretChipsGathered );
		_PrintLineScaled( _TEXT_LEFT_EDGE, _LINE_7_Y, -1, _awszUnlockStatusLine, 0.80f );

		// print "Press A To Continue"
		_PrintPressButton( 0.3f, 0.70f, _pScreenInfo->nLettersToPrint );
		break;
	}	

	CMsgBox::DrawAll();

	if( _pScreenInfo->nState >= _STATE_FADE_IN ) {
		// restore the viewport
		fviewport_SetActive( pPrevViewport );
	}

	return TRUE;
}

static void _PrintLine( f32 fX, f32 fY, s32 nCharsToPrint, cwchar *pwszLine ) {
	_PrintLineScaled( fX, fY, nCharsToPrint, pwszLine, 0.95f );
}

// Port fix (R132): the status rows (Speed Chip / unlock text) run longer than
// the original three rows; at the label scale they wrap into 'Press A'.
static void _PrintLineScaled( f32 fX, f32 fY, s32 nCharsToPrint, cwchar *pwszLine, f32 fScale ) {
	if( nCharsToPrint > 0 ) {
		wchar wszTemp[160];

		FMATH_CLAMPMAX( nCharsToPrint, 160 );
		fclib_wcsncpy( wszTemp, pwszLine, nCharsToPrint );
		wszTemp[nCharsToPrint] = 0;
	
		// print only a portion of the text
		ftext_Printf( fX, fY,
			L"~f1~C%ls~w0~aL~s%.2f%ls",
			_LINE_COLOR,
			fScale,
			wszTemp );
	} else if( nCharsToPrint < 0 ) {
		// print all of the text
		ftext_Printf( fX, fY,
			L"~f1~C%ls~w0~aL~s%.2f%ls",
			_LINE_COLOR,
			fScale,
			pwszLine );
	}
}

static void _PrintRegValue( f32 fX, f32 fY, u32 nValue ) {
	ftext_Printf( fX, fY,
		L"~f1~C%ls~w0~aL~s0.95%d",
		_VALUE_COLOR,
		nValue );
}

// R132d: chips collected on the completed run vs. the level's chip total
static void _PrintChipsValue( f32 fX, f32 fY ) {
	ftext_Printf( fX, fY,
		L"~f1~C%ls~w0~aL~s0.95%d / %d",
		_VALUE_COLOR,
		(u32)_nChipsThisRun,
		(u32)_fLevelChips );
}

static void _PrintPressButton( f32 fX, f32 fY, s32 nCharsToPrint ) {

	if( nCharsToPrint > 0 ) {
		wchar wszTemp[128];

		FMATH_CLAMPMAX( nCharsToPrint, 128 );
		fclib_wcsncpy( wszTemp, Game_apwszPhrases[GAMEPHRASE_PRESS_A_TO_CONTINUE], nCharsToPrint );
		wszTemp[nCharsToPrint] = 0;
	
		// print only a portion of the text
		ftext_Printf( fX, fY,
			L"~f1~C%ls~w0~al~s1.20%ls",
			WprDataTypes_pwszPressStartColor,
			wszTemp );
	} else if( nCharsToPrint < 0 ) {
		// print all of the text
		ftext_Printf( fX, fY,
			L"~f1~C%ls~w0~al~s1.20%ls",
			WprDataTypes_pwszPressStartColor,
			Game_apwszPhrases[GAMEPHRASE_PRESS_A_TO_CONTINUE] );
	}
}


//////////////////////////////////////////////////////////////
// sell sheet functions
#if _SHOW_SELL_SHEET_INSTEAD

static BOOL _SellSheet_Init( void ) {
	Level_e nLevel;
	FGameDataFileHandle_t hFile;
	FGameData_VarType_e nDataType;
	FGameDataTableHandle_t hTable;
	u32 nTemp1, nTemp2, nTemp3;

	gameloop_ShowFPS( FALSE );
	FPerf_nDisplayPerfType = FPERF_TYPE_NONE;

	// copy anything that we need from the player array before we dump the game
	_nControllerIndex = Player_aPlayer[0].m_nControllerIndex;
	
	// dump the loaded game
	game_UnloadLevel();
	
	DEVPRINTF( "******** LOAD MARKER - START LOADING LEVEL COMPLETE SCREEN***********.\n" );
#if !GAMELOOP_EXTERNAL_DEMO
	ffile_LogStart( "Level Complete Screen" );
#endif	
	
	// grab memory frames...
	_ResFrame = fres_GetFrame();
	_MemFrame = fmem_GetFrame();
	
	// allocate our screen info structure
	_pScreenInfo = fnew CScreenInfo;
	if( !_pScreenInfo ) {
		launcher_LoadFailure();
		return TRUE;
	}
	
	// reset some of our state vars
	_pScreenInfo->fTimer = 0.0f;
	_pScreenInfo->nLettersToPrint = 0;
	
	// setup the controller mapping
	_pScreenInfo->nPrevGamePadMap = gamepad_SetMapping( _nControllerIndex, GAMEPAD_MAP_MENU );

	// load the assets
	_pScreenInfo->pBackgroundTexInst = fnew CFTexInst;
	if( !_pScreenInfo->pBackgroundTexInst ) {
#if !GAMELOOP_EXTERNAL_DEMO
		ffile_LogStop();
#endif
		DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );		
		_SellSheet_UnloadAndExit( FALSE );
		launcher_LoadFailure();
		return TRUE;
	}
	_pScreenInfo->pBackgroundTexInst->SetTexDef( (FTexDef_t *)fresload_Load( FTEX_RESNAME, "TFH2sell_01" ) );
	
	// see _SP_Init(): retail never loads 'Z' TFHarials$; prints use handle '1'.
	_pScreenInfo->pViewportOrtho3D = fviewport_Create();
	if( !_pScreenInfo->pViewportOrtho3D ) {
#if !GAMELOOP_EXTERNAL_DEMO
		ffile_LogStop();
#endif
		DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );		
		_SellSheet_UnloadAndExit( FALSE );
		launcher_LoadFailure();
		return TRUE;
	}
	// Port fix (R132): 4:3 authored canvas, see _SP_Init.
	u32 nSellCanvasL, nSellCanvasT, nSellCanvasW, nSellCanvasH;
	fviewport_GetAuthored43SubRect( &nSellCanvasL, &nSellCanvasT, &nSellCanvasW, &nSellCanvasH );
	fviewport_InitOrtho3D( _pScreenInfo->pViewportOrtho3D, 0.1f, 100.0f,
						   nSellCanvasL, nSellCanvasT, nSellCanvasW, nSellCanvasH );

	_pScreenInfo->bPrevGovernorState = floop_IsGovernorEnabled();
	floop_EnableGovernor( TRUE );
	
#if !GAMELOOP_EXTERNAL_DEMO
	ffile_LogStop();
#endif
	DEVPRINTF( "******** LOAD MARKER - END OF LEVEL COMPLETE SCREEN***********.\n" );		

	return TRUE;
}

static BOOL _SellSheet_UnloadAndExit( BOOL bLoadNextLevel ) {

	if( !_pScreenInfo ) {
		return FALSE;
	}
	if( _pScreenInfo->pBackgroundTexInst ) {
		fdelete( _pScreenInfo->pBackgroundTexInst );
		_pScreenInfo->pBackgroundTexInst = NULL;		
	}
	
	floop_EnableGovernor( _pScreenInfo->bPrevGovernorState );
	
	// set the controller mapping back to its original state
	gamepad_SetMapping( _nControllerIndex, _pScreenInfo->nPrevGamePadMap );

	// delete our screen info object, this must be done right before releasing the frame
	fdelete( _pScreenInfo );
	_pScreenInfo = NULL;
	
	// release the mem frames
	fres_ReleaseFrame( _ResFrame );
	fmem_ReleaseFrame( _MemFrame );

	gameloop_ShowFPS( TRUE );

	// finally move to the next level
	if( bLoadNextLevel ) {
		launcher_EndOfGameDecisions( LAUNCHER_DECISION_LOAD_NEXT );
	}

	return TRUE;
}

static BOOL _SellSheet_Work( void ) {

	gamepad_Sample();

	u32 nStringLen = fclib_wcslen( Game_apwszPhrases[GAMEPHRASE_PRESS_A_TO_CONTINUE] );

	_pScreenInfo->nLettersToPrint = _HowManyLettersShouldAppear( nStringLen, _pScreenInfo->fTimer, _CHARACTERS_PER_SECOND );
	if( _pScreenInfo->nLettersToPrint >= nStringLen && _pScreenInfo->fTimer > 4.0f ) {
		_pScreenInfo->fTimer = 0.0f;
		_pScreenInfo->nLettersToPrint = 0;
	}

	if( Gamepad_aapSample[_nControllerIndex][GAMEPAD_MENU_ACCEPT]->uLatches & GAMEPAD_BUTTON_1ST_PRESS_MASK ) {
		// done
		_SellSheet_UnloadAndExit( TRUE );
		return TRUE;
	}

	return TRUE;
}

static BOOL _SellSheet_Draw( void ) {

	fviewport_Clear( FVIEWPORT_CLEARFLAG_ALL, 0.0f, 0.0f, 0.0f, 1.0f, 0 );
	FViewport_t *pPrevViewport = fviewport_SetActive( _pScreenInfo->pViewportOrtho3D );
	FXfm_Identity.InitStackWithView();

	// draw fdraw objects
	frenderer_Push( FRENDERER_DRAW, NULL );
	// draw the background texture map
	wpr_drawutils_DrawTextureToScreen( TRUE,
		_pScreenInfo->pBackgroundTexInst,
		0.0f, -0.1f,
		2.05f,
		_pScreenInfo->pViewportOrtho3D->Res.x * (1.0f/640.0f),
		_pScreenInfo->pViewportOrtho3D->HalfRes.x,
		_pScreenInfo->pViewportOrtho3D->HalfRes.y );
	// push the fdraw renderer off 
	frenderer_Pop();

	_PrintPressButton( 0.3f, 0.65f, _pScreenInfo->nLettersToPrint );

	// restore the viewport
	fviewport_SetActive( pPrevViewport );

	return TRUE;
}

#endif


	
