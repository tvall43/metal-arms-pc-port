// DirectSound 8 on SDL3, for the macOS build. It implements the interfaces of compat/macos/dsound.h
// with a software mixer: every playing secondary buffer is resampled and summed into one stereo
// float stream. The SDL audio thread pulls that stream through a callback. When the environment
// variable MA_MUTE is "1", or when no audio device opens, a clock thread runs the same mixer in
// real time and drops the output, so play cursors still advance for the streaming code.
//
// 3D sound is a distance gain and a left/right pan. There is no Doppler shift and no sound cone,
// and a deferred 3D setting applies at once.

#include "fang.h"
#include "fmath.h"

#include <dsound.h>
#include <SDL3/SDL.h>
#include <math.h>
#include <new>

#define _MIX_RATE_DEFAULT			44100
#define _MIX_CHUNK_FRAMES			512
#define _CLOCK_TICK_NS				5000000
// The clock thread never catches up more than this, so a process that was stopped for a long
// time does not skip a streaming buffer far ahead.
#define _CLOCK_MAX_CATCHUP_SECS		0.25
#define _WRITE_CURSOR_LEAD_SECS		0.02

class _CBuffer;

static SDL_Mutex *_pMutex;
static _CBuffer *_pBufferListHead;
static int _nMixRate = _MIX_RATE_DEFAULT;
static BOOL _bSuspended;

static u32 _uDeviceUsers;
static BOOL _bAudioSubSystem;
static SDL_AudioStream *_pAudioStream;
static SDL_Thread *_pClockThread;
static SDL_AtomicInt _nClockQuit;

static D3DVECTOR _vListenerPos = { 0.0f, 0.0f, 0.0f };
static D3DVECTOR _vListenerFront = { 0.0f, 0.0f, 1.0f };
static D3DVECTOR _vListenerTop = { 0.0f, 1.0f, 0.0f };
static f32 _fListenerRolloff = DS3D_DEFAULTROLLOFFFACTOR;
static f32 _fListenerDistanceFactor = DS3D_DEFAULTDISTANCEFACTOR;
static f32 _fListenerDoppler = 1.0f;	// stored only: no velocities exist

static void _MixerLock( void );
static void _MixerUnlock( void );
static void _Mix( float *pfOut, int nFrames );
static void _DeviceAddUser( void );
static void _DeviceRemoveUser( void );
static void _DeviceOpen( void );
static void _DeviceClose( void );
static void _UpdateAll3DGains( void );
static f32 _VolumeToGain( LONG lHundredthsOfDecibel );


class _CBuffer3D : public IDirectSound3DBuffer
{
public:
	_CBuffer *m_pBuffer;

	virtual HRESULT QueryInterface( REFIID riid, void **ppvObject );
	virtual ULONG AddRef( void );
	virtual ULONG Release( void );
	virtual HRESULT SetAllParameters( LPCDS3DBUFFER pParameters, DWORD dwApply );
	virtual HRESULT SetMaxDistance( D3DVALUE flMaxDistance, DWORD dwApply );
	virtual HRESULT SetMinDistance( D3DVALUE flMinDistance, DWORD dwApply );
	virtual HRESULT SetMode( DWORD dwMode, DWORD dwApply );
	virtual HRESULT SetPosition( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply );
	virtual HRESULT SetVelocity( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply );
};


class _CListener : public IDirectSound3DListener
{
public:
	_CBuffer *m_pBuffer;

	virtual HRESULT QueryInterface( REFIID riid, void **ppvObject );
	virtual ULONG AddRef( void );
	virtual ULONG Release( void );
	virtual HRESULT SetDistanceFactor( D3DVALUE flDistanceFactor, DWORD dwApply );
	virtual HRESULT SetRolloffFactor( D3DVALUE flRolloffFactor, DWORD dwApply );
	virtual HRESULT SetDopplerFactor( D3DVALUE flDopplerFactor, DWORD dwApply );
	virtual HRESULT SetOrientation( D3DVALUE xFront, D3DVALUE yFront, D3DVALUE zFront, D3DVALUE xTop, D3DVALUE yTop, D3DVALUE zTop, DWORD dwApply );
	virtual HRESULT SetPosition( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply );
	virtual HRESULT SetVelocity( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply );
	virtual HRESULT CommitDeferredSettings( void );
};


// The 3D buffer interface and the listener interface are parts of the buffer object and share
// its reference count, as in DirectSound. The engine releases the primary buffer and keeps the
// listener that it got from it, so the object lives until the last interface is released.
class _CBuffer : public IDirectSoundBuffer8
{
public:
	_CBuffer *m_pNext;
	u32 m_uRefs;
	DWORD m_uFlags;
	BOOL m_bPrimary;
	WAVEFORMATEX m_Format;

	u8 *m_pData;
	u32 m_uBytes;
	u32 m_uFrames;

	// The play cursor in frames. The fraction is the resampling phase.
	f64 m_fCursor;
	BOOL m_bPlaying;
	BOOL m_bLooping;

	LONG m_lVolume;
	LONG m_lPan;
	DWORD m_uFrequency;
	f32 m_fGainVolume;
	f32 m_fGainPanLeft;
	f32 m_fGainPanRight;

	DS3DBUFFER m_3D;
	f32 m_fGain3DLeft;
	f32 m_fGain3DRight;

	_CBuffer3D m_Interface3D;
	_CListener m_InterfaceListener;

	_CBuffer();
	f32 Mix( float *pfOut, int nFrames );
	void Update3DGains( void );
	FINLINE BOOL Is3D( void ) const { return ( ! m_bPrimary ) && ( m_uFlags & DSBCAPS_CTRL3D ); }
	FINLINE f32 FetchSample( u32 uFrame, u32 uChannel ) const;
	u32 WriteCursorBytes( void ) const;

