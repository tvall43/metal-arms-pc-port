//////////////////////////////////////////////////////////////////////////////////////
// fdx8vid.cpp - Fang video system module (DX8 version).
//
// Author: Steve Ranck     
//////////////////////////////////////////////////////////////////////////////////////
// THIS CODE IS PROPRIETARY PROPERTY OF SWINGIN' APE STUDIOS, INC.
// Copyright (c) 2000
//
// The contents of this file may not be disclosed to third
// parties, copied or duplicated in any form, in whole or in part,
// without the prior written permission of Swingin' Ape Studios, Inc.
//////////////////////////////////////////////////////////////////////////////////////
// Modification History:
//
// Date     Who         Description
// -------- ----------  --------------------------------------------------------------
// 09/18/00 Ranck       Created.
//////////////////////////////////////////////////////////////////////////////////////

#include "fang.h"

#include "fdx8.h"
#include "fdx8vid.h"
#include "fdx8tex.h"
#include "fdx8draw.h"
#include "ftext.h"
#include "frenderer.h"
#include "fcolor.h"
#include "fmovie2.h"
#include "fmesh.h"
#include "fclib.h"
#include "faudio.h"

#include "floop.h"
#include "fres.h"
#include "fperf.h"
#include "fsysinfo.h"

#include "sas_user.h"

#if FANG_PLATFORM_XB
	#include "D3d8perf.h"
#endif

#include <tchar.h>
#if defined(__APPLE__) || defined(MA_LINUX)
	#include <unistd.h>
#endif


//////////////////////////////////////////////////////////////////////////////////////
// Global Variables:
//////////////////////////////////////////////////////////////////////////////////////

BOOL FVid_bOnline;				// TRUE: Video system is online
f32  FVid_fBrightness;
BOOL FVid_bBegin;				// TRUE: Inside a fvid_Begin()/fvid_End() pair
u32  FVid_nFrameCounter;		// Increments each time fvid_Begin() is called
u32  FVid_nSwapCounter;
BOOL FVid_bPrintHiFreqErrMsg;	// Set to TRUE for one frame every few seconds. Can be used to limit the number of error messages printed.
BOOL fdx8vid_bResetting;		// TRUE: The device is being reset: only ->Release() can be used

// These are valid only when FVid_bOnline is TRUE:
FVidDev_t  FVid_Dev;			// Current device
FVidMode_t FVid_Mode;			// Current video mode
FVidWin_t  FVid_Win;			// Current window info

D3DMULTISAMPLE_TYPE FDX8Vid_nBackBufferMultisampleType;
u32 FDX8Vid_nRequestedMSAA = 0;		//R139: [Video] MSAA sample count requested (0=off)
BOOL FDX8Vid_bBackBufferLockable = TRUE;	//R139: what CreateDevice actually accepted
BOOL FDX8Vid_bDestAlpha = FALSE;	//R133: TRUE if the back buffer really has alpha (fog)


//////////////////////////////////////////////////////////////////////////////////////
// Local Defines:
//////////////////////////////////////////////////////////////////////////////////////

#define WM_MOUSEWHEEL							0x020A		// Not sure why this symbol isn't defined when I compile

#ifndef WM_GETDPISCALEDSIZE
#define WM_GETDPISCALEDSIZE						0x02E4		// The headers define it only for a newer Windows than the build targets
#endif

#define _MAX_WINDOW_CREATION_CALLBACK_FCNS		20
#define _MAX_VIDMODES							500
#define _MAX_D3D_MODES_PER_ADAPTER				200
#define _MAX_D3D_FORMATS_PER_ADAPTER			20
#define _WINDOW_CLASS_NAME						_T("Fang D3D Window")

#define _OVERRIDE_SWAP_INTERVAL					(FALSE & (SAS_ACTIVE_USER == SAS_USER_JOHN) & FANG_ENABLE_DEV_FEATURES)

#define SAFE_DELETE(p)       { if(p) { delete (p);     (p)=NULL; } }
#define SAFE_DELETE_ARRAY(p) { if(p) { delete[] (p);   (p)=NULL; } }


//////////////////////////////////////////////////////////////////////////////////////
// Local Structures:
//////////////////////////////////////////////////////////////////////////////////////

struct _D3DColorFmtInfo_t
{
	D3DFORMAT nFormat;	// Format code (D3DFMT_UNKNOWN=end of table)

	u8 nColorBits;
	u8 nPref;			// Larger means more preferable

	u8 nRedBits;
	u8 nGreenBits;
	u8 nBlueBits;
	u8 nAlphaBits;
};

struct _D3DDepthFmtInfo_t
{
	D3DFORMAT nFormat;	// Format code (D3DFMT_UNKNOWN=end of table)

	u8 nDepthBits;		// 0=none
	u8 nStencilBits;	// 0=none
	u8 nPref;			// Larger means more preferable
};

struct _VidModeInfo_t
{
	FVidMode_t VidMode;
	D3DDISPLAYMODE DisplayMode;
	D3DFORMAT nDepthFormat;
};

struct _AdapterInfo_t
{
	FVidDev_t VidDev;

	u32 nVidModeCount;
	_VidModeInfo_t *pVidModeArray;

	u32 nD3DAdapterIndex;

	// The desktop size when the adapter was enumerated. fvid_CreateWindow falls back to it.
	u32 nDesktopWidth;
	u32 nDesktopHeight;
};


//////////////////////////////////////////////////////////////////////////////////////
// Static variables:
//////////////////////////////////////////////////////////////////////////////////////

static BOOL _bModuleInitialized;
static FResFrame_t _MasterResFrame;
static BOOL _bBeginEndCalled;

static volatile BOOL _bBufferSwapReady[2];
static volatile BOOL _bBufferVSyncHit[2];
static u32 _nXBSwapCallbackHit;
static u32 _nXBPresentCalls;

static FVidDrawOverlayFcn_t *_pFcnDrawOverlay;

static int _nWindowCallbackCount;
static FDX8VidWindowCallback_t **_ppFcnWindowCallbackTable;
static FDX8VidMouseCallback_t *_pMouseCallback;
static void *_pMouseCallbackParm;

// Enumeration:
static BOOL _bEnumerated;
static FVidRenderer_t _nRenderer;
static D3DDEVTYPE _EnumD3DDevType;
static u32 _nAdapterArrayCount;
static _AdapterInfo_t *_pAdapterArray;

// Current video mode:
static D3DDEVTYPE _D3DDevType;
static _AdapterInfo_t _CurAdapterInfo;
static _VidModeInfo_t _CurVidModeInfo;

static D3DDISPLAYMODE _OrigDisplayMode;
static D3DADAPTER_IDENTIFIER8 _AdapterID;
static D3DCAPS8 _DeviceCaps;

static HCURSOR _hCursor;
static BOOL _bCursorOn;
static u32 _nCursorX, _nCursorY;
static BOOL _bLeftMouseButton;
static BOOL _bRightMouseButton;
// Mouse-look plumbing (INPUT_MODERNIZATION phase 1). _WndProc accumulates
// deltas and wheel notches here; the game consumes them once per frame with
// fdx8vid_GetMouseDelta / fdx8vid_ConsumeMouseWheel. Written on the window
// thread, read by the game thread (same thread in this port) and by the
// fpadio sampling thread (wheel only), hence the Interlocked accessors.
static volatile LONG _nMouseLookDX;
static volatile LONG _nMouseLookDY;
static volatile LONG _nWheelNotches;
static BOOL _bRawMouseRegistered;	// RegisterRawInputDevices() succeeded
static BOOL _bRawMouseSeen;			// WM_INPUT has arrived at least once
static BOOL _bMouseRecenterMode;	// GetCursorPos/SetCursorPos fallback active
static u32 _uMouseMoveWithoutRaw;	// WM_MOUSEMOVEs seen while waiting for WM_INPUT
static u32 _uRawWarpSkip;			// WM_INPUTs to drop after our own SetCursorPos warp
static BOOL _bMouseLastPosValid;
static POINT _oMouseLastPos;
static HWND _hWnd;
static BOOL _bWeCreatedTheWindow;
static BOOL _bBorderlessWindow;
static DWORD _nWindowStyle;
static RECT _WindowRect;
static RECT _ClientRect;
static DWORD _nBehaviorFlags;
static DWORD _nRefreshRate;
static DWORD _nPresentationInterval;
static D3DPRESENT_PARAMETERS _PresentationParms;

static D3DGAMMARAMP _GammaRamp;

// Window operation:
static volatile BOOL _bReady;
static volatile BOOL _bUserClickedClose;
static volatile BOOL _bMinimized;	// Windowed mode: TRUE indicates the window is currently minimized (always FALSE for fullscreen)
static volatile BOOL _bHaveFocus;



static const _D3DColorFmtInfo_t _aD3DColorFmtInfo[] = {
	// D3DFORMAT			Bits	Pref	A		R		G		B
#if FANG_PLATFORM_WIN
	D3DFMT_A8R8G8B8,		32,		1,		8,		8,		8,		8,
	D3DFMT_X8R8G8B8,		32,		0,		0,		8,		8,		8,

	D3DFMT_R8G8B8,			24,		0,		0,		8,		8,		8,

	D3DFMT_R5G6B5,			16,		4,		0,		5,		6,		5,
	D3DFMT_A1R5G5B5,		16,		3,		1,		5,		5,		5,
	D3DFMT_X1R5G5B5,		16,		2,		0,		5,		5,		5,
	D3DFMT_A4R4G4B4,		16,		1,		4,		4,		4,		4,
	D3DFMT_X4R4G4B4,		16,		0,		0,		4,		4,		4,
#else
	D3DFMT_LIN_A8R8G8B8,	32,		1,		8,		8,		8,		8,
	D3DFMT_LIN_R5G6B5,		16,		4,		0,		5,		6,		5,
#endif

	D3DFMT_UNKNOWN,			0,		0,		0,		0,		0,		0
};

static const _D3DDepthFmtInfo_t _aD3DDepthFmtInfo[] = {
	// D3DFORMAT			Depth	Stencil	Pref
#if FANG_PLATFORM_WIN
	D3DFMT_D32,				32,		0,		0,
#endif

	// The Xbox build preferred D16. On PC that leaves too little depth
	// precision for the close geometry (the octagonal doors z-fight), so
	// prefer the 24-bit formats and only fall back to D16.
	D3DFMT_D24S8,			24,		8,		(FANG_PLATFORM_WIN ? 3 : 0),

#if FANG_PLATFORM_WIN
	D3DFMT_D24X4S4,			24,		4,		(FANG_PLATFORM_WIN ? 2 : 0),
#endif

#if FANG_PLATFORM_WIN
	D3DFMT_D24X8,			24,		0,		(FANG_PLATFORM_WIN ? 1 : 0),
#endif

	D3DFMT_D16,				16,		0,		(FANG_PLATFORM_WIN ? 0 : 1),
	D3DFMT_D16_LOCKABLE,	16,		0,		0,

#if FANG_PLATFORM_WIN
	D3DFMT_D15S1,			15,		1,		0,
#endif

	D3DFMT_UNKNOWN,			0,		0,		0
};


//////////////////////////////////////////////////////////////////////////////////////
// Static Functions:
//////////////////////////////////////////////////////////////////////////////////////

static void _ClearData( void );
static void _ClearVideoData( void );
static void _Enumerate( void );
static s32  _SortVidModesCallback( const void *pArg1, const void *pArg2 );
static const _D3DColorFmtInfo_t *_FindColorFmtInfo( D3DFORMAT nFormat );
static const _D3DDepthFmtInfo_t *_FindDepthFmtInfo( D3DFORMAT nFormat );
static BOOL _CheckDepthStencilFormat( UINT nD3DAdapterIndex, D3DDEVTYPE DevType, D3DFORMAT nColorFormat, D3DFORMAT nDepthStencilFormat );
static D3DMULTISAMPLE_TYPE _GetMultiSampleType( const _AdapterInfo_t *pAdapterInfo, const _VidModeInfo_t *pVidModeInfo, f32 *pfUnitFSAA );
static DWORD _ComputePresentationInterval( u32 *pnSwapInterval, const D3DCAPS8 *pCaps );
static void _SwapBuffers( void );
#if defined(__APPLE__) || defined(MA_LINUX)
static void _CaptureFrame( void );
#endif
static BOOL _CreateWindow( void );
static void _DestroyWindow( void );
static s32  _FindWindowCallbackFunction( FDX8VidWindowCallback_t *pFcnWindowCallback );
static BOOL _CallWindowCallbackFunctions( FDX8VidEvent_e nEvent );


#if FANG_PLATFORM_WIN
	static void _SetClientSize( int nClientWidth, int nClientHeight );
	static void _RegisterWindowsClass( void );
	static void _MouseActivity( POINT *pCursorPoint, short nDeltaWheel );
	static LRESULT CALLBACK _WndProc( HWND hWnd, UINT nMsg, WPARAM nWParam, LPARAM nLParam );
	static LRESULT CALLBACK _UnSubclassD3DsWndProc( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam );
	static WNDPROC _D3DSubclassedWndProc=NULL;
	static void _RestoreLostDevice( void );
#endif




//////////////////////////////////////////////////////////////////////////////////////
// Implementation:
//////////////////////////////////////////////////////////////////////////////////////

//
//
//
BOOL fvid_ModuleStartup( void ) 
{
	FASSERT( !_bModuleInitialized );

	_ClearData();

	FVid_fBrightness = 1.f;

	_nWindowCallbackCount = 0;
	_ppFcnWindowCallbackTable = (FDX8VidWindowCallback_t **)fres_Alloc( sizeof(FDX8VidWindowCallback_t *) * _MAX_WINDOW_CREATION_CALLBACK_FCNS );
	if( _ppFcnWindowCallbackTable == NULL ) {
		return FALSE;
	}

	// Uncomment this if you want instantaneous GPU errors
//	D3D__SingleStepPusher = TRUE;

	_pMouseCallback = NULL;
	_pMouseCallbackParm = NULL;
	_bLeftMouseButton = FALSE;
	_bRightMouseButton = FALSE;
	fdx8vid_bResetting = FALSE;
	_bModuleInitialized = TRUE;
	_pFcnDrawOverlay = NULL;

	FVid_nSwapCounter = 0;

	return TRUE;
}


//
//
//
void fvid_ModuleShutdown( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( !FVid_bOnline );
	FASSERT( _nWindowCallbackCount == 0 );	// Someone didn't unregister their window callback function!

	fvid_EnumerateReset();

	_ClearData();

	_bModuleInitialized = FALSE;
}


//
//
//
void fvid_Enumerate( FVidRenderer_t nRenderer ) 
{
	static const D3DDEVTYPE __aD3DDevTypes[FVID_RENDERER_COUNT] = { D3DDEVTYPE_HAL, D3DDEVTYPE_SW, D3DDEVTYPE_REF };

	FASSERT( _bModuleInitialized );

#if FANG_PLATFORM_XB
	nRenderer = FVID_RENDERER_HARDWARE;
#endif

	FASSERT( nRenderer>=0 && nRenderer<FVID_RENDERER_COUNT );

	if( _bEnumerated && _nRenderer==nRenderer ) 
	{
		// We have this enumeration cached. No need to enumerate again...
		return;
	}

	fvid_EnumerateReset();

	_nRenderer = nRenderer;
	_EnumD3DDevType = __aD3DDevTypes[nRenderer];

	if( FDX8_pD3D ) 
	{
		_Enumerate();
	} 
	else 
	{
		FDX8_pD3D = Direct3DCreate8( D3D_SDK_VERSION );
		_Enumerate();
		FDX8_SAFE_RELEASE( FDX8_pD3D );
	}

	_bEnumerated = TRUE;
}


//
//
//
void fvid_EnumerateReset( void ) 
{
	u32 i;

	FASSERT( _bModuleInitialized );

	if( _bEnumerated ) 
	{
		for( i=0; i<_nAdapterArrayCount; i++ ) 
		{
			fang_Free( _pAdapterArray[i].pVidModeArray );
		}

		if( _pAdapterArray ) 
		{
			fang_Free( _pAdapterArray );
			_pAdapterArray = NULL;
		}

		_nAdapterArrayCount = 0;
		_bEnumerated = FALSE;
	}
}


//
//
//
BOOL fvid_HasEnumerated( FVidRenderer_t *pnRenderer ) 
{
	FASSERT( _bModuleInitialized );

	if( pnRenderer ) 
	{
		*pnRenderer = _nRenderer;
	}

	return _bEnumerated;
}


//
//
//
u32 fvid_GetDeviceCount( void ) 
{
	FASSERT( _bModuleInitialized );

	if( _bEnumerated ) 
	{
		return _nAdapterArrayCount;
	} 
	else 
	{
		return 0;
	}
}


//
//
//
const FVidDev_t *fvid_GetDeviceInfo( u32 nDevIndex ) 
{
	FASSERT( _bModuleInitialized );

	if( _bEnumerated ) 
	{
		return (nDevIndex < _nAdapterArrayCount) ? &_pAdapterArray[nDevIndex].VidDev : NULL;
	} 
	else 
	{
		return NULL;
	}
}


//
//
//
u32 fvid_GetModeCount( u32 nDevIndex ) 
{
	FASSERT( _bModuleInitialized );

	if( _bEnumerated ) 
	{
		return (nDevIndex < _nAdapterArrayCount) ? _pAdapterArray[nDevIndex].nVidModeCount : 0;
	} 
	else 
	{
		return 0;
	}
}


