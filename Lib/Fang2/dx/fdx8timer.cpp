//////////////////////////////////////////////////////////////////////////////////////
// fdx8timer.cpp - Fang timer module (DX8 version).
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
// 11/28/00 Ranck       Created.
//////////////////////////////////////////////////////////////////////////////////////

#include "fang.h"
#include <intrin.h>
#include "ftimer.h"
#include "fcpu.h"
#include "fvid.h"
#include "fmath.h"


#define _USE_RDTSC_INSTEAD_OF_QPC		FALSE

// CFTimer reads the performance counter on Windows, as it does on the Xbox. It read the low 32 bits of
// RDTSC before, with the RDTSC rate in its u32 frequency: on a CPU above 4.29 GHz that rate wraps and
// every reading is many times too long. The low 32 bits of the performance counter wrap after about
// 429 s at 10 MHz, so a CFTimer interval longer than that reads too short. The macOS build reads the
// performance counter through _RDTSC32(), so it keeps that path.
#if !defined(__APPLE__) || defined(MA_LINUX)
	#define _CFTIMER_USES_QPC				TRUE
#else
	#define _CFTIMER_USES_QPC				FALSE
#endif


#if !_USE_RDTSC_INSTEAD_OF_QPC
	#if _FANGDEF_PLATFORM_XB
		#include "xtl.h"
	#else
		#include "windows.h"
	#endif
#endif



u32 FTimer_nClockFrequency;
f32 FTimer_fClockPeriod;


static BOOL _bModuleInitialized;

#if _USE_RDTSC_INSTEAD_OF_QPC
	static u64 _ClockTicks;
#else
	static LARGE_INTEGER _nClockFreqLargeInt;
	static u64 _nBaseClockTicks64;

	static LARGE_INTEGER _nLastQPC;		// Last QueryPerformanceCounter value
	static DWORD _nLastGTC;				// Last GetTickCount value
#endif


static inline u32 _RDTSC32( void );
static inline u64 _RDTSC64( void );



//
//
//
BOOL ftimer_ModuleStartup( void ) 
{
	FASSERT( !_bModuleInitialized );

	if( !FCpu_IntelInfo.CPUID.CPUID1.bTimeStampCounter ) 
	{
		// No RDTSC instruction...
		DEVPRINTF( "ftimer_ModuleStartup(): RDTSC instruction is not supported by this CPU.\n" );
		return FALSE;
	}

	if( FCpu_IntelInfo.fCyclesPerSecond_RDTSC <= 0.0f ) 
	{
		// Invalid RDTSC frequency reported...
		DEVPRINTF( "ftimer_ModuleStartup(): Invalid RDTSC frequency detected (%f).\n", FCpu_IntelInfo.fCyclesPerSecond_RDTSC );
		return FALSE;
	}

	#if _USE_RDTSC_INSTEAD_OF_QPC
		// Store clock frequency & period...
		FTimer_nClockFrequency = (u32)FCpu_IntelInfo.fCyclesPerSecond_RDTSC;
		FTimer_fClockPeriod = 1.0f / (f32)FTimer_nClockFrequency;
	#else
		// Test performance counter...
		if( !QueryPerformanceCounter( &_nClockFreqLargeInt ) ) 
		{
			// No performance counter...
			DEVPRINTF( "ftimer_ModuleStartup(): The operating system does not support a performance counter.\n" );
			return FALSE;
		}

		// Get frequency of performance counter...
		if( !QueryPerformanceFrequency( &_nClockFreqLargeInt ) ) 
		{
			// No performance counter...
			DEVPRINTF( "ftimer_ModuleStartup(): The operating system does not support a performance counter.\n" );
			return FALSE;
		}

		// Test frequency...
		if( _nClockFreqLargeInt.QuadPart > 0xffffffff ) 
		{
			// Frequency too high...
			DEVPRINTF( "ftimer_ModuleStartup(): The performance counter's frequency is too high for the current Fang implementation.\n" );
			return FALSE;
		}

		// Store clock frequency & period...
		FTimer_nClockFrequency = (u32)_nClockFreqLargeInt.QuadPart;
		FTimer_fClockPeriod = 1.0f / (f32)FTimer_nClockFrequency;
	#endif

	_bModuleInitialized = TRUE;

	#if _CFTIMER_USES_QPC
		LARGE_INTEGER nTFrequency;
		QueryPerformanceFrequency( &nTFrequency );
		CFTimer::InitFrequencyAndPeriod( nTFrequency.LowPart );
	#else
		CFTimer::InitFrequencyAndPeriod( (u32)FCpu_IntelInfo.fCyclesPerSecond_RDTSC );
	#endif

	ftimer_Clock_Reset();

	return TRUE;
}