	virtual HRESULT QueryInterface( REFIID riid, void **ppvObject );
	virtual ULONG AddRef( void );
	virtual ULONG Release( void );
	virtual HRESULT GetCurrentPosition( LPDWORD pdwPlayCursor, LPDWORD pdwWriteCursor );
	virtual HRESULT GetStatus( LPDWORD pdwStatus );
	virtual HRESULT Lock( DWORD dwOffset, DWORD dwBytes, LPVOID *ppvAudioPtr1, LPDWORD pdwAudioBytes1, LPVOID *ppvAudioPtr2, LPDWORD pdwAudioBytes2, DWORD dwFlags );
	virtual HRESULT Play( DWORD dwReserved1, DWORD dwPriority, DWORD dwFlags );
	virtual HRESULT SetCurrentPosition( DWORD dwNewPosition );
	virtual HRESULT SetFormat( LPCWAVEFORMATEX pFormat );
	virtual HRESULT SetVolume( LONG lVolume );
	virtual HRESULT SetPan( LONG lPan );
	virtual HRESULT SetFrequency( DWORD dwFrequency );
	virtual HRESULT Stop( void );
	virtual HRESULT Unlock( LPVOID pvAudioPtr1, DWORD dwAudioBytes1, LPVOID pvAudioPtr2, DWORD dwAudioBytes2 );
	virtual HRESULT Restore( void );
};


class _CDirectSound : public IDirectSound8
{
public:
	u32 m_uRefs;

	virtual HRESULT QueryInterface( REFIID riid, void **ppvObject );
	virtual ULONG AddRef( void );
	virtual ULONG Release( void );
	virtual HRESULT CreateSoundBuffer( LPCDSBUFFERDESC pDesc, IDirectSoundBuffer **ppBuffer, IUnknown *pUnkOuter );
	virtual HRESULT SetCooperativeLevel( HWND hWnd, DWORD dwLevel );
};


//
// Mixer
//

static void _MixerLock( void )
{
	// Only the game thread can come here before the mutex exists, because the audio thread and
	// the clock thread start after DirectSoundCreate8 created it.
	if( ! _pMutex )
	{
		_pMutex = SDL_CreateMutex();
	}
	SDL_LockMutex( _pMutex );
}


static void _MixerUnlock( void )
{
	SDL_UnlockMutex( _pMutex );
}


static f32 _VolumeToGain( LONG lHundredthsOfDecibel )
{
	if( lHundredthsOfDecibel <= DSBVOLUME_MIN )
	{
		return 0.0f;
	}
	if( lHundredthsOfDecibel >= DSBVOLUME_MAX )
	{
		return 1.0f;
	}
	return powf( 10.0f, (f32)lHundredthsOfDecibel * ( 1.0f / 2000.0f ) );
}


// MA_SOUND_PEAKS=1 logs the peak of the output mix once for each second of mixed sound, as
// "[ma] sound peak src=mix name=all dbfs=<level> t=<seconds>", and the peak of the 3D buffers in it as src=mix3d.
// With MA_MUTE=1 the clock thread mixes too, so the lines come without a sound device. fdx8audio.cpp and
// bink_internal_abi.cpp log the single sounds. MA_SOUND_OUT=<file> writes the output mix to that file as raw
// 32-bit float stereo samples at the mix rate, which the log gives once, so a test can measure the mix with
// another tool and hear nothing.
static int _nSoundPeaks = -1;
static float _fMixPeak;
static float _fMix3DPeak;
static int _nMixPeakFrames;
static FILE *_pSoundOut;
static int _nSoundOutChecked;

static double _SoundPeakTime( void )
{
	LARGE_INTEGER nNow, nFrequency;
	QueryPerformanceCounter( &nNow );
	QueryPerformanceFrequency( &nFrequency );
	return (double)nNow.QuadPart / (double)nFrequency.QuadPart;
}

// The caller holds the mixer lock.
static void _WriteSoundOut( const float *pfMix, int nFrames )
{
	if( ! _nSoundOutChecked )
	{
		const char *pszSoundOut = SDL_getenv( "MA_SOUND_OUT" );
		_nSoundOutChecked = 1;
		if( pszSoundOut && pszSoundOut[0] )
		{
			_pSoundOut = fopen( pszSoundOut, "wb" );
			DEVPRINTF( "[ma] sound out: %s f32le stereo rate=%d%s\n", pszSoundOut, _nMixRate, _pSoundOut ? "" : " (cannot open)" );
		}
	}
	if( _pSoundOut )
	{
		fwrite( pfMix, sizeof( float ) * 2, (size_t)nFrames, _pSoundOut );
		fflush( _pSoundOut );
	}
}

// The caller holds the mixer lock. f3DPeak is the highest level that a 3D buffer added to this part of the
// mix, after its distance gain.
static void _MeasureMixPeak( const float *pfMix, int nFrames, float f3DPeak )
{
	if( _nSoundPeaks < 0 )
	{
		const char *pszSoundPeaks = SDL_getenv( "MA_SOUND_PEAKS" );
		_nSoundPeaks = ( pszSoundPeaks && pszSoundPeaks[0] == '1' ) ? 1 : 0;
	}
	if( ! _nSoundPeaks )
	{
		return;
	}

	if( f3DPeak > _fMix3DPeak )
	{
		_fMix3DPeak = f3DPeak;
	}

	// Each line covers exactly _nMixRate frames, so the lines match one-second windows of the MA_SOUND_OUT file.
	for( int i = 0; i < nFrames; ++i )
	{
		_fMixPeak = FMATH_MAX( _fMixPeak, FMATH_MAX( fabsf( pfMix[ i * 2 ] ), fabsf( pfMix[ ( i * 2 ) + 1 ] ) ) );
		if( ++_nMixPeakFrames >= _nMixRate )
		{
			double fTime = _SoundPeakTime();
			DEVPRINTF( "[ma] sound peak src=mix name=all dbfs=%.1f t=%.3f\n", _fMixPeak > 0.0f ? 20.0f * log10f( _fMixPeak ) : -999.0f, fTime );
			DEVPRINTF( "[ma] sound peak src=mix3d name=all dbfs=%.1f t=%.3f\n", _fMix3DPeak > 0.0f ? 20.0f * log10f( _fMix3DPeak ) : -999.0f, fTime );
			_fMixPeak = 0.0f;
			_fMix3DPeak = 0.0f;
			_nMixPeakFrames = 0;
		}
	}
}