//
//
//
const FVidMode_t *fvid_GetModeInfo( u32 nDevIndex, u32 nModeIndex ) 
{
	FASSERT( _bModuleInitialized );

	if( _bEnumerated ) 
	{
		if( nDevIndex>=_nAdapterArrayCount || nModeIndex>=_pAdapterArray[nDevIndex].nVidModeCount ) 
		{
			return NULL;
		}

		return &_pAdapterArray[nDevIndex].pVidModeArray[nModeIndex].VidMode;
	} 
	else 
	{
		return NULL;
	}
}


//
//
//
FVidDrawOverlayFcn_t *fvid_GetDrawOverlayFcn( void ) 
{
	FASSERT( _bModuleInitialized );
	return _pFcnDrawOverlay;
}


//
//
//
void fvid_SetDrawOverlayFcn( FVidDrawOverlayFcn_t *pFcnDrawOverlay ) 
{
	FASSERT( _bModuleInitialized );
	_pFcnDrawOverlay = pFcnDrawOverlay;
}


//
//
//
BOOL fvid_CreateWindow( const FVidWin_t *pWinInfo ) 
{
	_AdapterInfo_t *pCurAdapterInfo;
	_VidModeInfo_t *pCurVidModeInfo;
	u32 i;

	FASSERT( _bModuleInitialized );

	FASSERT( pWinInfo->VidDev.nRenderer>=0 && pWinInfo->VidDev.nRenderer<FVID_RENDERER_COUNT );
	FASSERT( pWinInfo->nSwapInterval==0 || pWinInfo->nSwapInterval==1 || pWinInfo->nSwapInterval==2 );
	FASSERT_UNIT_FLOAT( pWinInfo->fUnitFSAA );

	fvid_DestroyWindow();
	_pFcnDrawOverlay = NULL;

	// Have we enumerated the desired Renderer?
	if( !_bEnumerated || _nRenderer!=(FVidRenderer_t)pWinInfo->VidDev.nRenderer ) 
	{
		fvid_Enumerate( (FVidRenderer_t)pWinInfo->VidDev.nRenderer );
	}

	// Attempt to locate the specified device in the enumeration table...
	for( i=0; i<_nAdapterArrayCount; i++ ) 
	{
		pCurAdapterInfo = &_pAdapterArray[i];
		//R66: "Default" is this port's own sentinel -- main_win.cpp sets it, and
		//VidMode.cpp can carry a stale name out of the ini -- so it is not a name
		//that has to match. The ordinal is then the D3D adapter number, where 0
		//is the main display of Windows.
		if( pWinInfo->VidDev.szName[0] == 0 || !strcmp( pWinInfo->VidDev.szName, "Default" ) )
		{
			if( pCurAdapterInfo->nD3DAdapterIndex == pWinInfo->VidDev.nOrdinal )
			{
				break;
			}
			continue;
		}

		if( !strcmp( pCurAdapterInfo->VidDev.szName, pWinInfo->VidDev.szName ) ) 
		{
			// Names are identical. Check the ordinal...

			if( pCurAdapterInfo->VidDev.nOrdinal == pWinInfo->VidDev.nOrdinal ) 
			{
				// Ordinals are identical. Check the flags...
				if( pCurAdapterInfo->VidDev.nFlags == pWinInfo->VidDev.nFlags ) 
				{
					// This is the matching adapter...
					break;
				}
			}
		}
	}
	if( i == _nAdapterArrayCount ) 
	{
		// Adapter not found. Falling back to the first adapter is only meaningful
		// if there is one: with no adapters enumerated _pAdapterArray is NULL and
		// &_pAdapterArray[0] is NULL, which was then dereferenced a few lines
		// below. Report it instead of faulting.
		if( _nAdapterArrayCount == 0 || _pAdapterArray == NULL ) {
			DEVPRINTF( "fvid_CreateWindow(): no D3D adapters available at all.\n" );
			return FALSE;
		}
		DEVPRINTF( "fvid_CreateWindow(): display %u ('%s') not found (%u enumerated); using the main display instead.\n",
			(unsigned)pWinInfo->VidDev.nOrdinal, pWinInfo->VidDev.szName, (unsigned)_nAdapterArrayCount );
		pCurAdapterInfo = &_pAdapterArray[0];
	}

	// Attempt to locate the specified mode in the enumeration table...
	//
	// Matched on resolution, colour depth and flags only. Depth and stencil are
	// taken from the enumerated mode rather than compared: the caller states a
	// desired depth/stencil but the driver may offer a different combination for
	// the same resolution and colour depth, and requiring equality then rejects
	// every candidate. On an Intel G45/G43 that left 640x480 32-bit 'not found
	// among 48 enumerated modes' even though the device supports it, and the
	// fallback below then selected 320x200 16-bit -- a paletted mode -- which
	// the renderer's cube map cannot use.
	//
	// fvid_Enumerate() fills this table windowed entries first (the synthetic
	// __aWindowResArray pass runs before the EnumAdapterModes fullscreen pass,
	// and the dedup keeps both because the RefreshRate-as-bWindowed cheat
	// differs), so "first resolution+colour hit, flags ignored" always yields a
	// windowed entry. The original code ignored flags wholesale because a strict
	// FVID_MODEFLAG_NONE request could match nothing at all (Intel G45/G43, see
	// above) -- but ignoring them on the first pass too meant every fullscreen
	// request silently degraded to windowed. Two passes: honour the requested
	// windowed/fullscreen flag first, then fall back to the old ignore-flags
	// behaviour with a log line, so a table without exclusive candidates still
	// produces a window instead of a silent downgrade.
	//
	// If the requested colour depth is not offered at all -- that adapter
	// enumerates 16-bit modes exclusively -- fall back to the deepest mode at the
	// requested resolution rather than to mode[0]. Falling back to mode[0] picks
	// 320x200 16-bit, a paletted mode the renderer's cube map cannot use, which
	// then faults.
	const BOOL bWantWindowed = ( pWinInfo->VidMode.nFlags & FVID_MODEFLAG_WINDOWED ) != 0;

	// A size that the display cannot show falls back to the desktop size,
	// which fvid_Enumerate always lists.
	BOOL bHaveResolutionMatch = FALSE;
	u32 nWantWidth = pWinInfo->VidMode.nPixelsAcross;
	u32 nWantHeight = pWinInfo->VidMode.nPixelsDown;
	for( u32 nTry = 0; nTry < 2 && !bHaveResolutionMatch; nTry++ )
	{
		if( nTry == 1 )
		{
			if( pCurAdapterInfo->nDesktopWidth == 0 || pCurAdapterInfo->nDesktopHeight == 0 ) break;
			nWantWidth = pCurAdapterInfo->nDesktopWidth;
			nWantHeight = pCurAdapterInfo->nDesktopHeight;
		}
		for( u32 nPass = 0; nPass < 2 && !bHaveResolutionMatch; nPass++ )
		{
			const BOOL bEnforceFlags = ( nPass == 0 );
			u32 nBestColour = 0;
			for( i=0; i<pCurAdapterInfo->nVidModeCount; i++ ) 
			{
				const FVidMode_t *pM = &pCurAdapterInfo->pVidModeArray[i].VidMode;

				if( pM->nPixelsAcross != nWantWidth ) continue;
				if( pM->nPixelsDown  != nWantHeight )  continue;
				if( bEnforceFlags && ( ( pM->nFlags & FVID_MODEFLAG_WINDOWED ) != 0 ) != bWantWindowed ) continue;

				if( pM->nColorBits == pWinInfo->VidMode.nColorBits ) {
					// Exact colour depth match. Keep scanning: the same
					// resolution/colour is enumerated once per depth format, and
					// D16 is first in the Xbox table. On PC D16 z-fights the
					// close door geometry, so take the deepest/stencil-richest
					// exact-colour entry instead of breaking on the first hit.
					nBestColour = pWinInfo->VidMode.nColorBits;
					if( !bHaveResolutionMatch ||
						pCurVidModeInfo->VidMode.nColorBits != pWinInfo->VidMode.nColorBits ||
						pM->nDepthBits > pCurVidModeInfo->VidMode.nDepthBits ||
						( pM->nDepthBits == pCurVidModeInfo->VidMode.nDepthBits &&
						  pM->nStencilBits > pCurVidModeInfo->VidMode.nStencilBits ) ) {
						pCurVidModeInfo = &pCurAdapterInfo->pVidModeArray[i];
						bHaveResolutionMatch = TRUE;
					}
					continue;
				}

				if( !bHaveResolutionMatch || pM->nColorBits > nBestColour ) {
					nBestColour = pM->nColorBits;
					pCurVidModeInfo = &pCurAdapterInfo->pVidModeArray[i];
					bHaveResolutionMatch = TRUE;
				}
			}
		}
	}
	if( bHaveResolutionMatch &&
		( nWantWidth != pWinInfo->VidMode.nPixelsAcross || nWantHeight != pWinInfo->VidMode.nPixelsDown ) )
	{
		DEVPRINTF( "fvid_CreateWindow(): the display cannot show %ux%u; using the desktop size %ux%u instead.\n",
			(unsigned)pWinInfo->VidMode.nPixelsAcross, (unsigned)pWinInfo->VidMode.nPixelsDown,
			(unsigned)nWantWidth, (unsigned)nWantHeight );
	}
	if( bHaveResolutionMatch &&
		( ( pCurVidModeInfo->VidMode.nFlags & FVID_MODEFLAG_WINDOWED ) != 0 ) != bWantWindowed )
	{
		DEVPRINTF( "fvid_CreateWindow(): no %s mode at %ux%u in the table; using a %s entry instead.\n",
			bWantWindowed ? "windowed" : "fullscreen",
			(unsigned)pWinInfo->VidMode.nPixelsAcross, (unsigned)pWinInfo->VidMode.nPixelsDown,
			bWantWindowed ? "fullscreen" : "windowed" );
	}
	if( bHaveResolutionMatch && pCurVidModeInfo->VidMode.nColorBits != pWinInfo->VidMode.nColorBits ) {
		DEVPRINTF( "fvid_CreateWindow(): %u-bit not available at %ux%u; using %u-bit instead.\n",
			(unsigned)pWinInfo->VidMode.nColorBits,
			(unsigned)pWinInfo->VidMode.nPixelsAcross, (unsigned)pWinInfo->VidMode.nPixelsDown,
			(unsigned)pCurVidModeInfo->VidMode.nColorBits );
	}
	if( !bHaveResolutionMatch )
	{
		// Mode not found. The fallback to the first enumerated mode is only valid
		// when there is one. With an empty mode array -- which is what happens
		// when D3D8 enumerates no modes for the requested renderer, e.g. a
		// machine with no usable hardware D3D8 device -- pVidModeArray is NULL and
		// the fallback yields NULL, and the assignment below faults. That is the
		// access violation at fdx8vid.cpp:597.
		DEVPRINTF( "fvid_CreateWindow(): %ux%u %u-bit not found among %u enumerated modes for adapter '%s'.\n",
			(unsigned)pWinInfo->VidMode.nPixelsAcross, (unsigned)pWinInfo->VidMode.nPixelsDown,
			(unsigned)pWinInfo->VidMode.nColorBits,
			(unsigned)pCurAdapterInfo->nVidModeCount, pCurAdapterInfo->VidDev.szName );
		// Dump what the adapter actually offers. Guessing at which field fails to
		// match wastes a build for a test cycle, and the enumeration is small.
		DEVPRINTF( "fvid_CreateWindow(): wanted %ux%u, colour %u, depth %u, stencil %u, flags 0x%02X.\n",
			(unsigned)pWinInfo->VidMode.nPixelsAcross, (unsigned)pWinInfo->VidMode.nPixelsDown,
			(unsigned)pWinInfo->VidMode.nColorBits, (unsigned)pWinInfo->VidMode.nDepthBits,
			(unsigned)pWinInfo->VidMode.nStencilBits, (unsigned)pWinInfo->VidMode.nFlags );
		for( u32 nMode = 0; nMode < pCurAdapterInfo->nVidModeCount; nMode++ ) {
			const FVidMode_t *pM = &pCurAdapterInfo->pVidModeArray[nMode].VidMode;
			DEVPRINTF( "    mode[%2u] %4ux%-4u colour %2u depth %2u stencil %2u flags 0x%02X\n",
				(unsigned)nMode, (unsigned)pM->nPixelsAcross, (unsigned)pM->nPixelsDown,
				(unsigned)pM->nColorBits, (unsigned)pM->nDepthBits, (unsigned)pM->nStencilBits,
				(unsigned)pM->nFlags );
		}

		if( pCurAdapterInfo->nVidModeCount == 0 || pCurAdapterInfo->pVidModeArray == NULL ) {
			DEVPRINTF( "fvid_CreateWindow(): that adapter reports no video modes.\n" );
			return FALSE;
		}
		pCurVidModeInfo = &pCurAdapterInfo->pVidModeArray[0];
	}

	_D3DDevType = _EnumD3DDevType;

	_CurAdapterInfo = *pCurAdapterInfo;
	_CurVidModeInfo = *pCurVidModeInfo;

	_CurAdapterInfo.nVidModeCount = 0;
	_CurAdapterInfo.pVidModeArray = NULL;

	FVid_Win = *pWinInfo;
	FVid_Dev = _CurAdapterInfo.VidDev;
	FVid_Mode = _CurVidModeInfo.VidMode;

	// The presentation follows the REQUEST, not the matched table entry.
	// This port never changes the display mode: "fullscreen" only means a
	// window with no frame that covers the display, with the requested
	// backbuffer presented into it. When the table has no fullscreen entry
	// at the requested size, the matcher above falls back to a windowed
	// entry -- keep the user's choice anyway, or a fullscreen request at a
	// non-desktop resolution would come up with a title bar (the R166 fork
	// port regressed exactly that).
	FVid_Mode.nFlags = ( FVid_Mode.nFlags & ~FVID_MODEFLAG_WINDOWED ) |
					   ( pWinInfo->VidMode.nFlags & FVID_MODEFLAG_WINDOWED );

	FDX8_pD3D = Direct3DCreate8( D3D_SDK_VERSION );

	if( _CreateWindow() ) 
	{
		fdx8_InitD3DState();
		if( _CallWindowCallbackFunctions( FDX8VID_EVENT_WINDOW_CREATED ) ) 
		{
			return TRUE;
		}

		_DestroyWindow();

		return FALSE;
	} 
	else 
	{
		FDX8_SAFE_RELEASE( FDX8_pD3D );
		return FALSE;
	}
}


//
//
//
void fvid_DestroyWindow( void ) 
{
	DEVPRINTF( "fvid: fvid_DestroyWindow()\n" );
	FASSERT( _bModuleInitialized );

	if( FVid_bOnline ) 
	{
		_CallWindowCallbackFunctions( FDX8VID_EVENT_WINDOW_DESTROYED );

		if( FVid_bBegin ) 
		{
			fvid_End();
		}

		_DestroyWindow();
	}
}


//
//
//
BOOL fvid_IsMinimized( void ) 
{
	FASSERT( _bModuleInitialized );

	if( FVid_bOnline ) 
	{
		return _bMinimized;
	} 
	else 
	{
		return FALSE;
	}
}


//
//
//
BOOL fvid_HasUserClosedWindow( void ) 
{
	FASSERT( _bModuleInitialized );

	if( FVid_bOnline ) 
	{
		return _bUserClickedClose;
	}

	return FALSE;
}


//
//
//

BOOL fvid_Begin( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	FASSERT( !FVid_bBegin );

	FVid_bBegin = TRUE;

	fcolor_GenerateMotifs();
	fvid_IncrementFrameCounter();
	fmesh_ResetLightList();

	FDX8_pDev->BeginScene();

	// If the graphics window is minimized, there's no need to have the game
	// render anything...
	return !_bMinimized;
}


//
// TEMPORARY DIAGNOSTIC -- sample the back buffer at several points inside ONE
// frame.
//
// The device readback is clean: right FVF and stride, the diagnostic triangle's
// own vertices (0,0)/(0,480)/(640,0) in magenta, GetRenderTarget returning the
// same pointer as GetBackBuffer, a projection that maps them across the whole
// screen, and DrawPrimitive returning D3D_OK. Against that, the buffer still
// holds only the clear colour afterwards -- so either the draw never rasterizes
// or something after it clears the frame. Sampling the same frame at several
// points separates the two without either assumption.
//
 void fvid_End( void ) 
 {
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	if( FVid_bBegin ) 
	{
		_bBeginEndCalled = TRUE;

		fperf_RenderPerf();

		#if !FANG_PRODUCTION_BUILD && !FANG_DEBUG_BUILD
			if ( FPerf_nDisplayPerfType != FPERF_TYPE_NONE )
			{
				MEMORYSTATUS stat;
				GlobalMemoryStatus( &stat );
				if ( ((u32)FLoop_nTotalLoopSecs % 15) < 2 )
				{
					if ( FRes_CFHeap.GetFreeBytes() <= 0 || ((s32)stat.dwAvailPhys - (s32)(64 * 1024 * 1024)) <= 0 )
					{
						ftext_DebugPrintf( 0.5f, 0.3f, "~s1.50~c99111199~w1~acCURRENTLY EXCEEDING MEMORY!!!" );
					}
				}
			}
		#endif

//	to spew the heap status and allocations to the stdo
//		if (FVid_nSwapCounter == 250)
//		{
//			fheap_ShowMemoryTracking();
//		}
//
		ftext_Draw();


		if( _pFcnDrawOverlay ) {
			_pFcnDrawOverlay();
		}

		FVid_bBegin = FALSE;

		FDX8_pDev->EndScene();


	}
}


//
//
//
BOOL fvid_Swap( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	FASSERT( !FVid_bBegin );

//	_fsound_Update();

	frenderer_PopAll();

	if( _bBeginEndCalled ) 
	{
		_bBeginEndCalled = FALSE;
		_SwapBuffers();
		return TRUE;
	} 
	else 
	{
		DEVPRINTF( "fvid_Swap(): Begin/End vid functions have not been called. Cannot render.\n" );
		_bBeginEndCalled = FALSE;
		return TRUE;
	}
}


