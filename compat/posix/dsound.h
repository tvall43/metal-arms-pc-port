// The part of DirectSound 8 that the engine sound module (Lib/Fang2/dx/fdx8audio.cpp) and the
// movie player (Lib/Bink/internal/bink_internal_abi.cpp) use, for the macOS build.
// compat/macos/dsound_sdl.cpp implements it with a software mixer on SDL3. The interfaces hold
// only the methods that are implemented, so their layout is not the layout of the Windows ones.
#pragma once

#include <windows.h>
#include <unknwn.h>
#include "mmreg.h"

#ifndef D3DVECTOR_DEFINED
typedef struct _D3DVECTOR {
	float x;
	float y;
	float z;
} D3DVECTOR;
#define D3DVECTOR_DEFINED
#endif
typedef float D3DVALUE;

DEFINE_GUID( IID_IDirectSound,           0x279AFA83, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 )
DEFINE_GUID( IID_IDirectSound8,          0xC50A7E93, 0xF395, 0x4834, 0x9E, 0xF6, 0x7F, 0xA9, 0x9D, 0xE5, 0x09, 0x66 )
DEFINE_GUID( IID_IDirectSoundBuffer,     0x279AFA85, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 )
DEFINE_GUID( IID_IDirectSoundBuffer8,    0x6825A449, 0x7524, 0x4D82, 0x92, 0x0F, 0x50, 0xE3, 0x6A, 0xB3, 0xAB, 0x1E )
DEFINE_GUID( IID_IDirectSound3DListener, 0x279AFA84, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 )
DEFINE_GUID( IID_IDirectSound3DBuffer,   0x279AFA86, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 )

#define DS_OK						((HRESULT)0)
#define DSERR_INVALIDPARAM			E_INVALIDARG
#define DSERR_OUTOFMEMORY			E_OUTOFMEMORY
#define DSERR_NOINTERFACE			E_NOINTERFACE
#define DSERR_GENERIC				E_FAIL
#define DSERR_CONTROLUNAVAIL		((HRESULT)0x8878001E)
#define DSERR_INVALIDCALL			((HRESULT)0x88780032)
#define DSERR_BADFORMAT				((HRESULT)0x88780064)
#define DSERR_NODRIVER				((HRESULT)0x88780078)
#define DSERR_BUFFERLOST			((HRESULT)0x88780096)

#define DSSCL_NORMAL				0x00000001
#define DSSCL_PRIORITY				0x00000002

#define DSBCAPS_PRIMARYBUFFER		0x00000001
#define DSBCAPS_CTRL3D				0x00000010
#define DSBCAPS_CTRLFREQUENCY		0x00000020
#define DSBCAPS_CTRLPAN				0x00000040
#define DSBCAPS_CTRLVOLUME			0x00000080
#define DSBCAPS_GLOBALFOCUS			0x00008000
#define DSBCAPS_GETCURRENTPOSITION2	0x00010000
#define DSBCAPS_MUTE3DATMAXDISTANCE	0x00020000
#define DSBCAPS_LOCDEFER			0x00040000

#define DSBPLAY_LOOPING				0x00000001

#define DSBSTATUS_PLAYING			0x00000001
#define DSBSTATUS_LOOPING			0x00000004

#define DSBLOCK_FROMWRITECURSOR		0x00000001
#define DSBLOCK_ENTIREBUFFER		0x00000002

#define DSBFREQUENCY_ORIGINAL		0
#define DSBFREQUENCY_MIN			100
#define DSBFREQUENCY_MAX			200000

#define DSBPAN_LEFT					-10000
#define DSBPAN_CENTER				0
#define DSBPAN_RIGHT				10000

#define DSBVOLUME_MIN				-10000
#define DSBVOLUME_MAX				0

#define DSBSIZE_MIN					4
#define DSBSIZE_MAX					0x0FFFFFFF

#define DS3DMODE_NORMAL				0x00000000
#define DS3DMODE_HEADRELATIVE		0x00000001
#define DS3DMODE_DISABLE			0x00000002

#define DS3D_IMMEDIATE				0x00000000
#define DS3D_DEFERRED				0x00000001