// The caller holds the mixer lock.
static void _Mix( float *pfOut, int nFrames )
{
	_CBuffer *pBuffer;
	float f3DPeak = 0.0f, fPeak;
	int i;

	memset( pfOut, 0, (size_t)nFrames * 2 * sizeof( float ) );

	for( pBuffer = _pBufferListHead; pBuffer; pBuffer = pBuffer->m_pNext )
	{
		if( pBuffer->m_bPlaying )
		{
			fPeak = pBuffer->Mix( pfOut, nFrames );
			if( pBuffer->Is3D() && ( fPeak > f3DPeak ) )
			{
				f3DPeak = fPeak;
			}
		}
	}

	for( i = 0; i < ( nFrames * 2 ); ++i )
	{
		if( pfOut[ i ] > 1.0f )
		{
			pfOut[ i ] = 1.0f;
		}
		else if( pfOut[ i ] < -1.0f )
		{
			pfOut[ i ] = -1.0f;
		}
	}

	_MeasureMixPeak( pfOut, nFrames, f3DPeak );
	_WriteSoundOut( pfOut, nFrames );
}


void dsound_sdl_Mix( float *pfOut, int nFrames )
{
	FASSERT( pfOut && ( nFrames >= 0 ) );

	_MixerLock();
	_Mix( pfOut, nFrames );
	_MixerUnlock();
}


void dsound_sdl_SuspendMixer( BOOL bSuspend )
{
	_MixerLock();
	_bSuspended = bSuspend;
	_MixerUnlock();
}


int dsound_sdl_GetMixRate( void )
{
	int nRate;

	_MixerLock();
	nRate = _nMixRate;
	_MixerUnlock();

	return nRate;
}


static void SDLCALL _AudioCallback( void *pUserData, SDL_AudioStream *pStream, int nAdditionalBytes, int nTotalBytes )
{
	float afMix[ _MIX_CHUNK_FRAMES * 2 ];
	int nFrames = nAdditionalBytes / (int)( 2 * sizeof( float ) );
	int nChunk;

	while( nFrames > 0 )
	{
		nChunk = FMATH_MIN( nFrames, _MIX_CHUNK_FRAMES );

		_MixerLock();
		if( _bSuspended )
		{
			memset( afMix, 0, (size_t)nChunk * 2 * sizeof( float ) );
		}
		else
		{
			_Mix( afMix, nChunk );
		}
		_MixerUnlock();

		SDL_PutAudioStreamData( pStream, afMix, nChunk * (int)( 2 * sizeof( float ) ) );
		nFrames -= nChunk;
	}
}


static int SDLCALL _ClockThread( void *pUserData )
{
	float afMix[ _MIX_CHUNK_FRAMES * 2 ];
	Uint64 uNow, uLast = SDL_GetTicksNS();
	f64 fFramesOwed = 0.0;
	int nFrames, nChunk;

	while( ! SDL_GetAtomicInt( &_nClockQuit ) )
	{
		SDL_DelayNS( _CLOCK_TICK_NS );
		uNow = SDL_GetTicksNS();

		_MixerLock();
		if( _bSuspended )
		{
			fFramesOwed = 0.0;
		}
		else
		{
			fFramesOwed += (f64)( uNow - uLast ) * 1.0e-9 * (f64)_nMixRate;
			if( fFramesOwed > ( _CLOCK_MAX_CATCHUP_SECS * (f64)_nMixRate ) )
			{
				fFramesOwed = _CLOCK_MAX_CATCHUP_SECS * (f64)_nMixRate;
			}
			nFrames = (int)fFramesOwed;
			fFramesOwed -= (f64)nFrames;

			while( nFrames > 0 )
			{
				nChunk = FMATH_MIN( nFrames, _MIX_CHUNK_FRAMES );
				_Mix( afMix, nChunk );
				nFrames -= nChunk;
			}
		}
		_MixerUnlock();

		uLast = uNow;
	}

	return 0;
}


// The caller must not hold the mixer lock, because the audio callback and the clock thread take
// it and this function waits for them.
static void _DeviceClose( void )
{
	if( _pAudioStream )
	{
		SDL_DestroyAudioStream( _pAudioStream );
		_pAudioStream = NULL;
	}
	if( _pClockThread )
	{
		SDL_SetAtomicInt( &_nClockQuit, 1 );
		SDL_WaitThread( _pClockThread, NULL );
		_pClockThread = NULL;
	}
	if( _bAudioSubSystem )
	{
		SDL_QuitSubSystem( SDL_INIT_AUDIO );
		_bAudioSubSystem = FALSE;
	}
}