//
//
//
void fvid_Flush( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	FASSERT( !FVid_bBegin );

	// No implementation necessary for DX8.
}


//
//
//
void fvid_ResetFrameCounter( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	FVid_nFrameCounter = 1;
	FVid_bPrintHiFreqErrMsg = FALSE;
}


//
//
//
void fvid_IncrementFrameCounter( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	FVid_nFrameCounter++;

	FVid_bPrintHiFreqErrMsg = FALSE;
	if( !(FVid_nFrameCounter & 63) ) 
	{
		FVid_bPrintHiFreqErrMsg = TRUE;
	} 
}


//
// Returns the size of the screen-grab buffer, in bytes.
//
u32 fvid_GetScreenGrabBufferSizeInBytes( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	return (FVid_Mode.nPixelsAcross * FVid_Mode.nPixelsDown * sizeof(u32) );
}


//
// Stores the contects of the front buffer into the pDestBuffer.
// Each pixel will be converted to A8R8G8B8 format (char[0]=blue, char[1]=green, char[2]=red, char[3]=alpha)
//
BOOL fvid_ScreenGrab( void *pDestBuffer, u32 nBufferBytes ) 
{
#if FANG_PLATFORM_XB
	// TODO
	return FALSE;
#else
	IDirect3DSurface8 *pSurface;
	D3DLOCKED_RECT LockedRect;
	u32 nScreenGrabBytes;

	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	nScreenGrabBytes = FVid_Mode.nPixelsAcross * FVid_Mode.nPixelsDown * sizeof(u32);

	if( nBufferBytes < nScreenGrabBytes ) 
	{
		DEVPRINTF( "fvid_ScreenGrab(): Insufficient buffer size specified: %u (%u needed)\n", nBufferBytes, nScreenGrabBytes );
		return FALSE;
	}

	if( FAILED( FDX8_pDev->CreateImageSurface( FVid_Mode.nPixelsAcross, FVid_Mode.nPixelsDown, D3DFMT_A8R8G8B8, &pSurface ) ) ) 
	{
		DEVPRINTF( "fvid_ScreenGrab(): Could not create temporary D3D surface.\n" );
		return FALSE;
	}

	if( FAILED( FDX8_pDev->GetFrontBuffer( pSurface ) ) ) 
	{
		pSurface->Release();
		DEVPRINTF( "fvid_ScreenGrab(): Could not grab screen.\n" );
		return FALSE;
	}

	pSurface->LockRect( &LockedRect, NULL, D3DLOCK_READONLY );

	fang_MemCopy( pDestBuffer, LockedRect.pBits, nScreenGrabBytes );

	pSurface->UnlockRect();
	pSurface->Release();

	return TRUE;
#endif
}


//
// fUnitGamma can range from 0.0f to 1.0f (0.5f is default)
//
void fvid_SetGamma( f32 fUnitGamma ) 
{
	int i, nNormalGamma, nGammaExtent, nGamma;
	f32 fInterp, fVal;
	D3DGAMMARAMP GammaRamp;

	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	FASSERT_UNIT_FLOAT( fUnitGamma );

	if( fUnitGamma >= 0.5f ) {
		fInterp = (fUnitGamma - 0.5f) * 2.0f;
	} else {
		fInterp = 1.0f - (fUnitGamma * 2.0f);
	}

	for( i=0, nNormalGamma=0; i<256; i++, nNormalGamma+=256 ) {
		if( fUnitGamma >= 0.5f ) {
			// Calculate the max gamma...
			fVal = (f32)(256 - i);
			nGammaExtent = 65536 - (int)( fVal * fVal * fVal * 0.00390625f );
		} else {
			// Calculate the min gamma...
			fVal = (f32)i;
			nGammaExtent = (int)( fVal * fVal * fVal * 0.00390625f );
		}

		// Interpolate between normal gamma and the extent that was calculated...
		nGamma = nNormalGamma + (int)( (f32)(nGammaExtent - nNormalGamma) * fInterp );
		FMATH_CLAMP( nGamma, 0, 65535 );

		// Set the D3D ramp...
		GammaRamp.red[i] = nGamma;
		GammaRamp.green[i] = nGamma;
		GammaRamp.blue[i] = nGamma;
	}

	FDX8_pDev->SetGammaRamp( D3DSGR_NO_CALIBRATION, &GammaRamp );
}


//
//
//
void fdx8vid_RegisterWindowCallbackFunction( FDX8VidWindowCallback_t *pFcnWindowCallback ) 
{
	FASSERT( _bModuleInitialized );

	if( pFcnWindowCallback == NULL ) 
	{
		return;
	}

	FASSERT( _FindWindowCallbackFunction( pFcnWindowCallback ) == -1 );
	FASSERT( _nWindowCallbackCount < _MAX_WINDOW_CREATION_CALLBACK_FCNS );

	_ppFcnWindowCallbackTable[_nWindowCallbackCount++] = pFcnWindowCallback;
}


//
//
//
void fdx8vid_UnregisterWindowCallbackFunction( FDX8VidWindowCallback_t *pFcnWindowCallback ) 
{
	int i, nIndex;

	FASSERT( _bModuleInitialized );

	if( pFcnWindowCallback == NULL ) {
		return;
	}

	nIndex = _FindWindowCallbackFunction( pFcnWindowCallback );

	if( nIndex != -1 ) {
		// Function found...

		for( i=nIndex+1; i<_nWindowCallbackCount; i++ ) {
			_ppFcnWindowCallbackTable[i-1] = _ppFcnWindowCallbackTable[i];
		}

		_nWindowCallbackCount--;
	}
}


//
//
//
HWND fdx8vid_GetWindowHandle( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	return _hWnd;
}


//
//
//
BOOL fdx8vid_IsCursorEnabled( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	return _bCursorOn;
}


//
//
//
void fdx8vid_EnableCursor( BOOL bEnable ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	_bCursorOn = bEnable;

	if( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) 
	{
		if( _bCursorOn ) 
		{
#			if FANG_PLATFORM_WIN
				SetCursor( _hCursor );
#			endif
		} 
		else 
		{
#			if FANG_PLATFORM_WIN
				SetCursor( NULL );
#			endif
		}
	} 
	else 
	{
#		if FANG_PLATFORM_WIN
			FDX8_pDev->ShowCursor( _bCursorOn );
#		endif
	}
}

//
// Raw-input mouse look: on hosts that derive raw deltas from cursor position
// (Wine/X11 does), motion stops dead the moment the hidden cursor reaches the
// edge of the screen or window -- the mouse "wall of turning", where the view
// stops turning and reversing the mouse only unwinds what it already turned.
// Keep the cursor off the client edges instead: warp it to the centre once it
// gets within _RAW_WARP_MARGIN of one, and drop the warp's own raw event (if
// the host reports one) so the jump never reaches the game. Called from both
// _WndProc (WM_INPUT) and fdx8vid_GetMouseDelta so a cursor already parked
// against an edge -- where no further input events will ever arrive -- is
// still rescued. Only while the cursor is hidden: menus show it and must not
// have it yanked out from under the pointer.
//
enum { _RAW_WARP_MARGIN = 64, _RAW_WARP_SKIP_EVENTS = 1 };

static void _RecenterRawMouseIfNearEdge( void )
{
	RECT oRC;
	POINT oPt;

	if( !_bReady || !_bHaveFocus || !_bRawMouseSeen || _bCursorOn )
	{
		return;
	}

	GetCursorPos( &oPt );
	ScreenToClient( _hWnd, &oPt );
	GetClientRect( _hWnd, &oRC );
	if( ( oPt.x < _RAW_WARP_MARGIN ) || ( oPt.x >= ( oRC.right - _RAW_WARP_MARGIN ) ) ||
		( oPt.y < _RAW_WARP_MARGIN ) || ( oPt.y >= ( oRC.bottom - _RAW_WARP_MARGIN ) ) )
	{
		POINT oCentre;
		oCentre.x = ( oRC.left + oRC.right ) / 2;
		oCentre.y = ( oRC.top + oRC.bottom ) / 2;
		ClientToScreen( _hWnd, &oCentre );
		_uRawWarpSkip = _RAW_WARP_SKIP_EVENTS;
		SetCursorPos( oCentre.x, oCentre.y );
		{
			static BOOL _bLoggedWarp = FALSE;
			if( !_bLoggedWarp )
			{
				_bLoggedWarp = TRUE;
				DEVPRINTF( "fvid: raw mouse recenter warp active (cursor near client edge %d,%d -> centre).\n",
					(int)oPt.x, (int)oPt.y );
			}
		}
	}
}

//
// Mouse look plumbing: consume the deltas/wheel notches _WndProc accumulated
// since the previous call. Game thread reads, WndProc writes -- same thread in
// this port, but the Interlocked ops keep it correct either way. The wheel
// is also consumed by the fpadio sampling thread (keyboard synth pulses).
//
void fdx8vid_GetMouseDelta( LONG *pnDX, LONG *pnDY )
{
	// Rescue an edge-parked raw-input cursor even when no input events are
	// arriving (they stop entirely once the pointer can't move any more).
	_RecenterRawMouseIfNearEdge();

	if( pnDX )
	{
		*pnDX = InterlockedExchange( &_nMouseLookDX, 0 );
	}
	if( pnDY )
	{
		*pnDY = InterlockedExchange( &_nMouseLookDY, 0 );
	}
}

//
// Consumes the accumulated mouse wheel notches (+1 per wheel-up detent,
// -1 per wheel-down detent) and returns the net since the last call.
//
LONG fdx8vid_ConsumeMouseWheel( void )
{
	return InterlockedExchange( &_nWheelNotches, 0 );
}


//
//
//
void fdx8vid_SetCursorPosition( u32 nScreenspaceX, u32 nScreenspaceY ) 
{
	POINT CursorPoint;

	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	_nCursorX = nScreenspaceX;
	_nCursorY = nScreenspaceY;

	CursorPoint.x = _nCursorX;
	CursorPoint.y = _nCursorY;
#	if FANG_PLATFORM_WIN
		ClientToScreen( _hWnd, &CursorPoint );
		SetCursorPos( CursorPoint.x, CursorPoint.y );
#	endif
}


//
//
//
void fdx8vid_GetCursorPosition( u32 *pnScreenspaceX, u32 *pnScreenspaceY ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	if( pnScreenspaceX ) 
	{
		*pnScreenspaceX = _nCursorX;
	}
	if( pnScreenspaceY ) 
	{
		*pnScreenspaceY = _nCursorY;
	}
}


//
//
//
BOOL fdx8vid_IsWindowCallbackFunctionRegistered( FDX8VidWindowCallback_t *pFcnWindowCallback ) 
{
	FASSERT( _bModuleInitialized );

	if( pFcnWindowCallback == NULL ) 
	{
		return TRUE;
	}

	if( _FindWindowCallbackFunction( pFcnWindowCallback ) != -1 ) 
	{
		return TRUE;
	} 
	else 
	{
		return FALSE;
	}
}


//
//
//
BOOL fdx8vid_CheckDeviceFormat( DWORD nUsageFlags, D3DRESOURCETYPE nResourceType, D3DFORMAT nFormatToCheck ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	if( SUCCEEDED( FDX8_pD3D->CheckDeviceFormat(
						_CurAdapterInfo.nD3DAdapterIndex,
						_D3DDevType,
						_CurVidModeInfo.DisplayMode.Format,
						nUsageFlags,
						nResourceType,
						nFormatToCheck
						) ) ) 
	{
		return TRUE;
	}

	return FALSE;
}


//
//
//
BOOL fdx8vid_CheckDepthStencilMatch( D3DFORMAT nColorFormat, D3DFORMAT nDepthStencilFormat ) 
{
	HRESULT nResult;

	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	nResult = FDX8_pD3D->CheckDepthStencilMatch(
						_CurAdapterInfo.nD3DAdapterIndex,
						_D3DDevType,
						_CurVidModeInfo.DisplayMode.Format,
						nColorFormat,
						nDepthStencilFormat
					);

	if( nResult == D3D_OK ) 
	{
		return TRUE;
	}

	return FALSE;
}


//
//
//
BOOL fdx8vid_SetCursor( HCURSOR hCursor ) 
{
#if FANG_PLATFORM_WIN
	HRESULT hr;
	ICONINFO IconInfo;
	LPDIRECT3DSURFACE8 pCursorBitmap = NULL;
	HDC ColorHDC, MaskHDC, ScreenHDC;
	BITMAP BitMap;
	DWORD nWidth, nHeightSrc, nHeightDest, *pnBitmap;
	COLORREF ColorRef, ColorMask;
	UINT x, y;
	BITMAPINFO BitMapInfo;
	COLORREF *pArrayColor, *pArrayMask;
	HGDIOBJ hGDIObjOld;
	BOOL bBWCursor, bSuccess;

	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	_hCursor = 0;

	if( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) 
	{
		_hCursor = hCursor;
		SetClassLong( _hWnd, GCL_HCURSOR, (long)hCursor );
		return TRUE;
	}

	bSuccess = FALSE;
	ColorHDC = NULL;
	MaskHDC = NULL;
	ScreenHDC = NULL;
	pArrayColor = NULL;
	pArrayMask = NULL;

	ZeroMemory( &IconInfo, sizeof(IconInfo) );
	if( !GetIconInfo( hCursor, &IconInfo ) ) 
	{
		goto _ExitSetCursor;
	}

	if( !GetObject( (HGDIOBJ)IconInfo.hbmMask, sizeof(BITMAP), (LPVOID)&BitMap ) ) 
	{
		goto _ExitSetCursor;
	}

	nWidth = BitMap.bmWidth;
	nHeightSrc = BitMap.bmHeight;

	if( IconInfo.hbmColor == NULL ) 
	{
		bBWCursor = TRUE;
		nHeightDest = nHeightSrc >> 1;
	} 
	else 
	{
		bBWCursor = FALSE;
		nHeightDest = nHeightSrc;
	}

	// Create a surface for the fullscreen cursor...
	if( FAILED( hr = FDX8_pDev->CreateImageSurface( nWidth, nHeightDest, D3DFMT_A8R8G8B8, &pCursorBitmap ) ) ) 
	{
		goto _ExitSetCursor;
	}

	pArrayMask = new DWORD[nWidth * nHeightSrc];
	if( pArrayMask == NULL ) 
	{
		goto _ExitSetCursor;
	}

	ZeroMemory( &BitMapInfo, sizeof(BitMapInfo) );
	BitMapInfo.bmiHeader.biSize = sizeof(BitMapInfo.bmiHeader);
	BitMapInfo.bmiHeader.biWidth = nWidth;
	BitMapInfo.bmiHeader.biHeight = nHeightSrc;
	BitMapInfo.bmiHeader.biPlanes = 1;
	BitMapInfo.bmiHeader.biBitCount = 32;
	BitMapInfo.bmiHeader.biCompression = BI_RGB;

	ScreenHDC = GetDC( NULL );
	MaskHDC = CreateCompatibleDC( ScreenHDC );
	if( MaskHDC == NULL ) 
	{
		goto _ExitSetCursor;
	}

	hGDIObjOld = SelectObject( MaskHDC, IconInfo.hbmMask );
	GetDIBits( MaskHDC, IconInfo.hbmMask, 0, nHeightSrc, pArrayMask, &BitMapInfo, DIB_RGB_COLORS );
	SelectObject( MaskHDC, hGDIObjOld );

	if( !bBWCursor ) 
	{
		pArrayColor = new DWORD[nWidth * nHeightDest];
		ColorHDC = CreateCompatibleDC( GetDC( NULL ) );
		if( ColorHDC == NULL ) 
		{
			goto _ExitSetCursor;
		}
		SelectObject( ColorHDC, IconInfo.hbmColor );
		GetDIBits( ColorHDC, IconInfo.hbmColor, 0, nHeightDest, pArrayColor, &BitMapInfo, DIB_RGB_COLORS );
	}

	// Transfer cursor image into the surface...
	D3DLOCKED_RECT LockedRect;
	pCursorBitmap->LockRect( &LockedRect, NULL, 0 );
	pnBitmap = (DWORD*)LockedRect.pBits;
	for( y = 0; y<nHeightDest; y++ ) 
	{
		for( x = 0; x<nWidth; x++ ) 
		{
			if( bBWCursor ) 
			{
				ColorRef = pArrayMask[nWidth*(nHeightDest-1-y) + x];
				ColorMask = pArrayMask[nWidth*(nHeightSrc-1-y) + x];
			} 
			else 
			{
				ColorRef = pArrayColor[nWidth*(nHeightDest-1-y) + x];
				ColorMask = pArrayMask[nWidth*(nHeightDest-1-y) + x];
			}

			if( ColorMask == 0 ) 
			{
				pnBitmap[nWidth*y + x] = 0xff000000 | ColorRef;
			} 
			else 
			{
				pnBitmap[nWidth*y + x] = 0x00000000;
			}
		}
	}
	pCursorBitmap->UnlockRect();

	// Set the device cursor...
	if( FAILED( hr = FDX8_pDev->SetCursorProperties( IconInfo.xHotspot, IconInfo.yHotspot, pCursorBitmap ) ) ) 
	{
		goto _ExitSetCursor;
	}

	_hCursor = hCursor;
	bSuccess = TRUE;

_ExitSetCursor:
	if( IconInfo.hbmMask != NULL ) 
	{
		DeleteObject( IconInfo.hbmMask );
	}

	if( IconInfo.hbmColor != NULL ) 
	{
		DeleteObject( IconInfo.hbmColor );
	}

	if( ScreenHDC != NULL ) 
	{
		ReleaseDC( NULL, ScreenHDC );
	}

	if( ColorHDC != NULL ) 
	{
		DeleteDC( ColorHDC );
	}

	if( MaskHDC != NULL ) 
	{
		DeleteDC( MaskHDC );
	}

	SAFE_DELETE_ARRAY( pArrayColor );
	SAFE_DELETE_ARRAY( pArrayMask );
	FDX8_SAFE_RELEASE( pCursorBitmap );

	return bSuccess;
#else
	return TRUE;
#endif
}