//
//
//
void ftimer_ModuleShutdown( void ) 
{
	FASSERT( _bModuleInitialized );
	_bModuleInitialized = FALSE;
}


//
//
//
void ftimer_Clock_Reset( u64 uResetVal ) 
{
	#if _USE_RDTSC_INSTEAD_OF_QPC
		_ClockTicks = _RDTSC64();
	#else
		LARGE_INTEGER nPerfCounter;

		FASSERT( _bModuleInitialized );

		QueryPerformanceCounter( &_nLastQPC );
		_nLastGTC = GetTickCount();

		nPerfCounter = _nLastQPC;
		_nBaseClockTicks64 = nPerfCounter.QuadPart - uResetVal;
	#endif
}


//
//
//
f32 ftimer_Clock_GetSeconds( void ) 
{
	#if _USE_RDTSC_INSTEAD_OF_QPC
		u64 nSample64, nDelta64;

		FASSERT( _bModuleInitialized );

		nSample64 = _RDTSC64();
		nDelta64 = nSample64 - _ClockTicks;

		return ( ((f32)nDelta64 * FTimer_fClockPeriod) );
	#else
		return ( (f32)ftimer_Clock_GetTicks() * FTimer_fClockPeriod );
	#endif
}


//
//
//
u64 ftimer_Clock_GetTicks( void ) 
{
	#if _USE_RDTSC_INSTEAD_OF_QPC
		u64 nSample64, nDelta64;

		FASSERT( _bModuleInitialized );

		nSample64 = _RDTSC64();
		nDelta64 = nSample64 - _ClockTicks;

		return nDelta64;
	#else
		LARGE_INTEGER nPerfCounter;
		DWORD nTickCount;
		f32 fDeltaQPC_Secs, fDeltaGTC_Secs, fDelta_Secs;
		u64 nDelta;
		s64 nAdjust;

		FASSERT( _bModuleInitialized );

		QueryPerformanceCounter( &nPerfCounter );
		nTickCount = GetTickCount();

		fDeltaQPC_Secs = (f32)( nPerfCounter.QuadPart - _nLastQPC.QuadPart ) * FTimer_fClockPeriod;
		fDeltaGTC_Secs = (f32)( nTickCount - _nLastGTC ) * 0.001f;

		#if 0
			//xxxxxxxxxxxx
			if( fDeltaGTC_Secs > 0.05f ) 
			{
				DEVPRINTF( "GTC %f ms\n", fDeltaGTC_Secs * 1000.0f );
			}
		#endif

		fDelta_Secs = fDeltaQPC_Secs - fDeltaGTC_Secs;

		if( fmath_Abs( fDelta_Secs ) > 0.05f ) 
		{
			nAdjust = (s64)( fDelta_Secs * (f32)FTimer_nClockFrequency );
			_nBaseClockTicks64 += nAdjust;
//DEVPRINTF( "Adjusted %i\n", (s32)nAdjust );
		}

		nDelta = nPerfCounter.QuadPart - _nBaseClockTicks64;

		_nLastQPC = nPerfCounter;
		_nLastGTC = nTickCount;

		return nDelta;
	#endif
}