static void _DeviceOpen( void )
{
	const char *pszMute = SDL_getenv( "MA_MUTE" );
	BOOL bMute = ( pszMute && ( 0 == strcmp( pszMute, "1" ) ) );

	if( ! bMute )
	{
		_bAudioSubSystem = SDL_InitSubSystem( SDL_INIT_AUDIO ) ? TRUE : FALSE;
		if( _bAudioSubSystem )
		{
			SDL_AudioSpec Spec;
			Spec.format   = SDL_AUDIO_F32;
			Spec.channels = 2;
			Spec.freq     = _nMixRate;

			_pAudioStream = SDL_OpenAudioDeviceStream( SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &Spec, _AudioCallback, NULL );
			if( _pAudioStream && SDL_ResumeAudioStreamDevice( _pAudioStream ) )
			{
				DEVPRINTF( "[ DSOUND ] Opened the SDL audio device (driver %s, %d Hz stereo float).\n", SDL_GetCurrentAudioDriver(), _nMixRate );
				return;
			}
		}

		// The engine refuses to start without DirectSound, so a machine without an audio device
		// runs silent on the clock thread instead of failing.
		DEVPRINTF( "[ DSOUND ] Error %u: No SDL audio device (%s). Sound is off.\n", __LINE__, SDL_GetError() );
		_DeviceClose();
	}
	else
	{
		DEVPRINTF( "[ DSOUND ] MA_MUTE is 1: no audio device is opened.\n" );
	}

	SDL_SetAtomicInt( &_nClockQuit, 0 );
	_pClockThread = SDL_CreateThread( _ClockThread, "ma dsound clock", NULL );
	if( ! _pClockThread )
	{
		DEVPRINTF( "[ DSOUND ] Error %u: SDL_CreateThread() failed (%s). Play cursors will not advance.\n", __LINE__, SDL_GetError() );
	}
}


static void _DeviceAddUser( void )
{
	if( 0 == _uDeviceUsers++ )
	{
		_DeviceOpen();
	}
}


static void _DeviceRemoveUser( void )
{
	FASSERT( _uDeviceUsers );

	if( 0 == --_uDeviceUsers )
	{
		_DeviceClose();
	}
}


static void _UpdateAll3DGains( void )
{
	_CBuffer *pBuffer;

	for( pBuffer = _pBufferListHead; pBuffer; pBuffer = pBuffer->m_pNext )
	{
		pBuffer->Update3DGains();
	}
}


//
// _CBuffer
//

_CBuffer::_CBuffer()
{
	m_pNext = NULL;
	m_uRefs = 1;
	m_uFlags = 0;
	m_bPrimary = FALSE;
	memset( &m_Format, 0, sizeof( m_Format ) );
	m_pData = NULL;
	m_uBytes = 0;
	m_uFrames = 0;
	m_fCursor = 0.0;
	m_bPlaying = FALSE;
	m_bLooping = FALSE;
	m_lVolume = DSBVOLUME_MAX;
	m_lPan = DSBPAN_CENTER;
	m_uFrequency = 0;
	m_fGainVolume = 1.0f;
	m_fGainPanLeft = 1.0f;
	m_fGainPanRight = 1.0f;

	memset( &m_3D, 0, sizeof( m_3D ) );
	m_3D.dwSize = sizeof( m_3D );
	m_3D.dwInsideConeAngle = DS3D_DEFAULTCONEANGLE;
	m_3D.dwOutsideConeAngle = DS3D_DEFAULTCONEANGLE;
	m_3D.vConeOrientation.z = 1.0f;
	m_3D.lConeOutsideVolume = DS3D_DEFAULTCONEOUTSIDEVOLUME;
	m_3D.flMinDistance = DS3D_DEFAULTMINDISTANCE;
	m_3D.flMaxDistance = DS3D_DEFAULTMAXDISTANCE;
	m_3D.dwMode = DS3DMODE_NORMAL;
	m_fGain3DLeft = 1.0f;
	m_fGain3DRight = 1.0f;

	m_Interface3D.m_pBuffer = this;
	m_InterfaceListener.m_pBuffer = this;
}


FINLINE f32 _CBuffer::FetchSample( u32 uFrame, u32 uChannel ) const
{
	const u8 *pSample = m_pData + ( uFrame * m_Format.nBlockAlign );

	if( 16 == m_Format.wBitsPerSample )
	{
		s16 nSample;
		memcpy( &nSample, pSample + ( uChannel * 2 ), sizeof( nSample ) );
		return (f32)nSample * ( 1.0f / 32768.0f );
	}

	return ( (f32)pSample[ uChannel ] - 128.0f ) * ( 1.0f / 128.0f );
}


// The caller holds the mixer lock.
// Returns the highest level that the buffer added to pfOut.
f32 _CBuffer::Mix( float *pfOut, int nFrames )
{
	const f64 fStep = (f64)m_uFrequency / (f64)_nMixRate;
	const f32 fGainLeft = m_fGainVolume * m_fGainPanLeft * m_fGain3DLeft;
	const f32 fGainRight = m_fGainVolume * m_fGainPanRight * m_fGain3DRight;
	const u32 uRightChannel = ( m_Format.nChannels > 1 ) ? 1 : 0;
	u32 uFrame, uNextFrame;
	f32 fFraction, fLeft, fRight, fPeak = 0.0f;
	int i;

	for( i = 0; i < nFrames; ++i )
	{
		uFrame = (u32)m_fCursor;
		fFraction = (f32)( m_fCursor - (f64)uFrame );

		uNextFrame = uFrame + 1;
		if( uNextFrame >= m_uFrames )
		{
			uNextFrame = m_bLooping ? 0 : uFrame;
		}

		fLeft = FetchSample( uFrame, 0 );
		fLeft += fFraction * ( FetchSample( uNextFrame, 0 ) - fLeft );
		fRight = fLeft;
		if( uRightChannel )
		{
			fRight = FetchSample( uFrame, 1 );
			fRight += fFraction * ( FetchSample( uNextFrame, 1 ) - fRight );
		}

		pfOut[ i * 2 ] += fLeft * fGainLeft;
		pfOut[ ( i * 2 ) + 1 ] += fRight * fGainRight;
		fPeak = FMATH_MAX( fPeak, FMATH_MAX( fabsf( fLeft * fGainLeft ), fabsf( fRight * fGainRight ) ) );

		m_fCursor += fStep;
		if( m_fCursor >= (f64)m_uFrames )
		{
			if( ! m_bLooping )
			{
				m_fCursor = 0.0;
				m_bPlaying = FALSE;
				return fPeak;
			}
			m_fCursor = fmod( m_fCursor, (f64)m_uFrames );
		}
	}

	return fPeak;
}