//
//
//
void fdx8vid_MinimizeWindow( void ) 
{
#if FANG_PLATFORM_WIN
	WINDOWPLACEMENT Placement;

	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	Placement.length = sizeof(WINDOWPLACEMENT);
	GetWindowPlacement( _hWnd, &Placement );

	Placement.length = sizeof(WINDOWPLACEMENT);
	Placement.flags = 0;
	Placement.showCmd = SW_MINIMIZE;
	SetWindowPlacement( _hWnd, &Placement );
#endif
}


//
//
//
void fdx8vid_RestoreWindow( void ) 
{
#if FANG_PLATFORM_WIN
	WINDOWPLACEMENT Placement;

	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );

	Placement.length = sizeof(WINDOWPLACEMENT);
	GetWindowPlacement( _hWnd, &Placement );

	Placement.length = sizeof(WINDOWPLACEMENT);
	Placement.flags = 0;
	Placement.showCmd = SW_RESTORE;
	SetWindowPlacement( _hWnd, &Placement );

	SetForegroundWindow( _hWnd );
#endif
}


//
//
//
BOOL fdx8vid_HaveFocus( void ) 
{
	FASSERT( _bModuleInitialized );
	FASSERT( FVid_bOnline );
	return _bHaveFocus && !_bMinimized;
}


//
//
//
void fdx8vid_RegisterMouseCallback( FDX8VidMouseCallback_t *pMouseCallback, void *pParm ) 
{
	FASSERT( _bModuleInitialized );
	_pMouseCallback = pMouseCallback;
	_pMouseCallbackParm = pParm;
}


//
//
//
FDX8VidMouseCallback_t *fdx8vid_GetMouseCallback( void ) 
{
	FASSERT( _bModuleInitialized );
	return _pMouseCallback;
}


//
//
//
void *fdx8vid_GetMouseCallbackParm( void ) 
{
	FASSERT( _bModuleInitialized );
	return _pMouseCallbackParm;
}


//
//
//
static void _ClearData( void ) 
{
	FVid_bOnline = FALSE;

	FDX8_pD3D = NULL;
	FDX8_pDev = NULL;
	FDX8_pSurfBack = NULL;
	FDX8_pSurfDepthStencil = NULL;

	_bEnumerated = FALSE;
	_nAdapterArrayCount = 0;
	_pAdapterArray = NULL;

	_ClearVideoData();
}


//
//
//
static void _ClearVideoData( void ) 
{
	FANG_ZEROSTRUCT( FVid_Dev );
	FANG_ZEROSTRUCT( FVid_Mode );
	FANG_ZEROSTRUCT( FVid_Win );

	_bWeCreatedTheWindow = FALSE;
	_hWnd = NULL;
	_bMinimized = FALSE;

	_bBeginEndCalled = FALSE;

	FVid_bBegin = FALSE;
	FVid_nFrameCounter = 0;
	FVid_bPrintHiFreqErrMsg = FALSE;
}


//
//
//
static void _Enumerate( void ) 
{
	u32 nD3DMaxAdapters, nD3DMaxModes, nModeCount, nCFormatCount, nWindowResTableCount, nValidWindowResCount;
	u32 m, f, d, i, j;
	_AdapterInfo_t *pAdapterInfo;
	_VidModeInfo_t *pVidModeArray;
	UINT nD3DAdapterIndex, nD3DModeIndex;
	D3DDISPLAYMODE OrigDisplayMode;
	D3DADAPTER_IDENTIFIER8 AdapterID;
	D3DCAPS8 DeviceCaps;
	D3DDISPLAYMODE aMode[_MAX_D3D_MODES_PER_ADAPTER];
	D3DFORMAT aCFormat[_MAX_D3D_FORMATS_PER_ADAPTER];
	D3DFORMAT aDSFormat[_MAX_D3D_FORMATS_PER_ADAPTER][_MAX_D3D_FORMATS_PER_ADAPTER];
	u32 anDSFormatCount[_MAX_D3D_FORMATS_PER_ADAPTER];
	BOOL bScanningFullscreen;

#if FANG_PLATFORM_WIN
	static const D3DFORMAT __aDSFormat[] = { D3DFMT_D32, D3DFMT_D24S8, D3DFMT_D24X4S4, D3DFMT_D24X8, D3DFMT_D16, D3DFMT_D15S1, D3DFMT_UNKNOWN };
#else
	static const D3DFORMAT __aDSFormat[] = { D3DFMT_D24S8, D3DFMT_D16, D3DFMT_UNKNOWN };
#endif

	static const struct { u16 nWidth, nHeight; } __aWindowResArray[] = {
		320,	200,
		320,	240,
		400,	300,
		480,	360,
		512,	384,
		640,	400,
		640,	480,
		720,	480,
		720,	576,
		800,	600,
		960,	720,
		1024,	768,
		1152,	864,
		1280,	720,
		1280,	960,
		1280,	1024,
		1600,	900,
		1600,	1200,
		1920,	1080,
		1920,	1200,
		1920,	1440,
		2048,	1536,
		0,0
	};

	if( FDX8_pD3D == NULL ) 
	{
		// D3D8 object could not be obtained...
		return;
	}

	// Count entries in __aWindowResArray[]...
	for( nWindowResTableCount=0; __aWindowResArray[nWindowResTableCount].nWidth!=0; nWindowResTableCount++ );

	_nAdapterArrayCount = 0;

	nD3DMaxAdapters = FDX8_pD3D->GetAdapterCount();

	_pAdapterArray = (_AdapterInfo_t *)fang_Malloc( nD3DMaxAdapters * sizeof(_AdapterInfo_t), 0 );
	if( _pAdapterArray == NULL ) 
	{
		// Not enough memory. Exit reporting no enumerated devices...
		return;
	}

	pVidModeArray = (_VidModeInfo_t *)fang_Malloc( _MAX_VIDMODES * sizeof(_VidModeInfo_t), 0 );
	if( pVidModeArray == NULL ) 
	{
		// Not enough memory...
		fang_Free( _pAdapterArray );
		return;
	}

	for( nD3DAdapterIndex=0; nD3DAdapterIndex<nD3DMaxAdapters; nD3DAdapterIndex++ ) 
	{
		pAdapterInfo = &_pAdapterArray[_nAdapterArrayCount];

		pAdapterInfo->nD3DAdapterIndex = nD3DAdapterIndex;
		pAdapterInfo->nDesktopWidth = 0;
		pAdapterInfo->nDesktopHeight = 0;
		pAdapterInfo->VidDev.nFlags = 0;
		pAdapterInfo->VidDev.nOrdinal = 0;
		pAdapterInfo->VidDev.nRenderer = (u8)_nRenderer;

		if( FAILED( FDX8_pD3D->GetAdapterIdentifier( nD3DAdapterIndex, 0, &AdapterID ) ) ) 
		{
			// Could not get adapter ID. Skip this adapter...
			continue;
		}

#if FANG_PLATFORM_WIN
		if( FDX8_pD3D->GetAdapterDisplayMode( nD3DAdapterIndex, &OrigDisplayMode ) != D3D_OK ) 
		{
			// Trouble obtaining the current display mode. Skip this adapter...
			continue;
		}
		pAdapterInfo->nDesktopWidth = OrigDisplayMode.Width;
		pAdapterInfo->nDesktopHeight = OrigDisplayMode.Height;
		DEVPRINTF( "fvid: adapter %u desktop %ux%u.\n", (unsigned)nD3DAdapterIndex,
			(unsigned)OrigDisplayMode.Width, (unsigned)OrigDisplayMode.Height );
#else
		fang_MemZero( &OrigDisplayMode, sizeof(OrigDisplayMode) );
		nValidWindowResCount = 0;
#endif

		if( FAILED( FDX8_pD3D->GetDeviceCaps( nD3DAdapterIndex, _EnumD3DDevType, &DeviceCaps ) ) ) 
		{
			// Could not retrieve device caps. Skip this adapter...
			continue;
		}

		// Copy device name into public structure...
		strncpy( pAdapterInfo->VidDev.szName, AdapterID.Description, FVID_DEVNAME_LEN );
		pAdapterInfo->VidDev.szName[FVID_DEVNAME_LEN] = 0;

		// Remove trailing spaces from adapter name...
		s32 nStringPos = fclib_strlen( pAdapterInfo->VidDev.szName ) - 1;
		for( ; nStringPos >= 0; --nStringPos ) 
		{
			if( pAdapterInfo->VidDev.szName[nStringPos] != ' ' ) 
			{
				pAdapterInfo->VidDev.szName[nStringPos+1] = 0;
				break;
			}
		}

		// Set ordinal...
		for( i=0; i<nD3DAdapterIndex; i++ ) 
		{
			if( !strcmp( pAdapterInfo->VidDev.szName, _pAdapterArray[i].VidDev.szName ) ) 
			{
				// Names are identical. Increment ordinal...
				pAdapterInfo->VidDev.nOrdinal++;
			}
		}

		if( DeviceCaps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT ) 
		{
			pAdapterInfo->VidDev.nFlags |= FVID_DEVFLAG_HW_TNL;
		}

#if FANG_PLATFORM_WIN
		// Count the number of valid window resolutions...
		nValidWindowResCount = 0;
		for( i=0; i<nWindowResTableCount; i++ ) 
		{
			if( __aWindowResArray[i].nWidth  < OrigDisplayMode.Width &&
				__aWindowResArray[i].nHeight < OrigDisplayMode.Height ) 
			{
				nValidWindowResCount++;
			}
		}
#endif

		nModeCount = 0;
		nCFormatCount = 0;

		FASSERT( FANG_PLATFORM_XB==0 || FANG_PLATFORM_XB==1 );
		for( bScanningFullscreen=FANG_PLATFORM_XB; bScanningFullscreen<2; bScanningFullscreen++ ) 
		{
			if( !bScanningFullscreen && !(DeviceCaps.Caps2 & D3DCAPS2_CANRENDERWINDOWED) ) 
			{
				// This adapter cannot render to a window, so don't enumerate window modes...
				continue;
			}

			if( bScanningFullscreen ) 
			{
				nD3DMaxModes = FDX8_pD3D->GetAdapterModeCount( nD3DAdapterIndex );
				if( nD3DMaxModes == 0 ) 
				{
					// No modes for this adapter. Skip it...
					continue;
				}
			} 
			else 
			{
				FASSERT( !FANG_PLATFORM_XB );
				// One more windowed entry than the table: the desktop size, which the table never has.
				nD3DMaxModes = nValidWindowResCount + 1;
			}

			for( nD3DModeIndex=0; nD3DModeIndex<nD3DMaxModes; nD3DModeIndex++ ) 
			{
				D3DDISPLAYMODE DisplayMode;

				if( nModeCount >= _MAX_D3D_MODES_PER_ADAPTER ) 
				{
					// Too many modes....
					break;
				}

				if( bScanningFullscreen ) 
				{
					if( FAILED( FDX8_pD3D->EnumAdapterModes( nD3DAdapterIndex, nD3DModeIndex, &DisplayMode ) ) ) 
					{
						// Could not enumerate this adapter mode. Skip it...
						continue;
					}

					DisplayMode.RefreshRate = 0;	// Note: we cheat and use RefreshRate as bWindowed
				} 
				else 
				{
					FASSERT( !FANG_PLATFORM_XB );

					if( nD3DModeIndex == nValidWindowResCount )
					{
						DisplayMode.Width  = OrigDisplayMode.Width;
						DisplayMode.Height = OrigDisplayMode.Height;
						DisplayMode.Format = OrigDisplayMode.Format;
						DisplayMode.RefreshRate = 1;	// Note: we cheat and use RefreshRate as bWindowed
					}

					j = 0;
					for( i=0; i<nWindowResTableCount; i++ ) 
					{
						if( __aWindowResArray[i].nWidth  < OrigDisplayMode.Width &&
							__aWindowResArray[i].nHeight < OrigDisplayMode.Height ) 
						{

							if( j++ == nD3DModeIndex ) 
							{
								DisplayMode.Width  = __aWindowResArray[i].nWidth;
								DisplayMode.Height = __aWindowResArray[i].nHeight;
								DisplayMode.Format = OrigDisplayMode.Format;
								DisplayMode.RefreshRate = 1;	// Note: we cheat and use RefreshRate as bWindowed
								break;
							}
						}
					}
				}

				if( !_FindColorFmtInfo( DisplayMode.Format ) ) 
				{
					// This format isn't recognized by this module's tables. Skip it...
					continue;
				}

				// Filter out refresh rates...
				for( m=0; m<nModeCount; m++ ) 
				{
					if( (aMode[m].Width  == DisplayMode.Width ) &&
						(aMode[m].Height == DisplayMode.Height) &&
						(aMode[m].Format == DisplayMode.Format) &&
						(aMode[m].RefreshRate == DisplayMode.RefreshRate) ) 
					{	// Note: RefreshRate is really bWindowed
						// Mode already exists...
						break;
					}
				}
				if( m == nModeCount ) 
				{
					// We found a new mode. Add it to our list of modes...
					aMode[nModeCount++] = DisplayMode;

					// Check if the mode's format already exists in our list of formats...
					for( f=0; f<nCFormatCount; f++ ) 
					{
						if( aCFormat[f] == DisplayMode.Format ) 
						{
							break;
						}
					}
					if( f == nCFormatCount ) 
					{
						if( nCFormatCount >= _MAX_D3D_FORMATS_PER_ADAPTER ) 
						{
							// Too many formats. Can't add this mode...
							nModeCount--;
							continue;
						}

						// We found a new format. Skip if it can't be used as a render target...
						if( FAILED( FDX8_pD3D->CheckDeviceType( nD3DAdapterIndex, _EnumD3DDevType, DisplayMode.Format, DisplayMode.Format, !bScanningFullscreen ) ) ) 
						{
							// Format doesn't check out. Skip it...
							nModeCount--;
							continue;
						}

						// Now find the list of depth/stencil buffer formats for this color format...
						anDSFormatCount[nCFormatCount] = 0;

						for( d=0; __aDSFormat[d]!=D3DFMT_UNKNOWN; d++ ) 
						{
							if( _CheckDepthStencilFormat( nD3DAdapterIndex, _EnumD3DDevType, DisplayMode.Format, __aDSFormat[d] ) ) 
							{
								// Format supported...
								aDSFormat[nCFormatCount][ anDSFormatCount[nCFormatCount]++ ] = __aDSFormat[d];
							} 
							else if( __aDSFormat[d] == D3DFMT_D16 ) 
							{
								// D3DFMT_D16 format is not supported. Try D3DFMT_D16_LOCKABLE instead...
								
								if( _CheckDepthStencilFormat( nD3DAdapterIndex, _EnumD3DDevType, DisplayMode.Format, D3DFMT_D16_LOCKABLE ) ) 
								{
									// D3DFMT_D16_LOCKABLE format supported...
									aDSFormat[nCFormatCount][ anDSFormatCount[nCFormatCount]++ ] = D3DFMT_D16_LOCKABLE;
								}
							}
						}

						if( anDSFormatCount[nCFormatCount] == 0 ) 
						{
							// No depth/stencil formats work with this color format.
							// Skip this color format...
							nModeCount--;
							continue;
						}

						// Add format to our list of unique formats...

						aCFormat[nCFormatCount] = DisplayMode.Format;
						nCFormatCount++;
					}
				}
			}
		}

		// Now we have a unique list of color formats, each with a list of unique depth/stencil formats!

		pAdapterInfo->nVidModeCount = 0;

		for( m=0; m<nModeCount; m++ ) 
		{
			const _D3DColorFmtInfo_t *pCFmtInfo1, *pCFmtInfo2;
			const _D3DDepthFmtInfo_t *pDFmtInfo1, *pDFmtInfo2;
			_VidModeInfo_t VidModeInfo, *pVidModeInfo;

			if( pAdapterInfo->nVidModeCount >= _MAX_VIDMODES ) 
			{
				// No more space to create more VidModes...
				break;
			}

			pCFmtInfo1 = _FindColorFmtInfo( aMode[m].Format );

			VidModeInfo.VidMode.nFlags = aMode[m].RefreshRate ? FVID_MODEFLAG_WINDOWED : 0;	// Remember, we're using RefreshRate as bWindowed
			VidModeInfo.VidMode.nColorBits = pCFmtInfo1->nColorBits;
			VidModeInfo.VidMode.nPixelsAcross = aMode[m].Width;
			VidModeInfo.VidMode.nPixelsDown = aMode[m].Height;
			VidModeInfo.DisplayMode = aMode[m];

			for( f=0; f<nCFormatCount; f++ ) 
			{
				if( aCFormat[f] == aMode[m].Format ) 
				{
					break;
				}
			}
			FASSERT( f<nCFormatCount );

			for( d=0; d<anDSFormatCount[f]; d++ ) 
			{
				if( pAdapterInfo->nVidModeCount >= _MAX_VIDMODES ) 
				{
					// No more space to create more VidModes...
					break;
				}

				pDFmtInfo1 = _FindDepthFmtInfo( aDSFormat[f][d] );

				VidModeInfo.VidMode.nDepthBits = pDFmtInfo1->nDepthBits;
				VidModeInfo.VidMode.nStencilBits = pDFmtInfo1->nStencilBits;
				VidModeInfo.nDepthFormat = aDSFormat[f][d];

				// Find out if we already have an identical VidMode...
				for( i=0; i<pAdapterInfo->nVidModeCount; i++ ) 
				{
					pVidModeInfo = &pVidModeArray[i];

					if( VidModeInfo.VidMode.nFlags		  == pVidModeInfo->VidMode.nFlags &&
						VidModeInfo.VidMode.nColorBits    == pVidModeInfo->VidMode.nColorBits &&
						VidModeInfo.VidMode.nPixelsAcross == pVidModeInfo->VidMode.nPixelsAcross &&
						VidModeInfo.VidMode.nPixelsDown   == pVidModeInfo->VidMode.nPixelsDown &&
						VidModeInfo.VidMode.nDepthBits    == pVidModeInfo->VidMode.nDepthBits &&
						VidModeInfo.VidMode.nStencilBits  == pVidModeInfo->VidMode.nStencilBits ) 
					{
						// Redundant VidMode. Is the new one more preferable?

						pCFmtInfo2 = _FindColorFmtInfo( pVidModeInfo->DisplayMode.Format );
						if( pCFmtInfo1->nPref > pCFmtInfo2->nPref ) 
						{
							// New VidMode is more preferable, so overwrite old with new...
							*pVidModeInfo = VidModeInfo;
						} 
						else if( pCFmtInfo1->nPref == pCFmtInfo2->nPref ) 
						{
							// Equal preferences. Check depth/stencil preference...

							pDFmtInfo2 = _FindDepthFmtInfo( pVidModeInfo->nDepthFormat );
							if( pDFmtInfo1->nPref > pDFmtInfo2->nPref ) 
							{
								// New VidMode is more preferable, so overwrite old with new...
								*pVidModeInfo = VidModeInfo;
							}
						}

						break;
					}
				}
				if( i == pAdapterInfo->nVidModeCount ) 
				{
					// Unique VidMode. Add it...
					pVidModeArray[ pAdapterInfo->nVidModeCount++ ] = VidModeInfo;
				}
			}
		}

		if( pAdapterInfo->nVidModeCount > 0 ) 
		{
			// There is at least one video mode for this adapter...

			pAdapterInfo->pVidModeArray = (_VidModeInfo_t *)fang_Malloc( pAdapterInfo->nVidModeCount * sizeof(_VidModeInfo_t), 0 );
			if( pAdapterInfo->pVidModeArray == NULL ) 
			{
				// Not enough memory...
				continue;
			}

			fang_MemCopy( pAdapterInfo->pVidModeArray, pVidModeArray, pAdapterInfo->nVidModeCount * sizeof(_VidModeInfo_t) );
		} 
		else
		{
			// No video modes for this adapter...
			continue;
		}

		qsort( pAdapterInfo->pVidModeArray, pAdapterInfo->nVidModeCount, sizeof(_VidModeInfo_t), _SortVidModesCallback );

		// Add adapter...
		_nAdapterArrayCount++;
	}

	fang_Free( pVidModeArray );
}