#define DS3D_DEFAULTDISTANCEFACTOR	1.0f
#define DS3D_DEFAULTROLLOFFFACTOR	1.0f
#define DS3D_MINROLLOFFFACTOR		0.0f
#define DS3D_DEFAULTMINDISTANCE		1.0f
#define DS3D_DEFAULTMAXDISTANCE		1000000000.0f
#define DS3D_DEFAULTCONEANGLE		360
#define DS3D_DEFAULTCONEOUTSIDEVOLUME	DSBVOLUME_MAX

typedef struct _DSBUFFERDESC {
	DWORD dwSize;
	DWORD dwFlags;
	DWORD dwBufferBytes;
	DWORD dwReserved;
	LPWAVEFORMATEX lpwfxFormat;
	GUID guid3DAlgorithm;
} DSBUFFERDESC, *LPDSBUFFERDESC;
typedef const DSBUFFERDESC *LPCDSBUFFERDESC;

typedef struct _DS3DBUFFER {
	DWORD dwSize;
	D3DVECTOR vPosition;
	D3DVECTOR vVelocity;
	DWORD dwInsideConeAngle;
	DWORD dwOutsideConeAngle;
	D3DVECTOR vConeOrientation;
	LONG lConeOutsideVolume;
	D3DVALUE flMinDistance;
	D3DVALUE flMaxDistance;
	DWORD dwMode;
} DS3DBUFFER, *LPDS3DBUFFER;
typedef const DS3DBUFFER *LPCDS3DBUFFER;

struct IDirectSoundBuffer;

struct IDirectSound : public IUnknown {
	virtual HRESULT CreateSoundBuffer( LPCDSBUFFERDESC pDesc, IDirectSoundBuffer **ppBuffer, IUnknown *pUnkOuter ) = 0;
	virtual HRESULT SetCooperativeLevel( HWND hWnd, DWORD dwLevel ) = 0;
};
struct IDirectSound8 : public IDirectSound {
};

struct IDirectSoundBuffer : public IUnknown {
	virtual HRESULT GetCurrentPosition( LPDWORD pdwPlayCursor, LPDWORD pdwWriteCursor ) = 0;
	virtual HRESULT GetStatus( LPDWORD pdwStatus ) = 0;
	virtual HRESULT Lock( DWORD dwOffset, DWORD dwBytes, LPVOID *ppvAudioPtr1, LPDWORD pdwAudioBytes1, LPVOID *ppvAudioPtr2, LPDWORD pdwAudioBytes2, DWORD dwFlags ) = 0;
	virtual HRESULT Play( DWORD dwReserved1, DWORD dwPriority, DWORD dwFlags ) = 0;
	virtual HRESULT SetCurrentPosition( DWORD dwNewPosition ) = 0;
	virtual HRESULT SetFormat( LPCWAVEFORMATEX pFormat ) = 0;
	virtual HRESULT SetVolume( LONG lVolume ) = 0;
	virtual HRESULT SetPan( LONG lPan ) = 0;
	virtual HRESULT SetFrequency( DWORD dwFrequency ) = 0;
	virtual HRESULT Stop( void ) = 0;
	virtual HRESULT Unlock( LPVOID pvAudioPtr1, DWORD dwAudioBytes1, LPVOID pvAudioPtr2, DWORD dwAudioBytes2 ) = 0;
	virtual HRESULT Restore( void ) = 0;
};
// The engine casts a pointer to IDirectSoundBuffer8 to a pointer to IDirectSoundBuffer, so the
// two must stay one object with one address.
struct IDirectSoundBuffer8 : public IDirectSoundBuffer {
};

struct IDirectSound3DListener : public IUnknown {
	virtual HRESULT SetDistanceFactor( D3DVALUE flDistanceFactor, DWORD dwApply ) = 0;
	virtual HRESULT SetRolloffFactor( D3DVALUE flRolloffFactor, DWORD dwApply ) = 0;
	virtual HRESULT SetDopplerFactor( D3DVALUE flDopplerFactor, DWORD dwApply ) = 0;
	virtual HRESULT SetOrientation( D3DVALUE xFront, D3DVALUE yFront, D3DVALUE zFront, D3DVALUE xTop, D3DVALUE yTop, D3DVALUE zTop, DWORD dwApply ) = 0;
	virtual HRESULT SetPosition( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply ) = 0;
	virtual HRESULT SetVelocity( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply ) = 0;
	virtual HRESULT CommitDeferredSettings( void ) = 0;
};