// The caller holds the mixer lock.
void _CBuffer::Update3DGains( void )
{
	D3DVECTOR vDelta, vRight;
	f32 fX, fY, fZ, fDistance, fMinDistance, fGain, fPan;

	if( ( ! Is3D() ) || ( DS3DMODE_DISABLE == m_3D.dwMode ) )
	{
		m_fGain3DLeft = 1.0f;
		m_fGain3DRight = 1.0f;
		return;
	}

	if( DS3DMODE_HEADRELATIVE == m_3D.dwMode )
	{
		fX = m_3D.vPosition.x;
		fY = m_3D.vPosition.y;
		fZ = m_3D.vPosition.z;
	}
	else
	{
		vDelta.x = m_3D.vPosition.x - _vListenerPos.x;
		vDelta.y = m_3D.vPosition.y - _vListenerPos.y;
		vDelta.z = m_3D.vPosition.z - _vListenerPos.z;

		// DirectSound is left-handed, so top cross front points to the right of the listener.
		vRight.x = ( _vListenerTop.y * _vListenerFront.z ) - ( _vListenerTop.z * _vListenerFront.y );
		vRight.y = ( _vListenerTop.z * _vListenerFront.x ) - ( _vListenerTop.x * _vListenerFront.z );
		vRight.z = ( _vListenerTop.x * _vListenerFront.y ) - ( _vListenerTop.y * _vListenerFront.x );

		fX = ( vDelta.x * vRight.x ) + ( vDelta.y * vRight.y ) + ( vDelta.z * vRight.z );
		fY = ( vDelta.x * _vListenerTop.x ) + ( vDelta.y * _vListenerTop.y ) + ( vDelta.z * _vListenerTop.z );
		fZ = ( vDelta.x * _vListenerFront.x ) + ( vDelta.y * _vListenerFront.y ) + ( vDelta.z * _vListenerFront.z );
	}

	fDistance = sqrtf( ( fX * fX ) + ( fY * fY ) + ( fZ * fZ ) );
	fMinDistance = FMATH_MAX( m_3D.flMinDistance, 0.0001f );

	fGain = 1.0f;
	if( fDistance > fMinDistance )
	{
		// The gain stops falling at the maximum distance, as in DirectSound.
		f32 fClamped = FMATH_MIN( fDistance, FMATH_MAX( m_3D.flMaxDistance, fMinDistance ) );
		fGain = fMinDistance / ( fMinDistance + ( _fListenerRolloff * ( fClamped - fMinDistance ) ) );
	}
	if( ( fDistance > m_3D.flMaxDistance ) && ( m_uFlags & DSBCAPS_MUTE3DATMAXDISTANCE ) )
	{
		fGain = 0.0f;
	}

	fPan = ( fDistance > 0.0001f ) ? ( fX / fDistance ) : 0.0f;
	m_fGain3DLeft = fGain * FMATH_MIN( 1.0f, 1.0f - fPan );
	m_fGain3DRight = fGain * FMATH_MIN( 1.0f, 1.0f + fPan );
}


// The caller holds the mixer lock.
u32 _CBuffer::WriteCursorBytes( void ) const
{
	u32 uFrame = (u32)m_fCursor;

	if( m_bPlaying )
	{
		uFrame = ( uFrame + (u32)( _WRITE_CURSOR_LEAD_SECS * (f64)m_uFrequency ) ) % m_uFrames;
	}

	return uFrame * m_Format.nBlockAlign;
}


HRESULT _CBuffer::QueryInterface( REFIID riid, void **ppvObject )
{
	if( ! ppvObject )
	{
		return DSERR_INVALIDPARAM;
	}

	if( ( riid == IID_IUnknown ) || ( riid == IID_IDirectSoundBuffer ) || ( ( riid == IID_IDirectSoundBuffer8 ) && ( ! m_bPrimary ) ) )
	{
		*ppvObject = static_cast<IDirectSoundBuffer8 *>( this );
	}
	else if( ( riid == IID_IDirectSound3DBuffer ) && Is3D() )
	{
		*ppvObject = &m_Interface3D;
	}
	else if( ( riid == IID_IDirectSound3DListener ) && m_bPrimary && ( m_uFlags & DSBCAPS_CTRL3D ) )
	{
		*ppvObject = &m_InterfaceListener;
	}
	else
	{
		*ppvObject = NULL;
		return DSERR_NOINTERFACE;
	}

	AddRef();
	return DS_OK;
}


ULONG _CBuffer::AddRef( void )
{
	return ++m_uRefs;
}


ULONG _CBuffer::Release( void )
{
	_CBuffer **ppLink;

	FASSERT( m_uRefs );

	if( --m_uRefs )
	{
		return m_uRefs;
	}

	_MixerLock();
	for( ppLink = &_pBufferListHead; *ppLink; ppLink = &( ( *ppLink )->m_pNext ) )
	{
		if( *ppLink == this )
		{
			*ppLink = m_pNext;
			break;
		}
	}
	_MixerUnlock();

	free( m_pData );
	delete this;
	_DeviceRemoveUser();

	return 0;
}