//
//
//
static int _SortVidModesCallback( const void *pArg1, const void *pArg2 ) 
{
	_VidModeInfo_t *pVidMode1 = (_VidModeInfo_t *)pArg1;
	_VidModeInfo_t *pVidMode2 = (_VidModeInfo_t *)pArg2;

	if( (pVidMode1->VidMode.nFlags & FVID_MODEFLAG_WINDOWED) > (pVidMode2->VidMode.nFlags & FVID_MODEFLAG_WINDOWED) ) return -1;
	if( (pVidMode1->VidMode.nFlags & FVID_MODEFLAG_WINDOWED) < (pVidMode2->VidMode.nFlags & FVID_MODEFLAG_WINDOWED) ) return +1;

	if( pVidMode1->VidMode.nColorBits < pVidMode2->VidMode.nColorBits ) return -1;
	if( pVidMode1->VidMode.nColorBits > pVidMode2->VidMode.nColorBits ) return +1;

	if( pVidMode1->VidMode.nDepthBits < pVidMode2->VidMode.nDepthBits ) return -1;
	if( pVidMode1->VidMode.nDepthBits > pVidMode2->VidMode.nDepthBits ) return +1;

	if( pVidMode1->VidMode.nStencilBits < pVidMode2->VidMode.nStencilBits ) return -1;
	if( pVidMode1->VidMode.nStencilBits > pVidMode2->VidMode.nStencilBits ) return +1;

	if( pVidMode1->VidMode.nPixelsAcross < pVidMode2->VidMode.nPixelsAcross ) return -1;
	if( pVidMode1->VidMode.nPixelsAcross > pVidMode2->VidMode.nPixelsAcross ) return +1;

	if( pVidMode1->VidMode.nPixelsDown < pVidMode2->VidMode.nPixelsDown ) return -1;
	if( pVidMode1->VidMode.nPixelsDown > pVidMode2->VidMode.nPixelsDown ) return +1;

	return 0;
}


//
//
//
static const _D3DColorFmtInfo_t *_FindColorFmtInfo( D3DFORMAT nFormat ) 
{
	for( const _D3DColorFmtInfo_t *pColorInfo=_aD3DColorFmtInfo; pColorInfo->nFormat!=D3DFMT_UNKNOWN; pColorInfo++ ) 
	{
		if( pColorInfo->nFormat == nFormat ) 
		{
			return pColorInfo;
		}
	}

	return NULL;
}


//
//
//
static const _D3DDepthFmtInfo_t *_FindDepthFmtInfo( D3DFORMAT nFormat ) 
{
	for( const _D3DDepthFmtInfo_t *pDepthInfo=_aD3DDepthFmtInfo; pDepthInfo->nFormat!=D3DFMT_UNKNOWN; pDepthInfo++ ) 
	{
		if( pDepthInfo->nFormat == nFormat ) 
		{
			return pDepthInfo;
		}
	}

	return NULL;
}


//
//
//
static BOOL _CheckDepthStencilFormat( UINT nD3DAdapterIndex, D3DDEVTYPE DevType, D3DFORMAT nColorFormat, D3DFORMAT nDepthStencilFormat ) 
{
	// See if this depth/stencil format is supported at all by the device...
	if( FAILED( FDX8_pD3D->CheckDeviceFormat( nD3DAdapterIndex, DevType, nColorFormat, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, nDepthStencilFormat ) ) ) 
	{
		// Not supported...
		return FALSE;
	}

	// See if this depth/stencil format is compatible with our render target format...
	if( FAILED( FDX8_pD3D->CheckDepthStencilMatch( nD3DAdapterIndex, DevType, nColorFormat, nColorFormat, nDepthStencilFormat ) ) ) 
	{
		// Not supported...
		return FALSE;
	}

	// Supported...

	return TRUE;
}


//
//
//
static D3DMULTISAMPLE_TYPE _GetMultiSampleType( const _AdapterInfo_t *pAdapterInfo, const _VidModeInfo_t *pVidModeInfo, f32 *pfUnitFSAA ) 
{
	u32 i, nTableEntryCount, nTableIndex;

	static struct 
	{
		D3DMULTISAMPLE_TYPE nD3DMultiSampleType;
		BOOL8 bSupported;
		BOOL8 bTableEnd;
	} __aMultiSampleTable[] = {
#if FANG_PLATFORM_WIN
		D3DMULTISAMPLE_NONE,		FALSE,	FALSE,	// D3DMULTISAMPLE_NONE must be the first entry,
		D3DMULTISAMPLE_2_SAMPLES,	FALSE,	FALSE,	//   and these values from range from low to high...
		D3DMULTISAMPLE_3_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_4_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_5_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_6_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_7_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_8_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_9_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_10_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_11_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_12_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_13_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_14_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_15_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_16_SAMPLES,	FALSE,	FALSE,

		D3DMULTISAMPLE_NONE,		FALSE,	TRUE
#else
		D3DMULTISAMPLE_NONE,		FALSE,	FALSE,	// D3DMULTISAMPLE_NONE must be the first entry,
		D3DMULTISAMPLE_2_SAMPLES,	FALSE,	FALSE,	//   and these values from range from low to high...
		D3DMULTISAMPLE_4_SAMPLES,	FALSE,	FALSE,
		D3DMULTISAMPLE_9_SAMPLES,	FALSE,	FALSE,

		D3DMULTISAMPLE_NONE,		FALSE,	TRUE
#endif
	};

	// Count the entries in the table
	nTableEntryCount = 0;
	for( i=0; !__aMultiSampleTable[i].bTableEnd; i++ ) nTableEntryCount++;
	FASSERT( nTableEntryCount );

	__aMultiSampleTable[0].bSupported = TRUE;

	for( i=1; i<nTableEntryCount; i++ ) 
	{
		__aMultiSampleTable[i].bSupported = TRUE;

		if( FDX8_pD3D->CheckDeviceMultiSampleType(
				pAdapterInfo->nD3DAdapterIndex,
				_D3DDevType,
				pVidModeInfo->DisplayMode.Format,
				!!(pVidModeInfo->VidMode.nFlags & FVID_MODEFLAG_WINDOWED),
				__aMultiSampleTable[i].nD3DMultiSampleType
			) != D3D_OK ) 
		{
			// Multisample type is not supported in color buffer...
			__aMultiSampleTable[i].bSupported = FALSE;
			continue;
		}

		if( FDX8_pD3D->CheckDeviceMultiSampleType(
				pAdapterInfo->nD3DAdapterIndex,
				_D3DDevType,
				pVidModeInfo->nDepthFormat,
				!!(pVidModeInfo->VidMode.nFlags & FVID_MODEFLAG_WINDOWED),
				__aMultiSampleTable[i].nD3DMultiSampleType
			) != D3D_OK ) 
		{
			// Multisample type is supported in depth/stencil buffer...
			__aMultiSampleTable[i].bSupported = FALSE;
		}
	}

	//R139: [Video] MSAA asks for a sample count explicitly (0=off). Take the
	//highest table entry at or below it that the adapter reports, never above:
	//requesting 4x must not silently become 8x. The old fUnitFSAA fraction is
	//still written back for the log, but it is no longer the input.
	if( FDX8Vid_nRequestedMSAA == 0 )
	{
		*pfUnitFSAA = 0.0f;
		return D3DMULTISAMPLE_NONE;
	}

	nTableIndex = 0;
	for( i=1; i<nTableEntryCount; i++ )
	{
		if( (u32)__aMultiSampleTable[i].nD3DMultiSampleType > FDX8Vid_nRequestedMSAA )
		{
			break;
		}
		nTableIndex = i;
	}

	for( ; nTableIndex>0 && !__aMultiSampleTable[nTableIndex].bSupported; nTableIndex-- );

	*pfUnitFSAA = (float)nTableIndex / (float)(nTableEntryCount-1);

	return __aMultiSampleTable[nTableIndex].nD3DMultiSampleType;
}


//
//
//
static DWORD _ComputePresentationInterval( u32 *pnSwapInterval, const D3DCAPS8 *pCaps ) 
{
	FASSERT( *pnSwapInterval>=0 && *pnSwapInterval<=2 );

#if _OVERRIDE_SWAP_INTERVAL
//	return D3DPRESENT_INTERVAL_TWO;
//	return D3DPRESENT_INTERVAL_ONE;
	return D3DPRESENT_INTERVAL_ONE_OR_IMMEDIATE;
//	return D3DPRESENT_INTERVAL_IMMEDIATE;
#endif

	switch( *pnSwapInterval ) 
	{
	case 0:
		// Immedate...
		if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_IMMEDIATE ) 
		{
			*pnSwapInterval = 0;
			return D3DPRESENT_INTERVAL_IMMEDIATE;
		}

	case 1:
		// Next vblank...
		#if FANG_PLATFORM_XB
			if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_ONE_OR_IMMEDIATE  ) 
			{
				*pnSwapInterval = 1;
				return D3DPRESENT_INTERVAL_ONE_OR_IMMEDIATE;
			}
		#endif

		if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_ONE ) 
		{
			*pnSwapInterval = 1;
			return D3DPRESENT_INTERVAL_ONE;
		}
		if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_IMMEDIATE ) 
		{
			*pnSwapInterval = 0;
			return D3DPRESENT_INTERVAL_IMMEDIATE;
		}

	case 2:
		// Next vblank...
		if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_TWO ) 
		{
			*pnSwapInterval = 2;
			return D3DPRESENT_INTERVAL_TWO;
		}
		if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_IMMEDIATE ) 
		{
			*pnSwapInterval = 0;
			return D3DPRESENT_INTERVAL_IMMEDIATE;
		}
		if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_THREE ) 
		{
			*pnSwapInterval = 3;
			return D3DPRESENT_INTERVAL_THREE;
		}
		if( pCaps->PresentationIntervals & D3DPRESENT_INTERVAL_FOUR ) 
		{
			*pnSwapInterval = 4;
			return D3DPRESENT_INTERVAL_FOUR;
		}
	}

	// Uhhhhhhhhhhhh.... not quite sure what to do here.
	// Guess I'll just return DEFAULT, even though it's not really
	// a valid flag. We'll just let CreateDevice handle the
	// failure...

	return D3DPRESENT_INTERVAL_DEFAULT;
}

// Returns TRUE if successful, or FALSE if a catastrophic error
// occurred. If a catastrophic error is reported, the game has
// no choice but to shut down without any further graphics
// processing.
#if FANG_PLATFORM_WIN

// A display that wakes up, or whose cable goes back in, is there again
// within about 5 seconds. After twice that time the player must learn why
// the window is black. (Ported from the fork's fix/102-lost-device.)
#define _LOST_DISPLAY_MSECS		10000

// The device is lost when its display goes away. Waits for the display with
// the sound stopped, then resets the device. The textures and meshes live in
// this device, so the game cannot move to another display without a new load.
static void _RestoreLostDevice( void )
{
	const FAudio_PauseLevel_e nStreamPauseLevel = CFAudioStream::SetGlobalPauseLevel( FAUDIO_PAUSE_LEVEL_5 );
	const FAudio_PauseLevel_e nEmitterPauseLevel = CFAudioEmitter::SetGlobalPauseLevel( FAUDIO_PAUSE_LEVEL_5 );
	const BOOL bMoviePlays = ( fmovie2_GetStatus() == FMOVIE2_STATUS_PLAYING );
	DWORD nWaitStart = GetTickCount();

	DEVPRINTF( "fvid: the device is lost, waiting for the display.\n" );

	if( bMoviePlays )
	{
		fmovie2_Pause( TRUE );
	}

	// Notify modules that we're about to reset the device...
	_CallWindowCallbackFunctions( FDX8VID_EVENT_PRE_RESET );

	// Destroy our depth/stencil and back buffers...
	FDX8_SAFE_RELEASE( FDX8_pSurfDepthStencil );
	FDX8_SAFE_RELEASE( FDX8_pSurfBack );

	// After a Reset() that fails, d3d8.dll can crash in any call but
	// TestCooperativeLevel(), Reset() and Release(). _WndProc() calls the
	// device only while _bReady is set.
	_bReady = FALSE;
	fdx8vid_bResetting = TRUE;

	while( FDX8_pDev->TestCooperativeLevel() == D3DERR_DEVICELOST || FAILED( FDX8_pDev->Reset( &_PresentationParms ) ) )
	{
		faudio_Work();

#if defined(__APPLE__) || defined(MA_LINUX)
		// The SDL window events of the compat layer are pumped from here.
		ma_user32_PumpEvents();
#else
		MSG Msg;
		while( PeekMessage( &Msg, _hWnd, 0, 0, PM_REMOVE ) )
		{
			DispatchMessage( &Msg );
		}
#endif

		if( !_bUserClickedClose && GetTickCount() - nWaitStart > _LOST_DISPLAY_MSECS )
		{
			DEVPRINTF( "fvid: the display did not come back, asking the player.\n" );
			if( MessageBoxA( NULL, "The display of the game is gone, so the game cannot draw.\n\n"
								   "Turn the display on or connect it again, then select Retry.\n"
								   "Cancel ends the game. Progress after the last save is lost.",
								   "Metal Arms", MB_RETRYCANCEL | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST ) != IDRETRY )
			{
				_bUserClickedClose = TRUE;
			}
			nWaitStart = GetTickCount();
		}

		if( _bUserClickedClose )
		{
			// The normal exit unloads the level with calls to the device, so
			// the process ends here. No save is open, because the game thread
			// writes saves and it is in this function.
			DEVPRINTF( "fvid: exit without a display.\n" );
			SystemParametersInfo( SPI_SETSCREENSAVEACTIVE, TRUE, 0, 0 );
			_exit( 1 );
		}

		Sleep( 50 );
	}

	fdx8vid_bResetting = FALSE;
	_bReady = TRUE;

	// Recreate our depth/stencil and back buffers...
	FDX8_pDev->GetBackBuffer( 0, D3DBACKBUFFER_TYPE_MONO, &FDX8_pSurfBack );
	FDX8_pDev->GetDepthStencilSurface( &FDX8_pSurfDepthStencil );

	if( _hCursor ) 
	{
		fdx8vid_SetCursor( _hCursor );
	}

	// Notify modules that we're done resetting...
	fdx8_InitD3DState();
	_CallWindowCallbackFunctions( FDX8VID_EVENT_POST_RESET );

	if( bMoviePlays )
	{
		fmovie2_Pause( FALSE );
	}
	CFAudioStream::SetGlobalPauseLevel( nStreamPauseLevel );
	CFAudioEmitter::SetGlobalPauseLevel( nEmitterPauseLevel );

	DEVPRINTF( "fvid: the device draws again.\n" );
}

#endif