struct IDirectSound3DBuffer : public IUnknown {
	virtual HRESULT SetAllParameters( LPCDS3DBUFFER pParameters, DWORD dwApply ) = 0;
	virtual HRESULT SetMaxDistance( D3DVALUE flMaxDistance, DWORD dwApply ) = 0;
	virtual HRESULT SetMinDistance( D3DVALUE flMinDistance, DWORD dwApply ) = 0;
	virtual HRESULT SetMode( DWORD dwMode, DWORD dwApply ) = 0;
	virtual HRESULT SetPosition( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply ) = 0;
	virtual HRESULT SetVelocity( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply ) = 0;
};

typedef IDirectSound *LPDIRECTSOUND;
typedef IDirectSound8 *LPDIRECTSOUND8;
typedef IDirectSoundBuffer *LPDIRECTSOUNDBUFFER;
typedef IDirectSoundBuffer8 *LPDIRECTSOUNDBUFFER8;
typedef IDirectSound3DListener *LPDIRECTSOUND3DLISTENER;
typedef IDirectSound3DListener IDirectSound3DListener8, *LPDIRECTSOUND3DLISTENER8;
typedef IDirectSound3DBuffer *LPDIRECTSOUND3DBUFFER;
typedef IDirectSound3DBuffer IDirectSound3DBuffer8, *LPDIRECTSOUND3DBUFFER8;

// The movie player calls the interfaces through the C macros of the Windows header.
#define IDirectSound8_AddRef( p )							( p )->AddRef()
#define IDirectSound8_Release( p )							( p )->Release()
#define IDirectSound8_CreateSoundBuffer( p, a, b, c )		( p )->CreateSoundBuffer( a, b, c )
#define IDirectSound8_SetCooperativeLevel( p, a, b )		( p )->SetCooperativeLevel( a, b )
#define IDirectSoundBuffer_QueryInterface( p, a, b )		( p )->QueryInterface( a, b )
#define IDirectSoundBuffer_Release( p )						( p )->Release()
#define IDirectSoundBuffer8_Release( p )					( p )->Release()
#define IDirectSoundBuffer8_GetCurrentPosition( p, a, b )	( p )->GetCurrentPosition( a, b )
#define IDirectSoundBuffer8_Lock( p, a, b, c, d, e, f, g )	( p )->Lock( a, b, c, d, e, f, g )
#define IDirectSoundBuffer8_Unlock( p, a, b, c, d )			( p )->Unlock( a, b, c, d )
#define IDirectSoundBuffer8_Play( p, a, b, c )				( p )->Play( a, b, c )
#define IDirectSoundBuffer8_Stop( p )						( p )->Stop()
#define IDirectSoundBuffer8_SetCurrentPosition( p, a )		( p )->SetCurrentPosition( a )
#define IDirectSoundBuffer8_SetVolume( p, a )				( p )->SetVolume( a )
#define IDirectSoundBuffer8_Restore( p )					( p )->Restore()

HRESULT DirectSoundCreate8( const GUID *pGuidDevice, LPDIRECTSOUND8 *ppDS8, IUnknown *pUnkOuter );

// ---- additions of the macOS port ----

// Mixes nFrames stereo frames of every playing buffer into pfOut (left, right, left, ...) at
// the mixer rate and advances the play cursors. The SDL audio callback and the mute clock call
// it. A test calls it directly after dsound_sdl_SuspendMixer( TRUE ).
void dsound_sdl_Mix( float *pfOut, int nFrames );
// While suspended, the audio callback writes silence and the mute clock does not advance the
// play cursors.
void dsound_sdl_SuspendMixer( BOOL bSuspend );
// Returns the mixer rate in Hz.
int dsound_sdl_GetMixRate( void );