//-------------------------------------------------------------------------------------------------------------------
// CFTimer:
//-------------------------------------------------------------------------------------------------------------------

u32 CFTimer::m_nTimerFrequency = 1;
f32 CFTimer::m_fTimerPeriod = 1.0f;


//
//
//
void CFTimer::Reset( void ) 
{
	FASSERT( _bModuleInitialized );

	#if _CFTIMER_USES_QPC
		LARGE_INTEGER Ticks;
		QueryPerformanceCounter( &Ticks );
		m_nTimerTicks = Ticks.LowPart;
	#else
		m_nTimerTicks = _RDTSC32();
	#endif
}


//
//
//
f32 CFTimer::SampleSeconds( BOOL bResetTimer ) 
{
	u32 nSampleLow, nDeltaLow;

	FASSERT( _bModuleInitialized );

	#if _CFTIMER_USES_QPC
		LARGE_INTEGER Ticks;
		QueryPerformanceCounter( &Ticks );
		nSampleLow = Ticks.LowPart;
	#else
		nSampleLow = _RDTSC32();
	#endif

	nDeltaLow = nSampleLow - (u32)m_nTimerTicks;

	if( bResetTimer ) 
	{
		m_nTimerTicks = nSampleLow;
	}

	return ( ((f32)nDeltaLow * m_fTimerPeriod) );
}


//
//
//
u32 CFTimer::SampleTicks( BOOL bResetTimer ) 
{
	u32 nSampleLow, nDeltaLow;

	FASSERT( _bModuleInitialized );

	#if _CFTIMER_USES_QPC
		LARGE_INTEGER Ticks;
		QueryPerformanceCounter( &Ticks );
		nSampleLow = Ticks.LowPart;
	#else
		nSampleLow = _RDTSC32();
	#endif

	nDeltaLow = nSampleLow - (u32)m_nTimerTicks;

	if( bResetTimer ) 
	{
		m_nTimerTicks = nSampleLow;
	}

	return nDeltaLow;
}


//
//
//
void CFTimer::InitFrequencyAndPeriod( u32 nFrequency ) 
{
	FASSERT( _bModuleInitialized );
	m_nTimerFrequency = nFrequency;
	m_fTimerPeriod = 1.0f / (f32)nFrequency;
}



#if defined(__APPLE__) || defined(MA_LINUX)
	// arm64 has no RDTSC instruction. The performance counter takes its place, and fdx8cpu.cpp
	// reports the frequency of that counter as the RDTSC frequency.
	static inline u32 _RDTSC32( void ) 
	{
		LARGE_INTEGER Ticks;
		QueryPerformanceCounter( &Ticks );
		return Ticks.LowPart;
	}

	static inline u64 _RDTSC64( void ) 
	{
		LARGE_INTEGER Ticks;
		QueryPerformanceCounter( &Ticks );
		return (u64)Ticks.QuadPart;
	}
#elif !FANG_PLATFORM_XB
	// Executes the CPU RDTSC instruction and returns the 32-bit low result.
	static inline u32 _RDTSC32( void ) 
	{
		u32 nLow;

		// Was MSVC asm saving/restoring eax/edx around RDTSC and keeping
		// only the low half; (u32)__rdtsc() is exactly equivalent.
		nLow = (u32)__rdtsc();

		return nLow;
	}

	// Executes the CPU RDTSC instruction and returns the 64-bit result.
	static inline u64 _RDTSC64( void ) 
	{
		u32 nLow, nHigh;

		// Was MSVC asm capturing both halves of RDTSC into nLow/nHigh;
		// the 64-bit __rdtsc() intrinsic returns the same value directly.
		{
			const u64 nTicks = __rdtsc();
			nLow  = (u32)(nTicks & 0xffffffffu);
			nHigh = (u32)(nTicks >> 32);
		}

		return (u64)nLow + ( ((u64)(nHigh)) << 32 );
	}
#endif