//
//
//
static void _SwapBuffers( void ) 
{
#if defined(__APPLE__) || defined(MA_LINUX)
	_CaptureFrame();
#endif
	FDX8_nFrameDrawCalls = 0;
	FDX8_nFrameTriangles = 0;

#if FANG_PLATFORM_WIN
	if( FDX8_pDev->Present( NULL, NULL, NULL, NULL ) == D3DERR_DEVICELOST )
	{
		_RestoreLostDevice();
	}
#else
/*
	while ( TRUE )
	{
		if ( _bBufferVSyncHit[_nXBPresentCalls & 0x01] )
		{
			_bBufferVSyncHit[_nXBPresentCalls & 0x01] = FALSE;
			break;
		}
	}
	_nXBPresentCalls++;
*/
	FDX8_pDev->Present( NULL, NULL, NULL, NULL );
#endif

	FVid_nSwapCounter++;
}


#if defined(__APPLE__) || defined(MA_LINUX)
// Writes the back buffer to a picture file for tools/check_macos.sh, which cannot take a
// screenshot on an unattended Mac. MA_CAPTURE_DIR names the folder and MA_CAPTURE_EVERY the
// number of frames between two pictures. The log line follows the closed file, so that the
// check never opens a picture that is still being written. Only the newest pictures stay on
// the disk, because a run through the menus into a level writes several hundred of them.
#define _CAPTURE_FILES_KEPT		16

static void _CaptureFrame( void ) 
{
	static BOOL _bSetupDone = FALSE;
	static char _szDir[768];
	static u32 _nEvery = 0;
	static u32 _anKeptFrames[_CAPTURE_FILES_KEPT];
	static u32 _nCaptureCount = 0;
	static BOOL _bFailureLogged = FALSE;
	BOOL bWritten = FALSE;
	char szName[64], szPath[1024], szTempPath[1024];
	D3DSURFACE_DESC Desc;
	D3DLOCKED_RECT Lock;
	IDirect3DSurface8 *pBackBuffer;
	FILE *pFile;
	u8 *pRow, aHeader[54];
	u32 nRowBytes, nFileBytes, nX, nFrame, nSlot;
	s32 nY;

	if( !_bSetupDone ) {
		const char *pszDir = getenv( "MA_CAPTURE_DIR" );
		const char *pszEvery = getenv( "MA_CAPTURE_EVERY" );

		_bSetupDone = TRUE;
		if( pszDir && pszDir[0] && strlen( pszDir ) < sizeof( _szDir ) ) {
			strcpy( _szDir, pszDir );
			_nEvery = ( pszEvery && atoi( pszEvery ) > 0 ) ? (u32)atoi( pszEvery ) : 60;
		}
	}
	nFrame = FVid_nSwapCounter + 1;
	if( _nEvery == 0 || ( nFrame % _nEvery ) != 0 ) {
		return;
	}

	if( FAILED( FDX8_pDev->GetBackBuffer( 0, D3DBACKBUFFER_TYPE_MONO, &pBackBuffer ) ) || pBackBuffer == NULL ) {
		return;
	}
	Desc.Format = D3DFMT_UNKNOWN;
	if( FAILED( pBackBuffer->GetDesc( &Desc ) ) || ( Desc.Format != D3DFMT_A8R8G8B8 && Desc.Format != D3DFMT_X8R8G8B8 ) ||
		FAILED( pBackBuffer->LockRect( &Lock, NULL, D3DLOCK_READONLY ) ) ) {
		pBackBuffer->Release();
		if( !_bFailureLogged ) {
			_bFailureLogged = TRUE;
			DEVPRINTF( "[ma] capture: the back buffer cannot be read (format %d), no frame is written\n", (int)Desc.Format );
		}
		return;
	}

	snprintf( szName, sizeof( szName ), "frame-%07u.bmp", nFrame );
	snprintf( szPath, sizeof( szPath ), "%s/%s", _szDir, szName );
	snprintf( szTempPath, sizeof( szTempPath ), "%s/%s.tmp", _szDir, szName );

	pFile = fopen( szTempPath, "wb" );
	pRow = pFile ? (u8 *)malloc( Desc.Width * 3 + 4 ) : NULL;
	if( pRow ) {
		nRowBytes = ( Desc.Width * 3 + 3 ) & ~3u;
		nFileBytes = sizeof( aHeader ) + nRowBytes * Desc.Height;

		memset( aHeader, 0, sizeof( aHeader ) );
		aHeader[0] = 'B';
		aHeader[1] = 'M';
		memcpy( &aHeader[2], &nFileBytes, 4 );
		aHeader[10] = sizeof( aHeader );
		aHeader[14] = 40;
		memcpy( &aHeader[18], &Desc.Width, 4 );
		memcpy( &aHeader[22], &Desc.Height, 4 );
		aHeader[26] = 1;
		aHeader[28] = 24;
		bWritten = ( fwrite( aHeader, 1, sizeof( aHeader ), pFile ) == sizeof( aHeader ) );

		// A picture file of this type holds the bottom row first.
		memset( pRow, 0, Desc.Width * 3 + 4 );
		for( nY=(s32)Desc.Height - 1; nY>=0; --nY ) {
			const u8 *pSrc = (const u8 *)Lock.pBits + nY * Lock.Pitch;

			for( nX=0; nX<Desc.Width; ++nX ) {
				pRow[nX*3 + 0] = pSrc[nX*4 + 0];
				pRow[nX*3 + 1] = pSrc[nX*4 + 1];
				pRow[nX*3 + 2] = pSrc[nX*4 + 2];
			}
			if( fwrite( pRow, 1, nRowBytes, pFile ) != nRowBytes ) {
				bWritten = FALSE;
			}
		}
		free( pRow );
	}
	pBackBuffer->UnlockRect();
	pBackBuffer->Release();

	if( pFile == NULL ) {
		return;
	}
	if( fclose( pFile ) != 0 || !bWritten || rename( szTempPath, szPath ) != 0 ) {
		remove( szTempPath );
		return;
	}

	nSlot = _nCaptureCount % _CAPTURE_FILES_KEPT;
	if( _nCaptureCount >= _CAPTURE_FILES_KEPT ) {
		snprintf( szTempPath, sizeof( szTempPath ), "%s/frame-%07u.bmp", _szDir, _anKeptFrames[nSlot] );
		remove( szTempPath );
	}
	_anKeptFrames[nSlot] = nFrame;
	_nCaptureCount++;

	DEVPRINTF( "[ma] capture frame=%u draws=%u tris=%u file=%s\n", nFrame, FDX8_nFrameDrawCalls, FDX8_nFrameTriangles, szName );
}
#endif


#if FANG_PLATFORM_XB
//
//
//
void _XboxSwapCallback( D3DSWAPDATA *pData )
{
	_bBufferSwapReady[(pData->Swap & 0x01)] = TRUE;
	_nXBSwapCallbackHit++;
}


//
//
//
void _XboxVBlankCallback( D3DVBLANKDATA *pData )
{
	_bBufferVSyncHit[(pData->Swap & 0x01)] = TRUE;
}
#endif // FANG_PLATFORM_XB


//
//
//
static BOOL _CreateWindow( void ) 
{
	DWORD nClearFlags;

	DEVPRINTF( "fvid: _CreateWindow() entered, mode %ux%u %u-bit flags 0x%02X%s\n",
		(unsigned)FVid_Mode.nPixelsAcross, (unsigned)FVid_Mode.nPixelsDown,
		(unsigned)FVid_Mode.nColorBits, (unsigned)FVid_Mode.nFlags,
		( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) ? " (windowed)" : " (fullscreen)" );

//	D3DPERF_SetShowFrameRateInterval( 5000 );
//	D3DPERF_GetStatistics()->m_dwDumpFPSInfoMask |= D3DPERF_DUMP_FPS_PERFPROFILE;

	_bMinimized = FALSE;
	_bUserClickedClose = FALSE;
	_bReady = FALSE;
	_bHaveFocus = FALSE;
	_bLeftMouseButton = FALSE;
	_bRightMouseButton = FALSE;
	_hCursor = 0;
	_hWnd = 0;

	if( FAILED( FDX8_pD3D->GetAdapterIdentifier( _CurAdapterInfo.nD3DAdapterIndex, 0, &_AdapterID ) ) ) 
	{
		// Could not get adapter ID. Skip this adapter...
		return FALSE;
	}

#if FANG_PLATFORM_WIN
	if( FDX8_pD3D->GetAdapterDisplayMode( _CurAdapterInfo.nD3DAdapterIndex, &_OrigDisplayMode ) != D3D_OK ) 
	{
		// Trouble obtaining the current display mode. Skip this adapter...
		return FALSE;
	}
#endif

	if( FAILED( FDX8_pD3D->GetDeviceCaps( _CurAdapterInfo.nD3DAdapterIndex, _D3DDevType, &_DeviceCaps ) ) ) 
	{
		// Could not retrieve device caps. Skip this adapter...
		return FALSE;
	}

#if FANG_PLATFORM_WIN
	DWORD nWindowStyle;
	RECT Rect;

	// On Windows a picture with the desktop size fills the screen in a window with no frame. A smaller picture
	// gets a window with a title bar in the centre of the work area, so that the user can move it. The port
	// never changes the display mode. On macOS the SDL3 window has no frame, so the mode flag decides as before.
	// _WndProc reads the same value, so that only a window with no frame refuses to be moved.
	// A fullscreen request is ALWAYS a window with no frame that covers the display (see the flag restoration
	// in fvid_CreateWindow); a windowed picture at least the size of the desktop is borderless as well.
	_bBorderlessWindow = !( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED );
#if !defined(__APPLE__) && !defined(MA_LINUX)
	MONITORINFO Monitor;
	Monitor.cbSize = sizeof( Monitor );
	if( !GetMonitorInfo( FDX8_pD3D->GetAdapterMonitor( _CurAdapterInfo.nD3DAdapterIndex ), &Monitor ) )
	{
		DEVPRINTF( "fvid: adapter %u has no monitor.\n", (unsigned)_CurAdapterInfo.nD3DAdapterIndex );
		return FALSE;
	}
	const RECT &Screen = Monitor.rcMonitor;
	const RECT &WorkArea = Monitor.rcWork;
	_bBorderlessWindow = _bBorderlessWindow ||
		( FVid_Mode.nPixelsAcross >= Screen.right - Screen.left &&
		  FVid_Mode.nPixelsDown >= Screen.bottom - Screen.top );
#else
	const RECT Screen = { 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) };
#endif
	const BOOL bBorderless = _bBorderlessWindow;

	_hWnd = FVid_Win.hWnd;

	if( _hWnd == NULL ) 
	{
		// We must create the rendering window...

		_bWeCreatedTheWindow = TRUE;

		_RegisterWindowsClass();

		// A window with a title bar (a windowed mode smaller than the
		// desktop) is movable: dragging the border and the maximize button.
		// The backbuffer keeps the configured render size and D3D8's
		// windowed Present stretches it to the client area, so this does not
		// change game resolution.
		if( !bBorderless ) 
		{
			nWindowStyle = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
		} 
		else 
		{
			nWindowStyle = WS_POPUP | WS_VISIBLE;
		}

		SetRect( &Rect, 0, 0, FVid_Mode.nPixelsAcross, FVid_Mode.nPixelsDown );
		AdjustWindowRect( &Rect, nWindowStyle, FALSE );

		int nWindowX = CW_USEDEFAULT;
		int nWindowY = CW_USEDEFAULT;
#if !defined(__APPLE__) && !defined(MA_LINUX)
		nWindowX = WorkArea.left;
		nWindowY = WorkArea.top;
#endif

#ifdef _UNICODE
		static TCHAR wszTitle[MAX_PATH];
		MultiByteToWideChar( CP_THREAD_ACP, MB_PRECOMPOSED, FVid_Win.szWindowTitle, strlen( FVid_Win.szWindowTitle ), wszTitle, sizeof( wszTitle ) );
		_hWnd = CreateWindow( _WINDOW_CLASS_NAME, wszTitle, nWindowStyle, nWindowX, nWindowY,
							  (Rect.right-Rect.left), (Rect.bottom-Rect.top), 0L, NULL, FVid_Win.hInstance, 0L );
#else
		_hWnd = CreateWindow( _WINDOW_CLASS_NAME, FVid_Win.szWindowTitle, nWindowStyle, nWindowX, nWindowY,
							  (Rect.right-Rect.left), (Rect.bottom-Rect.top), 0L, NULL, FVid_Win.hInstance, 0L );
#endif

#if !defined(__APPLE__) && !defined(MA_LINUX)
		if( !bBorderless )
		{
			// AdjustWindowRect counts in the title bar of the main display. Another display can have another
			// scaling, so the frame is measured on the window itself.
			RECT Client;
			GetWindowRect( _hWnd, &Rect );
			GetClientRect( _hWnd, &Client );
			const int nWindowWidth = ( Rect.right - Rect.left ) - Client.right + FVid_Mode.nPixelsAcross;
			const int nWindowHeight = ( Rect.bottom - Rect.top ) - Client.bottom + FVid_Mode.nPixelsDown;
			nWindowX += FMATH_MAX( 0, ( ( WorkArea.right - WorkArea.left ) - nWindowWidth ) / 2 );
			nWindowY += FMATH_MAX( 0, ( ( WorkArea.bottom - WorkArea.top ) - nWindowHeight ) / 2 );
			SetWindowPos( _hWnd, NULL, nWindowX, nWindowY, nWindowWidth, nWindowHeight, SWP_NOZORDER );
			DEVPRINTF( "fvid: window with a title bar at %d,%d sized %dx%d (picture %ux%u, work area %dx%d).\n",
				nWindowX, nWindowY, nWindowWidth, nWindowHeight,
				(unsigned)FVid_Mode.nPixelsAcross, (unsigned)FVid_Mode.nPixelsDown,
				(int)( WorkArea.right - WorkArea.left ), (int)( WorkArea.bottom - WorkArea.top ) );
		}
#endif
	} 
	else 
	{
		// The caller is providing the rendering window for us...

		_bWeCreatedTheWindow = FALSE;

		if( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) 
		{
			nWindowStyle = GetWindowLong( _hWnd, GWL_STYLE );
			SetRect( &Rect, 0, 0, FVid_Mode.nPixelsAcross, FVid_Mode.nPixelsDown );
			AdjustWindowRect( &Rect, nWindowStyle, FALSE );

			SetWindowPos(
				_hWnd,
				HWND_NOTOPMOST,
				0,
				0,
				(Rect.right - Rect.left),
				(Rect.bottom - Rect.top),
				SWP_SHOWWINDOW
			);
		}
	}

	// The window with no frame covers the display of the adapter. The device presents windowed (Windowed=TRUE
	// below), so this window is the screen.
	if( bBorderless )
	{
		SetWindowPos( _hWnd, HWND_TOP, Screen.left, Screen.top,
			Screen.right - Screen.left, Screen.bottom - Screen.top, SWP_SHOWWINDOW );
		DEVPRINTF( "fvid: window with no frame pinned to %d,%d sized %dx%d (backbuffer %ux%u, windowed present).\n",
			(int)Screen.left, (int)Screen.top, (int)( Screen.right - Screen.left ), (int)( Screen.bottom - Screen.top ),
			(unsigned)FVid_Mode.nPixelsAcross, (unsigned)FVid_Mode.nPixelsDown );
	}

	// Removed by Justin - 1/15/02 - I can't find any reason why this should be called.
//	_SetClientSize( FVid_Mode.nPixelsAcross, FVid_Mode.nPixelsDown );
	_nWindowStyle = GetWindowLong( _hWnd, GWL_STYLE );
	GetWindowRect( _hWnd, &_WindowRect );
	GetClientRect( _hWnd, &_ClientRect );

	// Mouse look: Raw Input so deltas keep working at the screen edges and in
	// fullscreen (no cursor clamping, immune to GetCursorPos surprises). No
	// RIDEV_INPUTSINK: WM_INPUT only arrives while we own the focus, matching
	// the keyboard-synth focus gate. If registration fails (or Wine never
	// delivers WM_INPUT) _WndProc falls back to GetCursorPos + SetCursorPos.
	{
		RAWINPUTDEVICE oRID;
		oRID.usUsagePage = 1;	// generic desktop controls
		oRID.usUsage     = 2;	// mouse
		oRID.dwFlags     = 0;
		oRID.hwndTarget  = _hWnd;
		_bRawMouseRegistered = RegisterRawInputDevices( &oRID, 1, sizeof( oRID ) ) ? TRUE : FALSE;
		_bRawMouseSeen       = FALSE;
		_bMouseRecenterMode  = !_bRawMouseRegistered;
		_uMouseMoveWithoutRaw = 0;
		_uRawWarpSkip        = 0;
		_bMouseLastPosValid  = FALSE;
		InterlockedExchange( &_nMouseLookDX, 0 );
		InterlockedExchange( &_nMouseLookDY, 0 );
		InterlockedExchange( &_nWheelNotches, 0 );
		if( !_bRawMouseRegistered ) {
			DEVPRINTF( "fvid: RegisterRawInputDevices failed (%lu); using GetCursorPos fallback mouse deltas.\n", GetLastError() );
		}
	}
#endif

	FDX8Vid_nBackBufferMultisampleType = _GetMultiSampleType( &_CurAdapterInfo, &_CurVidModeInfo, &FVid_Win.fUnitFSAA );

	if ( fsysinfo_GetCapabilities() & FSYSINFO_VIDEO_PAL_60HZ )
	{
		// This will handle PAL-60
		_nRefreshRate = 60;
	}
	else
	{
		_nRefreshRate = D3DPRESENT_RATE_DEFAULT;
	}

	if( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) 
	{
		_nPresentationInterval = 0;
	} 
	else 
	{
		_nPresentationInterval = _ComputePresentationInterval( &FVid_Win.nSwapInterval, &_DeviceCaps );
	}