HRESULT _CBuffer::GetCurrentPosition( LPDWORD pdwPlayCursor, LPDWORD pdwWriteCursor )
{
	if( m_bPrimary )
	{
		return DSERR_INVALIDCALL;
	}

	_MixerLock();
	if( pdwPlayCursor )
	{
		*pdwPlayCursor = (u32)m_fCursor * m_Format.nBlockAlign;
	}
	if( pdwWriteCursor )
	{
		*pdwWriteCursor = WriteCursorBytes();
	}
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer::GetStatus( LPDWORD pdwStatus )
{
	if( ! pdwStatus )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	*pdwStatus = 0;
	if( m_bPlaying )
	{
		*pdwStatus = DSBSTATUS_PLAYING | ( m_bLooping ? DSBSTATUS_LOOPING : 0 );
	}
	_MixerUnlock();

	return DS_OK;
}


// Lock returns pointers into the sample memory and does not hold the mixer lock until Unlock.
// The streaming code fills the part of a playing ring buffer that the play cursor has left, as
// it does with DirectSound, so the mixer may read the buffer during the fill.
HRESULT _CBuffer::Lock( DWORD dwOffset, DWORD dwBytes, LPVOID *ppvAudioPtr1, LPDWORD pdwAudioBytes1, LPVOID *ppvAudioPtr2, LPDWORD pdwAudioBytes2, DWORD dwFlags )
{
	u32 uBytes1, uBytes2;

	if( m_bPrimary )
	{
		return DSERR_INVALIDCALL;
	}
	if( ( ! ppvAudioPtr1 ) || ( ! pdwAudioBytes1 ) )
	{
		return DSERR_INVALIDPARAM;
	}

	if( dwFlags & DSBLOCK_FROMWRITECURSOR )
	{
		_MixerLock();
		dwOffset = WriteCursorBytes();
		_MixerUnlock();
	}
	if( dwFlags & DSBLOCK_ENTIREBUFFER )
	{
		dwBytes = m_uBytes;
	}
	if( ( dwOffset >= m_uBytes ) || ( 0 == dwBytes ) || ( dwBytes > m_uBytes ) )
	{
		return DSERR_INVALIDPARAM;
	}

	uBytes1 = FMATH_MIN( dwBytes, m_uBytes - dwOffset );
	uBytes2 = dwBytes - uBytes1;

	*ppvAudioPtr1 = m_pData + dwOffset;
	*pdwAudioBytes1 = uBytes1;
	if( ppvAudioPtr2 )
	{
		*ppvAudioPtr2 = uBytes2 ? m_pData : NULL;
	}
	if( pdwAudioBytes2 )
	{
		*pdwAudioBytes2 = uBytes2;
	}

	return DS_OK;
}


HRESULT _CBuffer::Unlock( LPVOID pvAudioPtr1, DWORD dwAudioBytes1, LPVOID pvAudioPtr2, DWORD dwAudioBytes2 )
{
	if( m_bPrimary )
	{
		return DSERR_INVALIDCALL;
	}

	return DS_OK;
}


HRESULT _CBuffer::Play( DWORD dwReserved1, DWORD dwPriority, DWORD dwFlags )
{
	if( m_bPrimary )
	{
		return DS_OK;
	}

	_MixerLock();
	m_bLooping = ( dwFlags & DSBPLAY_LOOPING ) ? TRUE : FALSE;
	m_bPlaying = TRUE;
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer::Stop( void )
{
	_MixerLock();
	m_bPlaying = FALSE;
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer::SetCurrentPosition( DWORD dwNewPosition )
{
	if( m_bPrimary )
	{
		return DSERR_INVALIDCALL;
	}
	if( dwNewPosition >= m_uBytes )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	m_fCursor = (f64)( dwNewPosition / m_Format.nBlockAlign );
	_MixerUnlock();

	return DS_OK;
}


// Only the primary buffer takes a format. A rate of 44100 or 48000 Hz becomes the mixer rate.
HRESULT _CBuffer::SetFormat( LPCWAVEFORMATEX pFormat )
{
	BOOL bReopen = FALSE;

	if( ! m_bPrimary )
	{
		return DSERR_INVALIDCALL;
	}
	if( ! pFormat )
	{
		return DSERR_INVALIDPARAM;
	}
	if( WAVE_FORMAT_PCM != pFormat->wFormatTag )
	{
		return DSERR_BADFORMAT;
	}

	_MixerLock();
	memcpy( &m_Format, pFormat, sizeof( m_Format ) );
	if( ( ( 44100 == pFormat->nSamplesPerSec ) || ( 48000 == pFormat->nSamplesPerSec ) ) && ( (int)pFormat->nSamplesPerSec != _nMixRate ) )
	{
		_nMixRate = (int)pFormat->nSamplesPerSec;
		bReopen = TRUE;
	}
	_MixerUnlock();

	if( bReopen )
	{
		_DeviceClose();
		_DeviceOpen();
	}

	return DS_OK;
}


HRESULT _CBuffer::SetVolume( LONG lVolume )
{
	if( ! ( m_uFlags & DSBCAPS_CTRLVOLUME ) )
	{
		return DSERR_CONTROLUNAVAIL;
	}
	if( ( lVolume < DSBVOLUME_MIN ) || ( lVolume > DSBVOLUME_MAX ) )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	m_lVolume = lVolume;
	m_fGainVolume = _VolumeToGain( lVolume );
	_MixerUnlock();

	return DS_OK;
}


// A pan to the left lowers the right channel by that many hundredths of a decibel, and a pan to
// the right lowers the left channel.
HRESULT _CBuffer::SetPan( LONG lPan )
{
	if( ! ( m_uFlags & DSBCAPS_CTRLPAN ) )
	{
		return DSERR_CONTROLUNAVAIL;
	}
	if( ( lPan < DSBPAN_LEFT ) || ( lPan > DSBPAN_RIGHT ) )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	m_lPan = lPan;
	m_fGainPanLeft = ( lPan > 0 ) ? _VolumeToGain( -lPan ) : 1.0f;
	m_fGainPanRight = ( lPan < 0 ) ? _VolumeToGain( lPan ) : 1.0f;
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer::SetFrequency( DWORD dwFrequency )
{
	if( m_bPrimary || ( ! ( m_uFlags & DSBCAPS_CTRLFREQUENCY ) ) )
	{
		return DSERR_CONTROLUNAVAIL;
	}
	if( DSBFREQUENCY_ORIGINAL == dwFrequency )
	{
		dwFrequency = m_Format.nSamplesPerSec;
	}
	if( ( dwFrequency < DSBFREQUENCY_MIN ) || ( dwFrequency > DSBFREQUENCY_MAX ) )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	m_uFrequency = dwFrequency;
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer::Restore( void )
{
	return DS_OK;
}


//
// _CBuffer3D
//

HRESULT _CBuffer3D::QueryInterface( REFIID riid, void **ppvObject )
{
	return m_pBuffer->QueryInterface( riid, ppvObject );
}


ULONG _CBuffer3D::AddRef( void )
{
	return m_pBuffer->AddRef();
}


ULONG _CBuffer3D::Release( void )
{
	return m_pBuffer->Release();
}


HRESULT _CBuffer3D::SetAllParameters( LPCDS3DBUFFER pParameters, DWORD dwApply )
{
	if( ( ! pParameters ) || ( pParameters->dwSize < sizeof( DS3DBUFFER ) ) || ( pParameters->dwMode > DS3DMODE_DISABLE ) )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	m_pBuffer->m_3D = *pParameters;
	m_pBuffer->Update3DGains();
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer3D::SetMaxDistance( D3DVALUE flMaxDistance, DWORD dwApply )
{
	_MixerLock();
	m_pBuffer->m_3D.flMaxDistance = flMaxDistance;
	m_pBuffer->Update3DGains();
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer3D::SetMinDistance( D3DVALUE flMinDistance, DWORD dwApply )
{
	_MixerLock();
	m_pBuffer->m_3D.flMinDistance = flMinDistance;
	m_pBuffer->Update3DGains();
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer3D::SetMode( DWORD dwMode, DWORD dwApply )
{
	if( dwMode > DS3DMODE_DISABLE )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	m_pBuffer->m_3D.dwMode = dwMode;
	m_pBuffer->Update3DGains();
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CBuffer3D::SetPosition( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply )
{
	_MixerLock();
	m_pBuffer->m_3D.vPosition.x = x;
	m_pBuffer->m_3D.vPosition.y = y;
	m_pBuffer->m_3D.vPosition.z = z;
	m_pBuffer->Update3DGains();
	_MixerUnlock();

	return DS_OK;
}


// The velocity is stored and has no effect, because the mixer has no Doppler shift.
HRESULT _CBuffer3D::SetVelocity( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply )
{
	_MixerLock();
	m_pBuffer->m_3D.vVelocity.x = x;
	m_pBuffer->m_3D.vVelocity.y = y;
	m_pBuffer->m_3D.vVelocity.z = z;
	_MixerUnlock();

	return DS_OK;
}


//
// _CListener
//

HRESULT _CListener::QueryInterface( REFIID riid, void **ppvObject )
{
	return m_pBuffer->QueryInterface( riid, ppvObject );
}


ULONG _CListener::AddRef( void )
{
	return m_pBuffer->AddRef();
}


ULONG _CListener::Release( void )
{
	return m_pBuffer->Release();
}


// The distance factor only scales the Doppler shift in DirectSound, so it is stored and has no
// effect here.
HRESULT _CListener::SetDistanceFactor( D3DVALUE flDistanceFactor, DWORD dwApply )
{
	if( flDistanceFactor <= 0.0f )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	_fListenerDistanceFactor = flDistanceFactor;
	_MixerUnlock();

	return DS_OK;
}


// Nothing in the game moves fast enough for a Doppler shift to be audible, and the
// buffer velocities stay at zero, so the factor is only stored.
HRESULT _CListener::SetDopplerFactor( D3DVALUE flDopplerFactor, DWORD dwApply )
{
	if( flDopplerFactor < 0.0f )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	_fListenerDoppler = flDopplerFactor;
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CListener::SetRolloffFactor( D3DVALUE flRolloffFactor, DWORD dwApply )
{
	if( flRolloffFactor < 0.0f )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	_fListenerRolloff = flRolloffFactor;
	_UpdateAll3DGains();
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CListener::SetOrientation( D3DVALUE xFront, D3DVALUE yFront, D3DVALUE zFront, D3DVALUE xTop, D3DVALUE yTop, D3DVALUE zTop, DWORD dwApply )
{
	f32 fFrontLength = sqrtf( ( xFront * xFront ) + ( yFront * yFront ) + ( zFront * zFront ) );
	f32 fTopLength = sqrtf( ( xTop * xTop ) + ( yTop * yTop ) + ( zTop * zTop ) );

	if( ( fFrontLength < 0.0001f ) || ( fTopLength < 0.0001f ) )
	{
		return DSERR_INVALIDPARAM;
	}

	_MixerLock();
	_vListenerFront.x = xFront / fFrontLength;
	_vListenerFront.y = yFront / fFrontLength;
	_vListenerFront.z = zFront / fFrontLength;
	_vListenerTop.x = xTop / fTopLength;
	_vListenerTop.y = yTop / fTopLength;
	_vListenerTop.z = zTop / fTopLength;
	_UpdateAll3DGains();
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CListener::SetPosition( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply )
{
	_MixerLock();
	_vListenerPos.x = x;
	_vListenerPos.y = y;
	_vListenerPos.z = z;
	_UpdateAll3DGains();
	_MixerUnlock();

	return DS_OK;
}


HRESULT _CListener::SetVelocity( D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD dwApply )
{
	return DS_OK;
}


HRESULT _CListener::CommitDeferredSettings( void )
{
	return DS_OK;
}


//
// _CDirectSound
//

HRESULT _CDirectSound::QueryInterface( REFIID riid, void **ppvObject )
{
	if( ! ppvObject )
	{
		return DSERR_INVALIDPARAM;
	}

	if( ( riid == IID_IUnknown ) || ( riid == IID_IDirectSound ) || ( riid == IID_IDirectSound8 ) )
	{
		*ppvObject = static_cast<IDirectSound8 *>( this );
		AddRef();
		return DS_OK;
	}

	*ppvObject = NULL;
	return DSERR_NOINTERFACE;
}


ULONG _CDirectSound::AddRef( void )
{
	return ++m_uRefs;
}


ULONG _CDirectSound::Release( void )
{
	FASSERT( m_uRefs );

	if( --m_uRefs )
	{
		return m_uRefs;
	}

	delete this;
	_DeviceRemoveUser();

	return 0;
}


HRESULT _CDirectSound::SetCooperativeLevel( HWND hWnd, DWORD dwLevel )
{
	return DS_OK;
}


HRESULT _CDirectSound::CreateSoundBuffer( LPCDSBUFFERDESC pDesc, IDirectSoundBuffer **ppBuffer, IUnknown *pUnkOuter )
{
	_CBuffer *pBuffer;
	WAVEFORMATEX Format;

	if( ( ! pDesc ) || ( ! ppBuffer ) || ( pDesc->dwSize < sizeof( DSBUFFERDESC ) ) )
	{
		return DSERR_INVALIDPARAM;
	}
	*ppBuffer = NULL;

	memset( &Format, 0, sizeof( Format ) );

	if( pDesc->dwFlags & DSBCAPS_PRIMARYBUFFER )
	{
		if( pDesc->lpwfxFormat || pDesc->dwBufferBytes )
		{
			return DSERR_INVALIDPARAM;
		}
	}
	else
	{
		if( ( ! pDesc->lpwfxFormat ) || ( pDesc->dwBufferBytes < DSBSIZE_MIN ) || ( pDesc->dwBufferBytes > DSBSIZE_MAX ) )
		{
			return DSERR_INVALIDPARAM;
		}

		// The format of a wave bank lies at any address in the bank data, so it is copied out.
		memcpy( &Format, pDesc->lpwfxFormat, sizeof( PCMWAVEFORMAT ) );

		if( ( WAVE_FORMAT_PCM != Format.wFormatTag ) ||
			( ( 1 != Format.nChannels ) && ( 2 != Format.nChannels ) ) ||
			( ( 8 != Format.wBitsPerSample ) && ( 16 != Format.wBitsPerSample ) ) ||
			( Format.nBlockAlign != ( Format.nChannels * ( Format.wBitsPerSample / 8 ) ) ) ||
			( Format.nSamplesPerSec < DSBFREQUENCY_MIN ) || ( Format.nSamplesPerSec > DSBFREQUENCY_MAX ) )
		{
			DEVPRINTF( "[ DSOUND ] Error %u: CreateSoundBuffer() does not support format tag %u, %u channels, %u bits, %u Hz.\n", __LINE__, Format.wFormatTag, Format.nChannels, Format.wBitsPerSample, Format.nSamplesPerSec );
			return DSERR_BADFORMAT;
		}
		if( pDesc->dwBufferBytes < Format.nBlockAlign )
		{
			return DSERR_INVALIDPARAM;
		}
	}

	pBuffer = new( std::nothrow ) _CBuffer;
	if( ! pBuffer )
	{
		return DSERR_OUTOFMEMORY;
	}

	pBuffer->m_uFlags = pDesc->dwFlags;
	pBuffer->m_bPrimary = ( pDesc->dwFlags & DSBCAPS_PRIMARYBUFFER ) ? TRUE : FALSE;
	pBuffer->m_Format = Format;

	if( ! pBuffer->m_bPrimary )
	{
		pBuffer->m_uFrequency = Format.nSamplesPerSec;
		pBuffer->m_uFrames = pDesc->dwBufferBytes / Format.nBlockAlign;
		pBuffer->m_uBytes = pBuffer->m_uFrames * Format.nBlockAlign;
		// The engine copies the whole wave after Lock(), also when its length is not a whole
		// number of frames, so the memory has the size that the caller asked for.
		pBuffer->m_pData = (u8 *)malloc( pDesc->dwBufferBytes > pBuffer->m_uBytes ? pDesc->dwBufferBytes : pBuffer->m_uBytes );
		if( ! pBuffer->m_pData )
		{
			delete pBuffer;
			return DSERR_OUTOFMEMORY;
		}
		memset( pBuffer->m_pData, ( 8 == Format.wBitsPerSample ) ? 0x80 : 0, pBuffer->m_uBytes );
	}

	_DeviceAddUser();

	_MixerLock();
	pBuffer->Update3DGains();
	pBuffer->m_pNext = _pBufferListHead;
	_pBufferListHead = pBuffer;
	_MixerUnlock();

	*ppBuffer = pBuffer;
	return DS_OK;
}


HRESULT DirectSoundCreate8( const GUID *pGuidDevice, LPDIRECTSOUND8 *ppDS8, IUnknown *pUnkOuter )
{
	_CDirectSound *pDirectSound;

	if( ! ppDS8 )
	{
		return DSERR_INVALIDPARAM;
	}
	*ppDS8 = NULL;

	pDirectSound = new( std::nothrow ) _CDirectSound;
	if( ! pDirectSound )
	{
		return DSERR_OUTOFMEMORY;
	}
	pDirectSound->m_uRefs = 1;

	// This creates the mixer mutex on the game thread before the audio thread or the clock thread
	// starts.
	_MixerLock();
	_MixerUnlock();
	_DeviceAddUser();

	*ppDS8 = pDirectSound;
	return DS_OK;
}