#if FANG_PLATFORM_WIN
	if( _DeviceCaps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT ) 
	{
		//_nBehaviorFlags = D3DCREATE_MIXED_VERTEXPROCESSING;
		_nBehaviorFlags = D3DCREATE_HARDWARE_VERTEXPROCESSING;
	} 
	else 
	{
		_nBehaviorFlags = D3DCREATE_SOFTWARE_VERTEXPROCESSING;
	}
#else
	_nBehaviorFlags = D3DCREATE_HARDWARE_VERTEXPROCESSING;
#endif

	FANG_ZEROSTRUCT( _PresentationParms );

	if( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) 
	{
		_PresentationParms.BackBufferWidth = _ClientRect.right - _ClientRect.left;
		_PresentationParms.BackBufferHeight = _ClientRect.bottom - _ClientRect.top;
		//R66b: a minimised or failed-to-size window leaves an empty client rect,
		//and a 0-sized backbuffer makes CreateDevice fail with no other clue. This
		//has to sit INSIDE the windowed branch: placed between this block and its
		//'else' it stole the else, so the fullscreen sizing never ran and the
		//message below printed for fullscreen runs (ride 20's log).
		if( _PresentationParms.BackBufferWidth == 0 || _PresentationParms.BackBufferHeight == 0 )
		{
			DEVPRINTF( "fvid: windowed client rect is %dx%d; using the requested %ux%u backbuffer instead.\n",
				(int)( _ClientRect.right - _ClientRect.left ), (int)( _ClientRect.bottom - _ClientRect.top ),
				(unsigned)FVid_Mode.nPixelsAcross, (unsigned)FVid_Mode.nPixelsDown );
			_PresentationParms.BackBufferWidth = FVid_Mode.nPixelsAcross;
			_PresentationParms.BackBufferHeight = FVid_Mode.nPixelsDown;
		}
	} 
	else 
	{
		_PresentationParms.BackBufferWidth = FVid_Mode.nPixelsAcross;
		_PresentationParms.BackBufferHeight = FVid_Mode.nPixelsDown;
	}

	_PresentationParms.BackBufferFormat = _CurVidModeInfo.DisplayMode.Format;
	//R133: fog needs destination alpha. The Xbox back buffer was A8R8G8B8 and
	//fsh_RenderFogPass() blends by DESTALPHA; with an X8R8G8B8 PC back buffer
	//DESTALPHA reads 1 and the whole scene turns the fog colour. Ask for
	//A8R8G8B8 only when the device accepts it with this depth format and
	//multisample setting; FDX8Vid_bDestAlpha records what we actually got.
	if( _PresentationParms.BackBufferFormat == D3DFMT_X8R8G8B8 &&
		SUCCEEDED( FDX8_pD3D->CheckDeviceType( _CurAdapterInfo.nD3DAdapterIndex, _D3DDevType,
			_CurVidModeInfo.DisplayMode.Format, D3DFMT_A8R8G8B8, TRUE ) ) &&
		SUCCEEDED( FDX8_pD3D->CheckDepthStencilMatch( _CurAdapterInfo.nD3DAdapterIndex, _D3DDevType,
			_CurVidModeInfo.DisplayMode.Format, D3DFMT_A8R8G8B8, _CurVidModeInfo.nDepthFormat ) ) &&
		( FDX8Vid_nBackBufferMultisampleType == D3DMULTISAMPLE_NONE ||
		  SUCCEEDED( FDX8_pD3D->CheckDeviceMultiSampleType( _CurAdapterInfo.nD3DAdapterIndex, _D3DDevType,
			D3DFMT_A8R8G8B8, TRUE, FDX8Vid_nBackBufferMultisampleType ) ) ) )
	{
		_PresentationParms.BackBufferFormat = D3DFMT_A8R8G8B8;
		DEVPRINTF( "fvid: back buffer A8R8G8B8 (destination alpha available for fog).\n" );
	}
	else if( _PresentationParms.BackBufferFormat == D3DFMT_A8R8G8B8 )
	{
		DEVPRINTF( "fvid: back buffer already A8R8G8B8.\n" );
	}
	else
	{
		DEVPRINTF( "fvid: back buffer X8R8G8B8 (no destination alpha; fog stays off).\n" );
	}
	_PresentationParms.BackBufferCount = 1;
	_PresentationParms.MultiSampleType = FDX8Vid_nBackBufferMultisampleType;
	_PresentationParms.SwapEffect = D3DSWAPEFFECT_DISCARD;
	_PresentationParms.hDeviceWindow = _hWnd;
	// Present windowed even for "fullscreen": there is no display mode
	// switch in this port, so an exclusive swapchain can only ever paint an
	// 800x600 block somewhere on a native-resolution desktop. Windowed
	// Present stretches the backbuffer across the desktop-sized window
	// created above, which is what fullscreen should look like. FVid_Mode
	// keeps its fullscreen flag, so cursor, shortcut and menu handling
	// below are unchanged.
	_PresentationParms.Windowed = TRUE;
	_PresentationParms.EnableAutoDepthStencil = TRUE;
	_PresentationParms.AutoDepthStencilFormat = _CurVidModeInfo.nDepthFormat;
#if FANG_PLATFORM_WIN
	//R139: D3D8 rejects a multisampled back buffer that is also lockable, so
	//this is a choice. The Bink blit needs the lock, MSAA needs it gone;
	//_BltWinFrame() uses an off-screen texture when the lock is absent.
	_PresentationParms.Flags = ( FDX8Vid_nBackBufferMultisampleType == D3DMULTISAMPLE_NONE )
		? D3DPRESENTFLAG_LOCKABLE_BACKBUFFER : 0;
#else
	_PresentationParms.Flags = 0;
#endif
	_PresentationParms.FullScreen_RefreshRateInHz = _nRefreshRate;
	_PresentationParms.FullScreen_PresentationInterval = _nPresentationInterval;
	//R67: D3D8 requires both of those to be 0 in a windowed present, and this
	//port always presents windowed (see the Windowed = TRUE comment above).
	//Wine ignores the pair; a real driver does not, and on native Windows every
	//CreateDevice attempt failed with D3DERR_INVALIDCALL (0x8876086C) until
	//they were zeroed (ride 20's log).
	if( _PresentationParms.Windowed )
	{
		_PresentationParms.FullScreen_RefreshRateInHz = 0;
		_PresentationParms.FullScreen_PresentationInterval = 0;
	}

#if FANG_PLATFORM_XB
	FDX8_pD3D->SetPushBufferSize( (DWORD)(1.5f * 1024.f * 1024.f), 64 * 1024 );
#endif

	//R66: this CreateDevice failure used to be silent -- the caller only prints
	//"Could not use the current video mode", so a native Windows box that cannot
	//create the device produced no HRESULT and no parameters to act on. Log every
	//attempt and retry with progressively safer parameters, each a known D3D8
	//restriction rather than a guess: multisampling off (FSAA combined with a
	//lockable backbuffer, or at an odd size, is a common INVALIDCALL), then the
	//lockable-backbuffer flag off, then software vertex processing, then the
	//desktop backbuffer format.
	{
		D3DPRESENT_PARAMETERS aTEMPAttempt[5];
		const char *apTEMPTry[5];
		u32 nTEMPAttempts = 0, nTEMPTry;
		HRESULT hTEMPCreate = E_FAIL;

		aTEMPAttempt[nTEMPAttempts] = _PresentationParms;
		apTEMPTry[nTEMPAttempts++] = "as requested";
		aTEMPAttempt[nTEMPAttempts] = _PresentationParms;
		aTEMPAttempt[nTEMPAttempts].MultiSampleType = D3DMULTISAMPLE_NONE;
#if FANG_PLATFORM_WIN
		//R139: if MSAA was the only reason the lock was dropped, restore it so
		//a failed MSAA request still leaves the normal movie path intact.
		aTEMPAttempt[nTEMPAttempts].Flags |= D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
#endif
		apTEMPTry[nTEMPAttempts++] = "multisample off";
		aTEMPAttempt[nTEMPAttempts] = aTEMPAttempt[nTEMPAttempts-1];
		aTEMPAttempt[nTEMPAttempts].Flags = 0;
		apTEMPTry[nTEMPAttempts++] = "multisample off, no lockable backbuffer";
		aTEMPAttempt[nTEMPAttempts] = aTEMPAttempt[nTEMPAttempts-1];
		apTEMPTry[nTEMPAttempts++] = "... + software vertex processing";
		aTEMPAttempt[nTEMPAttempts] = aTEMPAttempt[nTEMPAttempts-1];
		aTEMPAttempt[nTEMPAttempts].BackBufferFormat = _OrigDisplayMode.Format;
		apTEMPTry[nTEMPAttempts++] = "... + desktop backbuffer format";

		for( nTEMPTry = 0; nTEMPTry < nTEMPAttempts; nTEMPTry++ )
		{
			DWORD nTEMPBehavior = ( nTEMPTry >= 3 ) ? D3DCREATE_SOFTWARE_VERTEXPROCESSING : _nBehaviorFlags;
			DEVPRINTF( "fvid: CreateDevice try %u/%u [%s] adapter %u type %u %ux%u fmt %u depth %u ms %u flags 0x%02X beh 0x%08X hz %u int 0x%08X\n",
				(unsigned)( nTEMPTry + 1 ), (unsigned)nTEMPAttempts, apTEMPTry[nTEMPTry],
				(unsigned)_CurAdapterInfo.nD3DAdapterIndex, (unsigned)_D3DDevType,
				(unsigned)aTEMPAttempt[nTEMPTry].BackBufferWidth, (unsigned)aTEMPAttempt[nTEMPTry].BackBufferHeight,
				(unsigned)aTEMPAttempt[nTEMPTry].BackBufferFormat, (unsigned)aTEMPAttempt[nTEMPTry].AutoDepthStencilFormat,
				(unsigned)aTEMPAttempt[nTEMPTry].MultiSampleType, (unsigned)aTEMPAttempt[nTEMPTry].Flags,
				(unsigned)nTEMPBehavior,
				(unsigned)aTEMPAttempt[nTEMPTry].FullScreen_RefreshRateInHz,
				(unsigned)aTEMPAttempt[nTEMPTry].FullScreen_PresentationInterval );
			hTEMPCreate = FDX8_pD3D->CreateDevice( _CurAdapterInfo.nD3DAdapterIndex, _D3DDevType, _hWnd, nTEMPBehavior, &aTEMPAttempt[nTEMPTry], &FDX8_pDev );
			if( SUCCEEDED( hTEMPCreate ) )
			{
				if( nTEMPTry > 0 )
				{
					DEVPRINTF( "fvid: CreateDevice succeeded on try %u/%u [%s].\n",
						(unsigned)( nTEMPTry + 1 ), (unsigned)nTEMPAttempts, apTEMPTry[nTEMPTry] );
				}
				_PresentationParms = aTEMPAttempt[nTEMPTry];
				_nBehaviorFlags = nTEMPBehavior;
				break;
			}
			DEVPRINTF( "fvid: CreateDevice try %u/%u failed, hr=0x%08X\n",
				(unsigned)( nTEMPTry + 1 ), (unsigned)nTEMPAttempts, (unsigned)hTEMPCreate );
		}
		if( nTEMPTry == nTEMPAttempts )
		{
#if FANG_PLATFORM_WIN
			DestroyWindow( _hWnd );
#endif
			return FALSE;
		}
	}

	//R139: record what the device accepted, not what was requested. A retry
	//may have dropped MSAA (and restored the lockable flag with it).
	FDX8Vid_bBackBufferLockable = !!( _PresentationParms.Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER );
	FDX8Vid_nBackBufferMultisampleType = _PresentationParms.MultiSampleType;
	DEVPRINTF( "fvid: multisample requested %u, accepted %u; back buffer %s\n",
		(unsigned)FDX8Vid_nRequestedMSAA, (unsigned)FDX8Vid_nBackBufferMultisampleType,
		FDX8Vid_bBackBufferLockable ? "lockable (movie blit locks it)"
			: "not lockable (movie blit uses a texture)" );

	//R133: a retry may have fallen back to the desktop (X8R8G8B8) format, so
	//record the format the device was actually created with, not the request.
	FDX8Vid_bDestAlpha = ( _PresentationParms.BackBufferFormat == D3DFMT_A8R8G8B8 );
	if( !FDX8Vid_bDestAlpha )
	{
		DEVPRINTF( "fvid: back buffer format %u has no destination alpha; fog will stay off.\n",
			(unsigned)_PresentationParms.BackBufferFormat );
	}

	FDX8_pDev->GetBackBuffer( 0, D3DBACKBUFFER_TYPE_MONO, &FDX8_pSurfBack );
	FDX8_pDev->GetDepthStencilSurface( &FDX8_pSurfDepthStencil );
	FDX8_pDev->GetDeviceCaps( &FDX8_Caps );
	FDX8_pSurfBack->GetDesc( &FDX8_BackDesc );
	FDX8_pSurfDepthStencil->GetDesc( &FDX8_DepthStencilDesc );

	_bReady = TRUE;
	FVid_bOnline = TRUE;

	_bMinimized = FALSE;
	_bBeginEndCalled = FALSE;
	FVid_bBegin = FALSE;
	FVid_nFrameCounter = 1;

	_nCursorX = FVid_Mode.nPixelsAcross >> 1;
	_nCursorY = FVid_Mode.nPixelsDown >> 1;
	// No pointer-driven UI exists in this port (menus are keyboard/pad), so
	// keep the cursor hidden in every mode -- windowed included. Mouse look
	// uses raw deltas, never the cursor position, and the fallback mode moves
	// the (invisible) cursor programmatically.
	_bCursorOn = FALSE;

#if FANG_PLATFORM_WIN
	// disable the screensaver from kicking on
	SystemParametersInfo( SPI_SETSCREENSAVEACTIVE, FALSE, 0, 0 );

	fdx8vid_SetCursor( GetCursor() );
#endif

	// Clear back color, depth, and stencil buffers...
	nClearFlags = D3DCLEAR_TARGET;
	if( FVid_Mode.nStencilBits ) 
	{
		nClearFlags |= D3DCLEAR_STENCIL;
	}
	if( FVid_Mode.nDepthBits ) 
	{
		nClearFlags |= D3DCLEAR_ZBUFFER;
	}
	FDX8_pDev->Clear( 0, NULL, nClearFlags, 0, FVid_Mode.nDepthBits ? 1.0f : 0.0f, 0 );

#if FANG_PLATFORM_XB
//	D3DPERF_SetShowFrameRateInterval( 960 );
	_bBufferSwapReady[0] = _bBufferSwapReady[1] = TRUE;
	_bBufferVSyncHit[0] = _bBufferVSyncHit[1] = TRUE;

	_nXBSwapCallbackHit = _nXBPresentCalls = 0;
	FDX8_pDev->SetSwapCallback( _XboxSwapCallback );
	FDX8_pDev->SetVerticalBlankCallback( _XboxVBlankCallback );
#endif

	FDX8_pDev->GetGammaRamp( &_GammaRamp );

	u32 i;
	f32 fValue;
	for ( i = 0; i < 128; i++ )
	{
		fValue = 127.f * ((f32)i/127.f * (f32)i/127.f);
		_GammaRamp.red[i] = (u8)fValue;
		_GammaRamp.green[i] = (u8)fValue;
		_GammaRamp.blue[i] = (u8)fValue;

		_GammaRamp.red[255-i] = 255 - (u8)fValue;
		_GammaRamp.green[255-i] = 255 - (u8)fValue;
		_GammaRamp.blue[255-i] = 255 - (u8)fValue;
	}

//	FDX8_pDev->SetGammaRamp( 0, &_GammaRamp );

	return TRUE;
}


//
//
//
static void _DestroyWindow( void ) 
{
#if FANG_PLATFORM_WIN
	// restore the WndProc:
	if (_D3DSubclassedWndProc)
		SetWindowLong(_hWnd, GWL_WNDPROC,(LONG) _D3DSubclassedWndProc);
#endif 

	_bReady = FALSE;
	FVid_bOnline = FALSE;

	FDX8_SAFE_RELEASE( FDX8_pSurfDepthStencil );
	FDX8_SAFE_RELEASE( FDX8_pSurfBack );
	u32 nCnt=0;
	if (FDX8_pDev)
	{
		do
		{
			nCnt = FDX8_pDev->Release();
		} while (nCnt);
	}
	if (FDX8_pD3D)
	{
		/*do
		{
			nCnt = FDX8_pD3D->Release();
		} while (nCnt);*/
		// NKM - I added the FDX8_SAFE_RELEASE() since in Release mode the nCnt was always 1
		FDX8_SAFE_RELEASE( FDX8_pD3D );
	}
	//FDX8_SAFE_RELEASE( FDX8_pDev );
    //FDX8_SAFE_RELEASE( FDX8_pD3D );

#if FANG_PLATFORM_WIN
	// enable the screensaver 
	SystemParametersInfo( SPI_SETSCREENSAVEACTIVE, TRUE, 0, 0 );

	if( _bWeCreatedTheWindow ) 
	{
		DestroyWindow( _hWnd );
	}
#endif

	_ClearVideoData();
}


#if FANG_PLATFORM_WIN
//
//
//
static void _SetClientSize( int nClientWidth, int nClientHeight ) 
{
	// Steve's old code.
/*	RECT WindowRect, ClientRect;

	GetWindowRect( _hWnd, &WindowRect );
	GetClientRect( _hWnd, &ClientRect );

	MoveWindow(
		_hWnd,
		WindowRect.left,
		WindowRect.top,
		WindowRect.right - WindowRect.left + (nClientWidth - ClientRect.right),
		WindowRect.bottom - WindowRect.top + (nClientHeight - ClientRect.bottom),
		TRUE
	);*/

	////////////////////////////////////////////

	// Justin's code.  Neither of these are quite right but it doesn't matter, as it doesn't
	//   seem there is any good reason to call this function.
	RECT DestWndRect;
	POINT ClientPt;

	GetWindowRect( _hWnd, &DestWndRect );
	ClientPt.x = DestWndRect.left;
	ClientPt.y = DestWndRect.top;
	ScreenToClient( GetParent( _hWnd ), &ClientPt );

	MoveWindow(
		_hWnd,
		ClientPt.x,
		ClientPt.y,
		nClientWidth,
		nClientHeight,
		TRUE
	);
}


//
//
//
static void _RegisterWindowsClass( void ) 
{
	WNDCLASS WinClass;

	// Register our new class...

	FANG_ZEROSTRUCT( WinClass );

	WinClass.style = 0;
	WinClass.lpfnWndProc = _WndProc;
	WinClass.cbClsExtra = 0;
	WinClass.cbWndExtra = 0;
	WinClass.hInstance = FVid_Win.hInstance;
	WinClass.hIcon = (FVid_Win.nIconIDI == NULL) ? LoadIcon( NULL, IDI_APPLICATION ) : LoadIcon( FVid_Win.hInstance, MAKEINTRESOURCE(FVid_Win.nIconIDI) );
	WinClass.hCursor = LoadCursor( NULL, IDC_ARROW );
	WinClass.hbrBackground = (HBRUSH)GetStockObject( BLACK_BRUSH );
	WinClass.lpszMenuName = NULL;
	WinClass.lpszClassName = _WINDOW_CLASS_NAME;

	RegisterClass( &WinClass );
}
#endif


//
//
//
static int _FindWindowCallbackFunction( FDX8VidWindowCallback_t *pFcnWindowCallback ) 
{
	int i;

	for( i=0; i<_nWindowCallbackCount; i++ ) 
	{
		if( _ppFcnWindowCallbackTable[i] == pFcnWindowCallback ) 
		{
			// Found it...
			return i;
		}
	}

	// Not found...

	return -1;
}


//
//
//
static BOOL _CallWindowCallbackFunctions( FDX8VidEvent_e nEvent ) 
{
	BOOL bCallInReverseOrder;
	int i;

	if( nEvent == FDX8VID_EVENT_WINDOW_CREATED ) 
	{
		_MasterResFrame = fres_GetFrame();
	} 
	else if( nEvent == FDX8VID_EVENT_WINDOW_DESTROYED ) 
	{
		fres_ReleaseFrame( _MasterResFrame );
	}

	bCallInReverseOrder = (nEvent==FDX8VID_EVENT_WINDOW_DESTROYED || nEvent==FDX8VID_EVENT_PRE_RESET );

	if( !bCallInReverseOrder ) 
	{
		// Callback in forward order...

		for( i=0; i<_nWindowCallbackCount; i++ ) 
		{
			if( !(_ppFcnWindowCallbackTable[i])( nEvent ) ) 
			{
				// Callback returned an error...

				// If that was a window-created event, call the already-visited
				// functions with the window-destroyed event. Otherwise, ignore
				// the return code...
				if( nEvent == FDX8VID_EVENT_WINDOW_CREATED ) 
				{
					fres_ReleaseFrame( _MasterResFrame );

					for( i--; i>=0; i-- ) 
					{
						(_ppFcnWindowCallbackTable[i])( FDX8VID_EVENT_WINDOW_DESTROYED );
					}

					return FALSE;
				}
			}
		}
	} 
	else 
	{
		// Callback in reverse order...

		for( i=_nWindowCallbackCount-1; i>=0; i-- ) 
		{
			(_ppFcnWindowCallbackTable[i])( nEvent );
		}
	}

	return TRUE;
}


#if FANG_PLATFORM_WIN

//
//
//
static LRESULT CALLBACK _UnSubclassD3DsWndProc( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam ) {
	switch (nMsg) {
	case WM_ACTIVATEAPP:
		if (wParam == 0) {	// by snooping and denying ActivateApp(FALSE), I allow fullscreen debugging with multimon 
			return 0;		// reference: http://discuss.microsoft.com/SCRIPTS/WA-MSD.EXE?A2=ind0305c&L=directxdev&D=1&P=10583
		}
	default:
		return	CallWindowProc(_D3DSubclassedWndProc,hWnd, nMsg, wParam, lParam );
	}
}

static LRESULT CALLBACK _WndProc( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam ) 
{
	switch( nMsg ) 
	{
	case WM_PAINT:
		// Handle paint messages when the app is not ready...
		if( FDX8_pDev && !_bReady && !fdx8vid_bResetting ) 
		{
			if( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) 
			{
				FDX8_pDev->Present( NULL, NULL, NULL, NULL );
			}
		}
		break;

	case WM_SETFOCUS:
		_bHaveFocus = TRUE;
		// WM_NCACTIVATE can report inactive without a matching active edge
		// around fullscreen/device-reset transitions. Clear the stale
		// minimized flag when the window is genuinely restored, otherwise
		// fdx8vid_HaveFocus() stays FALSE while the game is focused and all
		// keyboard/pad input is silently gated off.
		if( !IsIconic( hWnd ) )
		{
			_bMinimized = FALSE;
		}
		DEVPRINTF( "[ma] video: focus gained (iconic=%u).\n", IsIconic( hWnd ) ? 1u : 0u );
		break;

	case WM_KILLFOCUS:
		_bHaveFocus = FALSE;
		DEVPRINTF( "[ma] video: focus lost.\n" );
		// Focus loss ends mouse look: drop anything accumulated so no delta or
		// wheel notch from while we were focused leaks into another app's
		// session (the keyboard side is gated in fdx8padio.cpp).
		InterlockedExchange( &_nMouseLookDX, 0 );
		InterlockedExchange( &_nMouseLookDY, 0 );
		InterlockedExchange( &_nWheelNotches, 0 );
		_uRawWarpSkip = 0;
		break;

	case WM_NCACTIVATE:
		if( !wParam ) 
		{
			_bMinimized = TRUE;
		} 
		else 
		{
			_bMinimized = FALSE;
		}
		break;

	case WM_SIZE:
		// Handle minimize flag...
		if( wParam == SIZE_MINIMIZED ) 
		{
			_bMinimized = TRUE;
		} 
		else 
		{
			_bMinimized = FALSE;

			// Windowed mode can be resized/maximized from the desktop. Keep
			// the client rect and the fallback mouse-recenter point in sync;
			// the D3D8 backbuffer stays at its configured size and Present
			// stretches it across the new client area.
			if( _bReady && ( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) )
			{
				GetClientRect( _hWnd, &_ClientRect );
				_nCursorX = ( _ClientRect.right - _ClientRect.left ) >> 1;
				_nCursorY = ( _ClientRect.bottom - _ClientRect.top ) >> 1;
			}
		}
		break;

#if !defined(__APPLE__) && !defined(MA_LINUX)
	// A display with another scaling gives the window a title bar of another size. These two keep the picture at
	// its size in pixels when the user moves the window there.
	case WM_GETDPISCALEDSIZE:
		if( !_bBorderlessWindow )
		{
			typedef BOOL ( WINAPI *_AdjustForDpi_t )( LPRECT, DWORD, BOOL, DWORD, UINT );
			const _AdjustForDpi_t pAdjustForDpi =
				(_AdjustForDpi_t)(void *)GetProcAddress( GetModuleHandleA( "user32.dll" ), "AdjustWindowRectExForDpi" );
			RECT Rect = { 0, 0, FVid_Mode.nPixelsAcross, FVid_Mode.nPixelsDown };
			if( pAdjustForDpi && pAdjustForDpi( &Rect, GetWindowLong( hWnd, GWL_STYLE ), FALSE, 0, (UINT)wParam ) )
			{
				SIZE *pSize = (SIZE *)lParam;
				pSize->cx = Rect.right - Rect.left;
				pSize->cy = Rect.bottom - Rect.top;
				return TRUE;
			}
		}
		break;

	case WM_DPICHANGED:
		if( !_bBorderlessWindow )
		{
			const RECT *pRect = (const RECT *)lParam;
			SetWindowPos( hWnd, NULL, pRect->left, pRect->top, pRect->right - pRect->left, pRect->bottom - pRect->top,
				SWP_NOZORDER | SWP_NOACTIVATE );
			return 0;
		}
		break;
#endif

	case WM_SETCURSOR:
		// Turn off Windows cursor in fullscreen mode...
		if( _bReady ) 
		{
			if( FVid_Mode.nFlags & FVID_MODEFLAG_WINDOWED ) 
			{
				if( !_bCursorOn ) 
				{
					SetCursor( NULL );
					return TRUE;
				}
			} 
			else 
			{
				SetCursor( NULL );
				FDX8_pDev->ShowCursor( _bCursorOn );
				return TRUE;
			}
		}
		break;

	case WM_INPUT:
		// Raw mouse deltas for mouse look. Registered without RIDEV_INPUTSINK,
		// so these only arrive while we have focus; belt and braces check
		// _bHaveFocus anyway.
		if( _bReady && _bHaveFocus )
		{
			RAWINPUT oRaw;
			UINT ucbSize = sizeof( oRaw );

			if( ( GetRawInputData( (HRAWINPUT)lParam, RID_INPUT, &oRaw, &ucbSize, sizeof( RAWINPUTHEADER ) ) == ucbSize ) &&
				( RIM_TYPEMOUSE == oRaw.header.dwType ) )
			{
				_bRawMouseSeen = TRUE;
				if( _uRawWarpSkip > 0 )
				{
					// Our own SetCursorPos recenter coming back at us as raw
					// motion, not mouse movement. Hosts that report it do so
					// as a single event; hosts that report nothing instead
					// cost the next few milliseconds of real motion, which is
					// imperceptible.
					--_uRawWarpSkip;
				}
				else
				{
					InterlockedExchangeAdd( &_nMouseLookDX, (LONG)oRaw.data.mouse.lLastX );
					InterlockedExchangeAdd( &_nMouseLookDY, (LONG)oRaw.data.mouse.lLastY );

					_RecenterRawMouseIfNearEdge();
				}
			}
		}
		return 0;

	case WM_MOUSEMOVE:
		if( _bReady ) 
		{
			POINT CursorPoint;
			GetCursorPos( &CursorPoint );
			ScreenToClient( _hWnd, &CursorPoint );

			_MouseActivity( &CursorPoint, 0 );

			if( _bCursorOn ) 
			{
				FDX8_pDev->SetCursorPosition( _nCursorX, _nCursorY, 0 );
			}

			// Fallback mouse look for hosts where Raw Input never shows up:
			// measure the move against the last position we forced the cursor
			// to, then recenter it (invisible -- the cursor is hidden) so the
			// deltas never saturate at the screen edge. Kicks in only if
			// registration failed or several moves arrive without any WM_INPUT.
			if( !_bRawMouseSeen )
			{
				++_uMouseMoveWithoutRaw;
				if( _bRawMouseRegistered && !_bMouseRecenterMode && ( _uMouseMoveWithoutRaw >= 4 ) )
				{
					_bMouseRecenterMode = TRUE;
					_bMouseLastPosValid = FALSE;
					DEVPRINTF( "fvid: no raw input after %u mouse moves; using GetCursorPos recenter mouse deltas.\n", (unsigned)_uMouseMoveWithoutRaw );
				}
			}
			if( _bMouseRecenterMode && !_bRawMouseSeen && _bHaveFocus )
			{
				if( _bMouseLastPosValid )
				{
					LONG nDX = (LONG)CursorPoint.x - _oMouseLastPos.x;
					LONG nDY = (LONG)CursorPoint.y - _oMouseLastPos.y;
					// 512px in one message is a window drag or a recenter
					// artefact, not a mouse gesture.
					if( ( nDX > -512 ) && ( nDX < 512 ) && ( nDY > -512 ) && ( nDY < 512 ) && ( ( 0 != nDX ) || ( 0 != nDY ) ) )
					{
						InterlockedExchangeAdd( &_nMouseLookDX, nDX );
						InterlockedExchangeAdd( &_nMouseLookDY, nDY );
					}
				}
				{
					RECT oRC;
					POINT oCentre;
					GetClientRect( _hWnd, &oRC );
					oCentre.x = ( oRC.left + oRC.right ) / 2;
					oCentre.y = ( oRC.top + oRC.bottom ) / 2;
					_oMouseLastPos = oCentre;
					_bMouseLastPosValid = TRUE;
					ClientToScreen( _hWnd, &oCentre );
					SetCursorPos( oCentre.x, oCentre.y );
				}
			}
		}
		break;

	case WM_MOUSEWHEEL:
		if( _bReady ) 
		{
			POINT CursorPoint;
			CursorPoint.x = LOWORD(lParam);
			CursorPoint.y = HIWORD(lParam);

			_MouseActivity( &CursorPoint, (short)HIWORD(wParam) );

			// Wheel notches for weapon cycling (fdx8padio.cpp synthesizes the
			// SELECT_PRIMARY/SECONDARY press from these). +1 = wheel up.
			if( _bHaveFocus )
			{
				LONG nNotch = (LONG)( (short)HIWORD( wParam ) ) / 120;
				if( 0 != nNotch )
				{
					InterlockedExchangeAdd( &_nWheelNotches, nNotch );
				}
			}
		}
		break;

	case WM_LBUTTONDOWN:
		if( _bReady ) 
		{
			POINT CursorPoint;
			CursorPoint.x = LOWORD(lParam);
			CursorPoint.y = HIWORD(lParam);

			_bLeftMouseButton = TRUE;
			_MouseActivity( &CursorPoint, 0 );

			SetCapture( _hWnd );
		}
		break;

	case WM_LBUTTONUP:
		if( _bReady ) 
		{
			POINT CursorPoint;
			CursorPoint.x = LOWORD(lParam);
			CursorPoint.y = HIWORD(lParam);

			_bLeftMouseButton = FALSE;
			_MouseActivity( &CursorPoint, 0 );

			ReleaseCapture();
		}
		break;

	case WM_RBUTTONDOWN:
		if( _bReady ) 
		{
			POINT CursorPoint;
			CursorPoint.x = LOWORD(lParam);
			CursorPoint.y = HIWORD(lParam);

			_bRightMouseButton = TRUE;
			_MouseActivity( &CursorPoint, 0 );

			SetCapture( _hWnd );
		}
		break;

	case WM_RBUTTONUP:
		if( _bReady ) 
		{
			POINT CursorPoint;
			CursorPoint.x = LOWORD(lParam);
			CursorPoint.y = HIWORD(lParam);

			_bRightMouseButton = FALSE;
			_MouseActivity( &CursorPoint, 0 );

			ReleaseCapture();
		}
		break;

	case WM_NCHITTEST:
		// Prevent the user from selecting the menu in fullscreen mode...
		if( _bBorderlessWindow ) 
		{
			return HTCLIENT;
		}
		break;

	case WM_POWERBROADCAST:
		switch( wParam ) 
		{
		case PBT_APMQUERYSUSPEND:
			// Windows is requesting permission to enter power suspend mode...
			if( FVid_Win.bAllowPowerSuspend ) 
			{
				if( !FVid_Win.pFcnSuspend || FVid_Win.pFcnSuspend(TRUE) ) 
				{
					return TRUE;
				}
			}
			return FALSE;

		case PBT_APMRESUMESUSPEND:
			// Windows is notifying us that it is exiting power suspend mode...
			if( FVid_Win.bAllowPowerSuspend ) 
			{
				if( FVid_Win.pFcnSuspend ) 
				{
					FVid_Win.pFcnSuspend( FALSE );
				}
			}
			return TRUE;
		}
		break;

	case WM_SYSCOMMAND:
		// Prevent moving/sizing and power loss in fullscreen mode...
		switch( wParam ) 
		{
			/*
		case SC_SCREENSAVE:
			// if the render window has focus, never go into screen saver mode
			if( fdx8vid_HaveFocus() ) {
				return 1;
			}
			return 1;
			break;
			*/
		case SC_KEYMENU:
			// Windows sends SC_KEYMENU for Alt pressed alone, Alt with another key, and F10. In windowed mode
			// DefWindowProc then starts the modal loop of the window menu on the game thread, so no frame runs
			// until the next key press or mouse click. Left Alt is the default crouch key, so the game drops this
			// command in both modes. A click on the window icon still opens the window menu.
			return 0;

		case SC_MOVE:
		case SC_SIZE:
		case SC_MAXIMIZE:
		case SC_MONITORPOWER:
			if( _bBorderlessWindow ) 
			{
				return 1;
			}
			break;
		}
		break;

	case WM_DESTROY:
		DEVPRINTF( "fvid: WM_DESTROY on the render window.\n" );
		break;

	case WM_SHOWWINDOW:
		DEVPRINTF( "fvid: WM_SHOWWINDOW (fShow=%d)\n", (int)wParam );
		return 0;

	case WM_CLOSE:
		// User requested to close the window...
		DEVPRINTF( "fvid: WM_CLOSE received on the render window.\n" );
		_bUserClickedClose = TRUE;
		floop_PauseGameloop( FALSE );
		return 0;
	}

	return DefWindowProc( hWnd, nMsg, wParam, lParam );
}


//
//
//
static void _MouseActivity( POINT *pCursorPoint, short nDeltaWheel ) 
{
	_nCursorX = pCursorPoint->x;
	_nCursorY = pCursorPoint->y;

	if( _pMouseCallback && !_bMinimized ) 
	{
		_pMouseCallback( _nCursorX, _nCursorY, (s32)nDeltaWheel, _bLeftMouseButton, _bRightMouseButton, _pMouseCallbackParm );
	}
}
#endif
