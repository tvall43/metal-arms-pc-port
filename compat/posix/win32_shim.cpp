//////////////////////////////////////////////////////////////////////////////////////
// win32_shim.cpp - The kernel32 functions that the engine and the game call, for the macOS build.
//
// compat/macos/windows.h declares the functions. MessageBoxA, GetAsyncKeyState and
// GetKeyState are not in this file.
//////////////////////////////////////////////////////////////////////////////////////

#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <limits.h>
#if defined(__APPLE__)
	#include <copyfile.h>
#endif
#include <sys/stat.h>
#include <sys/mman.h>
#if defined(__APPLE__)
	#include <sys/sysctl.h>
#else
	#include <sys/sysinfo.h>
	#include <sys/utsname.h>
#endif
#include <sys/time.h>
#if defined(__APPLE__)
	#include <mach/mach.h>
#endif
#if defined(__APPLE__)
	#include <mach-o/dyld.h>
#endif

#include "fang.h"
#include <windows.h>


//////////////////////////////////////////////////////////////////////////////////////
// External Dependencies:
//////////////////////////////////////////////////////////////////////////////////////

// Returns memory inside the 4 GB address window that the engine can store in a 32-bit pointer.
extern "C" void *ma_window_Alloc( size_t nBytes, size_t nAlign );


//////////////////////////////////////////////////////////////////////////////////////
// Local Definitions:
//////////////////////////////////////////////////////////////////////////////////////

#define _MAX_HANDLES				4096
#define _PATH_BYTES					1024
#define _MAX_WAIT_OBJECTS			64
#define _MIN_THREAD_STACK_BYTES		( 1024 * 1024 )
#define _COUNTER_TICKS_PER_SECOND	10000000		// The performance counter counts units of 100 ns
#define _FILETIME_UNIX_EPOCH		116444736000000000ull	// 1970-01-01 in units of 100 ns since 1601-01-01
#define _PSEUDO_THREAD_HANDLE		( (HANDLE)(intptr_t)-2 )
#define _MODULE_HANDLE				( (HMODULE)(uintptr_t)0x00400000 )

typedef enum {
	_HANDLE_ANY = 0,
	_HANDLE_FILE,
	_HANDLE_THREAD,
	_HANDLE_EVENT,
	_HANDLE_MUTEX,
	_HANDLE_SEMAPHORE,
	_HANDLE_FIND
} _HandleType_e;

// A thread stack. It goes back on a free list after the thread has ended, and the next thread uses it again.
typedef struct _Stack_s {
	struct _Stack_s *pNext;
	pthread_t Thread;
	void *pMemory;
	size_t nBytes;
} _Stack_t;

// Every HANDLE that this file returns names one of these. The HANDLE value is a small number
// made from the slot index, so it is still valid after the engine has stored it in 32 bits.
typedef struct {
	_HandleType_e nType;
	s32 nRefCount;

	// _HANDLE_FILE
	int nFd;
	DWORD nAccess;
	DWORD nShare;
	dev_t nDevice;
	ino_t nInode;

	// _HANDLE_THREAD
	LPTHREAD_START_ROUTINE pFcnThread;
	LPVOID pThreadParam;
	_Stack_t *pStack;
	DWORD nThreadId;
	DWORD nExitCode;
	DWORD nTerminateCode;
	int nPriority;
	volatile BOOL bTerminate;
	BOOL bSuspended;
	BOOL bFinished;

	// _HANDLE_EVENT
	BOOL bManualReset;
	BOOL bSignaled;

	// _HANDLE_MUTEX
	DWORD nOwnerThreadId;
	u32 nLockCount;

	// _HANDLE_SEMAPHORE
	LONG nCount;
	LONG nMaxCount;

	// _HANDLE_FIND
	char *pszFindDir;
	char (*paszFindNames)[ MAX_PATH ];
	u32 nFindCount;
	u32 nFindNext;
} _Handle_t;

// A completion routine of ReadFileEx that waits for the next alertable wait of its thread.
typedef struct _Apc_s {
	struct _Apc_s *pNext;
	LPOVERLAPPED_COMPLETION_ROUTINE pFcn;
	DWORD nError;
	DWORD nBytes;
	LPOVERLAPPED pOverlapped;
} _Apc_t;


//////////////////////////////////////////////////////////////////////////////////////
// Local Variables:
//////////////////////////////////////////////////////////////////////////////////////

// _Lock guards the handle table, the state of every waitable object and the stack lists.
// Every change of a waitable object wakes all waiting threads through _Cond.
static pthread_mutex_t _Lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t _Cond = PTHREAD_COND_INITIALIZER;
static _Handle_t *_apHandles[ _MAX_HANDLES ];
static u32 _nNextSlot;
static DWORD _nNextThreadId = 1;
static _Stack_t *_pEndedStacks;
static _Stack_t *_pFreeStacks;

static __thread DWORD _nLastError;
static __thread DWORD _nThisThreadId;
static __thread _Handle_t *_pThisThread;
static __thread _Apc_t *_pApcHead;
static __thread _Apc_t *_pApcTail;

static u64 _nStartNanoseconds;
static char _szExePath[ _PATH_BYTES ];

static const u16 _anCodePage1252[ 32 ] = {
	0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
	0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
};


//////////////////////////////////////////////////////////////////////////////////////
// Local Functions:
//////////////////////////////////////////////////////////////////////////////////////

static void _ThreadFinish( _Handle_t *pThread, DWORD nExitCode );
static void _MakeAbsolute( char *pszDest, size_t nDestBytes, const char *pszPosixPath );
static void _ShimStartup( void );


//////////////////////////////////////////////////////////////////////////////////////
// Errors:
//////////////////////////////////////////////////////////////////////////////////////

DWORD GetLastError( void ) {
	return _nLastError;
}

void SetLastError( DWORD nError ) {
	_nLastError = nError;
}

// Sets the Win32 error that matches errno.
static void _SetErrorFromErrno( void ) {
	DWORD nError;

	switch( errno ) {
	case ENOENT:		nError = ERROR_FILE_NOT_FOUND;		break;
	case ENOTDIR:		nError = ERROR_PATH_NOT_FOUND;		break;
	case EACCES:
	case EPERM:
	case EROFS:
	case EISDIR:		nError = ERROR_ACCESS_DENIED;		break;
	case EEXIST:		nError = ERROR_ALREADY_EXISTS;		break;
	case ENOTEMPTY:		nError = ERROR_DIR_NOT_EMPTY;		break;
	case ENOSPC:		nError = ERROR_DISK_FULL;			break;
	case ENOMEM:		nError = ERROR_NOT_ENOUGH_MEMORY;	break;
	case EBADF:			nError = ERROR_INVALID_HANDLE;		break;
	case EINVAL:		nError = ERROR_INVALID_PARAMETER;	break;
	default:			nError = ERROR_GEN_FAILURE;			break;
	}

	_nLastError = nError;
}


//////////////////////////////////////////////////////////////////////////////////////
// Time:
//////////////////////////////////////////////////////////////////////////////////////

static inline u64 _Nanoseconds( void ) {
#if defined(__APPLE__)
	return clock_gettime_nsec_np( CLOCK_UPTIME_RAW );
#else
	struct timespec Time;

	clock_gettime( CLOCK_MONOTONIC, &Time );
	return (u64)Time.tv_sec * 1000000000ull + (u64)Time.tv_nsec;
#endif
}

// Returns the time since the program started, so that the 32-bit millisecond counters start near zero.
static u64 _NanosecondsSinceStart( void ) {
	if( !_nStartNanoseconds ) {
		_nStartNanoseconds = _Nanoseconds();
	}
	return _Nanoseconds() - _nStartNanoseconds;
}

DWORD timeGetTime( void ) {
	return (DWORD)( _NanosecondsSinceStart() / 1000000ull );
}

DWORD GetTickCount( void ) {
	return (DWORD)( _NanosecondsSinceStart() / 1000000ull );
}

BOOL QueryPerformanceCounter( LARGE_INTEGER *pCount ) {
	pCount->QuadPart = (LONGLONG)( _NanosecondsSinceStart() / ( 1000000000ull / _COUNTER_TICKS_PER_SECOND ) );
	return TRUE;
}

BOOL QueryPerformanceFrequency( LARGE_INTEGER *pFrequency ) {
	pFrequency->QuadPart = _COUNTER_TICKS_PER_SECOND;
	return TRUE;
}

static void _TimespecToFileTime( const struct timespec *pTime, FILETIME *pFileTime ) {
	u64 nTicks = (u64)( (s64)pTime->tv_sec * 10000000ll + (s64)( pTime->tv_nsec / 100 ) ) + _FILETIME_UNIX_EPOCH;

	pFileTime->dwLowDateTime = (DWORD)nTicks;
	pFileTime->dwHighDateTime = (DWORD)( nTicks >> 32 );
}

static inline u64 _FileTimeTicks( const FILETIME *pFileTime ) {
	return ( (u64)pFileTime->dwHighDateTime << 32 ) | pFileTime->dwLowDateTime;
}

static time_t _FileTimeToUnix( const FILETIME *pFileTime ) {
	return (time_t)( ( (s64)_FileTimeTicks( pFileTime ) - (s64)_FILETIME_UNIX_EPOCH ) / 10000000ll );
}

static void _TmToSystemTime( const struct tm *pTm, u32 nMilliseconds, SYSTEMTIME *pTime ) {
	pTime->wYear = (WORD)( pTm->tm_year + 1900 );
	pTime->wMonth = (WORD)( pTm->tm_mon + 1 );
	pTime->wDayOfWeek = (WORD)pTm->tm_wday;
	pTime->wDay = (WORD)pTm->tm_mday;
	pTime->wHour = (WORD)pTm->tm_hour;
	pTime->wMinute = (WORD)pTm->tm_min;
	pTime->wSecond = (WORD)pTm->tm_sec;
	pTime->wMilliseconds = (WORD)nMilliseconds;
}

void GetLocalTime( SYSTEMTIME *pTime ) {
	struct timeval Now;
	struct tm Tm;
	time_t nSeconds;

	gettimeofday( &Now, NULL );
	nSeconds = Now.tv_sec;
	localtime_r( &nSeconds, &Tm );
	_TmToSystemTime( &Tm, (u32)( Now.tv_usec / 1000 ), pTime );
}

void GetSystemTime( SYSTEMTIME *pTime ) {
	struct timeval Now;
	struct tm Tm;
	time_t nSeconds;

	gettimeofday( &Now, NULL );
	nSeconds = Now.tv_sec;
	gmtime_r( &nSeconds, &Tm );
	_TmToSystemTime( &Tm, (u32)( Now.tv_usec / 1000 ), pTime );
}

void GetSystemTimeAsFileTime( FILETIME *pTime ) {
	struct timespec Now;

	clock_gettime( CLOCK_REALTIME, &Now );
	_TimespecToFileTime( &Now, pTime );
}

BOOL FileTimeToSystemTime( const FILETIME *pFileTime, SYSTEMTIME *pSystemTime ) {
	u64 nTicks = _FileTimeTicks( pFileTime );
	s64 nRelative = (s64)nTicks - (s64)_FILETIME_UNIX_EPOCH;
	s64 nSeconds = nRelative / 10000000ll;
	s64 nRemainder = nRelative % 10000000ll;
	struct tm Tm;
	time_t nTime;

	if( nTicks & 0x8000000000000000ull ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}
	if( nRemainder < 0 ) {
		nRemainder += 10000000ll;
		nSeconds--;
	}

	nTime = (time_t)nSeconds;
	gmtime_r( &nTime, &Tm );
	_TmToSystemTime( &Tm, (u32)( nRemainder / 10000ll ), pSystemTime );
	return TRUE;
}

BOOL SystemTimeToFileTime( const SYSTEMTIME *pSystemTime, FILETIME *pFileTime ) {
	struct tm Tm;
	struct timespec Time;

	if( pSystemTime->wMonth < 1 || pSystemTime->wMonth > 12 || pSystemTime->wDay < 1 || pSystemTime->wDay > 31
		|| pSystemTime->wHour > 23 || pSystemTime->wMinute > 59 || pSystemTime->wSecond > 59 || pSystemTime->wMilliseconds > 999
		|| pSystemTime->wYear < 1601 ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}

	memset( &Tm, 0, sizeof( Tm ) );
	Tm.tm_year = pSystemTime->wYear - 1900;
	Tm.tm_mon = pSystemTime->wMonth - 1;
	Tm.tm_mday = pSystemTime->wDay;
	Tm.tm_hour = pSystemTime->wHour;
	Tm.tm_min = pSystemTime->wMinute;
	Tm.tm_sec = pSystemTime->wSecond;

	Time.tv_sec = timegm( &Tm );
	Time.tv_nsec = (long)pSystemTime->wMilliseconds * 1000000l;
	_TimespecToFileTime( &Time, pFileTime );
	return TRUE;
}

BOOL FileTimeToLocalFileTime( const FILETIME *pIn, FILETIME *pOut ) {
	time_t nTime = _FileTimeToUnix( pIn );
	struct tm Tm;
	u64 nTicks;

	localtime_r( &nTime, &Tm );
	nTicks = (u64)( (s64)_FileTimeTicks( pIn ) + (s64)Tm.tm_gmtoff * 10000000ll );
	pOut->dwLowDateTime = (DWORD)nTicks;
	pOut->dwHighDateTime = (DWORD)( nTicks >> 32 );
	return TRUE;
}

LONG CompareFileTime( const FILETIME *a, const FILETIME *b ) {
	u64 nA = _FileTimeTicks( a );
	u64 nB = _FileTimeTicks( b );

	return ( nA < nB ) ? -1 : ( ( nA > nB ) ? 1 : 0 );
}


//////////////////////////////////////////////////////////////////////////////////////
// Handles:
//////////////////////////////////////////////////////////////////////////////////////

static inline HANDLE _SlotToHandle( u32 nSlot ) {
	return (HANDLE)(uintptr_t)( ( nSlot + 1 ) << 2 );
}

// Makes a handle of the given type with one reference per nRefCount. Returns NULL when the table is full.
static HANDLE _HandleAlloc( _HandleType_e nType, s32 nRefCount, _Handle_t **ppHandle ) {
	_Handle_t *pHandle = (_Handle_t *)calloc( 1, sizeof( _Handle_t ) );
	u32 i, nSlot;

	*ppHandle = NULL;
	if( !pHandle ) {
		SetLastError( ERROR_NOT_ENOUGH_MEMORY );
		return NULL;
	}
	pHandle->nType = nType;
	pHandle->nRefCount = nRefCount;
	pHandle->nFd = -1;

	pthread_mutex_lock( &_Lock );
	for( i = 0; i < _MAX_HANDLES; i++ ) {
		// The search starts after the newest handle, so that the value of a closed handle is not used again at once.
		nSlot = ( _nNextSlot + i ) % _MAX_HANDLES;
		if( !_apHandles[ nSlot ] ) {
			_apHandles[ nSlot ] = pHandle;
			_nNextSlot = nSlot + 1;
			pthread_mutex_unlock( &_Lock );
			*ppHandle = pHandle;
			return _SlotToHandle( nSlot );
		}
	}
	pthread_mutex_unlock( &_Lock );

	// DEVPRINTF can open a file, so this line goes to stderr and cannot call itself.
	fprintf( stderr, "win32_shim: all %d handles are in use.\n", _MAX_HANDLES );
	free( pHandle );
	SetLastError( ERROR_NOT_ENOUGH_MEMORY );
	return NULL;
}

// Returns the object of a handle, or NULL with ERROR_INVALID_HANDLE when the handle is not of the given type.
static _Handle_t *_HandleGet( HANDLE hObject, _HandleType_e nType ) {
	uintptr_t nValue = (uintptr_t)hObject;
	_Handle_t *pHandle = NULL;

	if( nValue && !( nValue & 3 ) && ( nValue >> 2 ) <= _MAX_HANDLES ) {
		pHandle = _apHandles[ ( nValue >> 2 ) - 1 ];
	}
	if( !pHandle || ( nType != _HANDLE_ANY && pHandle->nType != nType ) ) {
		SetLastError( ERROR_INVALID_HANDLE );
		return NULL;
	}
	return pHandle;
}

// Drops one reference, and frees the object with the last one.
static void _HandleRelease( _Handle_t *pHandle ) {
	s32 nRefCount;

	pthread_mutex_lock( &_Lock );
	nRefCount = --pHandle->nRefCount;
	pthread_mutex_unlock( &_Lock );

	if( nRefCount > 0 ) {
		return;
	}
	if( pHandle->nFd >= 0 ) {
		close( pHandle->nFd );
	}
	free( pHandle->pszFindDir );
	free( pHandle->paszFindNames );
	free( pHandle );
}

BOOL CloseHandle( HANDLE hObject ) {
	uintptr_t nValue = (uintptr_t)hObject;
	_Handle_t *pHandle;

	if( hObject == _PSEUDO_THREAD_HANDLE ) {
		return TRUE;
	}

	pthread_mutex_lock( &_Lock );
	pHandle = NULL;
	if( nValue && !( nValue & 3 ) && ( nValue >> 2 ) <= _MAX_HANDLES ) {
		pHandle = _apHandles[ ( nValue >> 2 ) - 1 ];
		_apHandles[ ( nValue >> 2 ) - 1 ] = NULL;
	}
	pthread_mutex_unlock( &_Lock );

	if( !pHandle ) {
		SetLastError( ERROR_INVALID_HANDLE );
		return FALSE;
	}

	// A running thread holds a second reference to its own object, so the object stays until the thread ends.
	_HandleRelease( pHandle );
	return TRUE;
}


//////////////////////////////////////////////////////////////////////////////////////
// Threads and waits:
//////////////////////////////////////////////////////////////////////////////////////

static DWORD _ThisThreadId( void ) {
	if( !_nThisThreadId ) {
		pthread_mutex_lock( &_Lock );
		_nThisThreadId = _nNextThreadId++;
		pthread_mutex_unlock( &_Lock );
	}
	return _nThisThreadId;
}

// Runs the completion routines that ReadFileEx queued on this thread. Returns TRUE when it ran one.
static BOOL _RunApcs( void ) {
	if( !_pApcHead ) {
		return FALSE;
	}

	while( _pApcHead ) {
		_Apc_t *pApc = _pApcHead;

		_pApcHead = pApc->pNext;
		if( !_pApcHead ) {
			_pApcTail = NULL;
		}
		pApc->pFcn( pApc->nError, pApc->nBytes, pApc->pOverlapped );
		free( pApc );
	}
	return TRUE;
}

// Ends the calling thread when another thread has called TerminateThread() for it. The caller must not hold _Lock.
static void _ExitIfTerminated( void ) {
	if( _pThisThread && _pThisThread->bTerminate ) {
		_ThreadFinish( _pThisThread, _pThisThread->nTerminateCode );
		pthread_exit( NULL );
	}
}

static BOOL _IsSignaled( const _Handle_t *pHandle, DWORD nThreadId ) {
	switch( pHandle->nType ) {
	case _HANDLE_FILE:			return TRUE;
	case _HANDLE_THREAD:		return pHandle->bFinished;
	case _HANDLE_EVENT:			return pHandle->bSignaled;
	case _HANDLE_MUTEX:			return ( pHandle->nLockCount == 0 ) || ( pHandle->nOwnerThreadId == nThreadId );
	case _HANDLE_SEMAPHORE:		return pHandle->nCount > 0;
	default:					return FALSE;
	}
}

// Takes what a successful wait takes from the object.
static void _Acquire( _Handle_t *pHandle, DWORD nThreadId ) {
	switch( pHandle->nType ) {
	case _HANDLE_EVENT:
		if( !pHandle->bManualReset ) {
			pHandle->bSignaled = FALSE;
		}
		break;

	case _HANDLE_MUTEX:
		pHandle->nOwnerThreadId = nThreadId;
		pHandle->nLockCount++;
		break;

	case _HANDLE_SEMAPHORE:
		pHandle->nCount--;
		break;

	default:
		break;
	}
}

static DWORD _Wait( u32 nCount, _Handle_t **apHandles, BOOL bWaitAll, DWORD nMilliseconds, BOOL bAlertable ) {
	DWORD nThreadId = _ThisThreadId();
	u64 nDeadline = _Nanoseconds() + (u64)nMilliseconds * 1000000ull;
	u32 i;

	if( bAlertable && _RunApcs() ) {
		return WAIT_IO_COMPLETION;
	}

	pthread_mutex_lock( &_Lock );
	for( ;; ) {
		if( _pThisThread && _pThisThread->bTerminate ) {
			pthread_mutex_unlock( &_Lock );
			_ExitIfTerminated();
		}

		if( bWaitAll ) {
			for( i = 0; i < nCount && _IsSignaled( apHandles[ i ], nThreadId ); i++ ) {
			}
			if( i == nCount ) {
				for( i = 0; i < nCount; i++ ) {
					_Acquire( apHandles[ i ], nThreadId );
				}
				pthread_mutex_unlock( &_Lock );
				return WAIT_OBJECT_0;
			}
		} else {
			for( i = 0; i < nCount; i++ ) {
				if( _IsSignaled( apHandles[ i ], nThreadId ) ) {
					_Acquire( apHandles[ i ], nThreadId );
					pthread_mutex_unlock( &_Lock );
					return WAIT_OBJECT_0 + i;
				}
			}
		}

		if( nMilliseconds == INFINITE ) {
			pthread_cond_wait( &_Cond, &_Lock );
		} else {
			u64 nNow = _Nanoseconds();
			struct timespec Remain;

			if( nNow >= nDeadline ) {
				pthread_mutex_unlock( &_Lock );
				return WAIT_TIMEOUT;
			}
			Remain.tv_sec = (time_t)( ( nDeadline - nNow ) / 1000000000ull );
			Remain.tv_nsec = (long)( ( nDeadline - nNow ) % 1000000000ull );
#if defined(__APPLE__)
			pthread_cond_timedwait_relative_np( &_Cond, &_Lock, &Remain );
#else
			// glibc has only the absolute wait. The deadline is an absolute
			// nanosecond count of the same clock, and its epoch is the program
			// start, so the Unix epoch offset is added here once.
			{
				static u64 nEpochOffset = 0;

				if( !nEpochOffset ) {
					struct timespec Now;

					clock_gettime( CLOCK_MONOTONIC, &Now );
					nEpochOffset = (u64)Now.tv_sec * 1000000000ull + (u64)Now.tv_nsec - _Nanoseconds();
				}
				Remain.tv_sec += (time_t)( nEpochOffset / 1000000000ull );
				Remain.tv_nsec += (long)( nEpochOffset % 1000000000ull );
				if( Remain.tv_nsec >= 1000000000L ) {
					Remain.tv_sec += 1;
					Remain.tv_nsec -= 1000000000L;
				}
				pthread_cond_timedwait( &_Cond, &_Lock, &Remain );
			}
#endif
		}
	}
}

DWORD WaitForSingleObjectEx( HANDLE hObject, DWORD nMilliseconds, BOOL bAlertable ) {
	_Handle_t *pHandle = _HandleGet( hObject, _HANDLE_ANY );

	if( !pHandle || pHandle->nType == _HANDLE_FIND ) {
		SetLastError( ERROR_INVALID_HANDLE );
		return WAIT_FAILED;
	}
	return _Wait( 1, &pHandle, FALSE, nMilliseconds, bAlertable );
}

DWORD WaitForSingleObject( HANDLE hObject, DWORD nMilliseconds ) {
	return WaitForSingleObjectEx( hObject, nMilliseconds, FALSE );
}

DWORD WaitForMultipleObjects( DWORD nCount, const HANDLE *pHandles, BOOL bWaitAll, DWORD nMilliseconds ) {
	_Handle_t *apHandles[ _MAX_WAIT_OBJECTS ];
	u32 i;

	if( !nCount || nCount > _MAX_WAIT_OBJECTS ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return WAIT_FAILED;
	}
	for( i = 0; i < nCount; i++ ) {
		apHandles[ i ] = _HandleGet( pHandles[ i ], _HANDLE_ANY );
		if( !apHandles[ i ] || apHandles[ i ]->nType == _HANDLE_FIND ) {
			SetLastError( ERROR_INVALID_HANDLE );
			return WAIT_FAILED;
		}
	}
	return _Wait( nCount, apHandles, bWaitAll, nMilliseconds, FALSE );
}

DWORD SleepEx( DWORD nMilliseconds, BOOL bAlertable ) {
	if( bAlertable && _RunApcs() ) {
		return WAIT_IO_COMPLETION;
	}
	_ExitIfTerminated();

	if( nMilliseconds == 0 ) {
		sched_yield();
	} else if( nMilliseconds == INFINITE ) {
		for( ;; ) {
			usleep( 100000 );
			_ExitIfTerminated();
		}
	} else {
		struct timespec Remain;

		Remain.tv_sec = (time_t)( nMilliseconds / 1000 );
		Remain.tv_nsec = (long)( nMilliseconds % 1000 ) * 1000000l;
		while( nanosleep( &Remain, &Remain ) != 0 && errno == EINTR ) {
		}
	}

	_ExitIfTerminated();
	return 0;
}

void Sleep( DWORD nMilliseconds ) {
	SleepEx( nMilliseconds, FALSE );
}

// Marks the thread as ended, wakes the threads that wait for it and gives its stack back.
static void _ThreadFinish( _Handle_t *pThread, DWORD nExitCode ) {
	pthread_mutex_lock( &_Lock );
	pThread->nExitCode = nExitCode;
	pThread->bFinished = TRUE;
	pThread->pStack->pNext = _pEndedStacks;
	_pEndedStacks = pThread->pStack;
	pthread_cond_broadcast( &_Cond );
	pthread_mutex_unlock( &_Lock );

	_pThisThread = NULL;
	_HandleRelease( pThread );
}

static void *_ThreadMain( void *pArg ) {
	_Handle_t *pThread = (_Handle_t *)pArg;
	BOOL bTerminate;

	_pThisThread = pThread;
	_nThisThreadId = pThread->nThreadId;

	// Another thread can join this one before pthread_create() has stored the thread in the stack record, so the thread stores itself.
	pThread->pStack->Thread = pthread_self();

	pthread_mutex_lock( &_Lock );
	while( pThread->bSuspended && !pThread->bTerminate ) {
		pthread_cond_wait( &_Cond, &_Lock );
	}
	bTerminate = pThread->bTerminate;
	pthread_mutex_unlock( &_Lock );

	_ThreadFinish( pThread, bTerminate ? pThread->nTerminateCode : pThread->pFcnThread( pThread->pThreadParam ) );
	return NULL;
}

// Returns a stack of at least nBytes. It uses the stack of an ended thread again when one is large enough.
static _Stack_t *_StackAlloc( size_t nBytes ) {
	_Stack_t *pEnded, *pStack, **ppLink;

	pthread_mutex_lock( &_Lock );
	pEnded = _pEndedStacks;
	_pEndedStacks = NULL;
	pthread_mutex_unlock( &_Lock );

	// An ended thread can still be on its stack for a moment, so the stack is free only after the join.
	while( pEnded ) {
		pStack = pEnded;
		pEnded = pEnded->pNext;
		pthread_join( pStack->Thread, NULL );

		pthread_mutex_lock( &_Lock );
		pStack->pNext = _pFreeStacks;
		_pFreeStacks = pStack;
		pthread_mutex_unlock( &_Lock );
	}

	pthread_mutex_lock( &_Lock );
	for( ppLink = &_pFreeStacks; *ppLink; ppLink = &( *ppLink )->pNext ) {
		if( ( *ppLink )->nBytes >= nBytes ) {
			pStack = *ppLink;
			*ppLink = pStack->pNext;
			pthread_mutex_unlock( &_Lock );
			return pStack;
		}
	}
	pthread_mutex_unlock( &_Lock );

	pStack = (_Stack_t *)calloc( 1, sizeof( _Stack_t ) );
	if( !pStack ) {
		return NULL;
	}
	pStack->nBytes = nBytes;
	pStack->pMemory = ma_window_Alloc( nBytes, (size_t)getpagesize() );
	if( !pStack->pMemory ) {
		free( pStack );
		return NULL;
	}
	return pStack;
}

HANDLE CreateThread( LPSECURITY_ATTRIBUTES pSecurity, SIZE_T nStack, LPTHREAD_START_ROUTINE pFcn, LPVOID pParam, DWORD nFlags, LPDWORD pnThreadId ) {
	size_t nPageBytes = (size_t)getpagesize();
	size_t nStackBytes = ( nStack > _MIN_THREAD_STACK_BYTES ) ? nStack : _MIN_THREAD_STACK_BYTES;
	pthread_attr_t Attr;
	_Handle_t *pThread;
	_Stack_t *pStack;
	HANDLE hThread;
	int nError;

	// Windows reserves 1 MB of stack unless the caller asks for more, so a smaller request also gets 1 MB.
	nStackBytes = ( nStackBytes + nPageBytes - 1 ) & ~( nPageBytes - 1 );

	pStack = _StackAlloc( nStackBytes );
	if( !pStack ) {
		DEVPRINTF( "CreateThread(): Could not allocate a stack of %u bytes.\n", (u32)nStackBytes );
		SetLastError( ERROR_NOT_ENOUGH_MEMORY );
		return NULL;
	}

	// The second reference belongs to the thread itself.
	hThread = _HandleAlloc( _HANDLE_THREAD, 2, &pThread );
	if( !hThread ) {
		pthread_mutex_lock( &_Lock );
		pStack->pNext = _pFreeStacks;
		_pFreeStacks = pStack;
		pthread_mutex_unlock( &_Lock );
		return NULL;
	}

	pthread_mutex_lock( &_Lock );
	pThread->pFcnThread = pFcn;
	pThread->pThreadParam = pParam;
	pThread->pStack = pStack;
	pThread->nThreadId = _nNextThreadId++;
	pThread->nExitCode = STILL_ACTIVE;
	pThread->nPriority = THREAD_PRIORITY_NORMAL;
	pThread->bSuspended = ( nFlags & CREATE_SUSPENDED ) ? TRUE : FALSE;
	pthread_mutex_unlock( &_Lock );

	if( pnThreadId ) {
		*pnThreadId = pThread->nThreadId;
	}

	pthread_attr_init( &Attr );
	pthread_attr_setstack( &Attr, pStack->pMemory, pStack->nBytes );
	nError = pthread_create( &pStack->Thread, &Attr, _ThreadMain, pThread );
	pthread_attr_destroy( &Attr );

	if( nError ) {
		DEVPRINTF( "CreateThread(): pthread_create() failed with error %d.\n", nError );
		pthread_mutex_lock( &_Lock );
		pStack->pNext = _pFreeStacks;
		_pFreeStacks = pStack;
		pthread_mutex_unlock( &_Lock );
		_HandleRelease( pThread );
		CloseHandle( hThread );
		SetLastError( ERROR_NOT_ENOUGH_MEMORY );
		return NULL;
	}

	return hThread;
}

DWORD ResumeThread( HANDLE hThread ) {
	_Handle_t *pThread = _HandleGet( hThread, _HANDLE_THREAD );
	DWORD nPreviousCount;

	if( !pThread ) {
		return (DWORD)-1;
	}

	pthread_mutex_lock( &_Lock );
	nPreviousCount = pThread->bSuspended ? 1 : 0;
	pThread->bSuspended = FALSE;
	pthread_cond_broadcast( &_Cond );
	pthread_mutex_unlock( &_Lock );

	return nPreviousCount;
}

BOOL SetThreadPriority( HANDLE hThread, int nPriority ) {
	_Handle_t *pThread;

	if( hThread == _PSEUDO_THREAD_HANDLE ) {
		pThread = _pThisThread;
	} else {
		pThread = _HandleGet( hThread, _HANDLE_THREAD );
		if( !pThread ) {
			return FALSE;
		}
	}

	// The priority is stored for GetThreadPriority() and has no effect on the scheduler.
	if( pThread ) {
		pThread->nPriority = nPriority;
	}
	return TRUE;
}

int GetThreadPriority( HANDLE hThread ) {
	_Handle_t *pThread;

	if( hThread == _PSEUDO_THREAD_HANDLE ) {
		return _pThisThread ? _pThisThread->nPriority : THREAD_PRIORITY_NORMAL;
	}
	pThread = _HandleGet( hThread, _HANDLE_THREAD );
	return pThread ? pThread->nPriority : THREAD_PRIORITY_ERROR_RETURN;
}

HANDLE GetCurrentThread( void ) {
	return _PSEUDO_THREAD_HANDLE;
}

DWORD GetCurrentThreadId( void ) {
	return _ThisThreadId();
}

DWORD GetCurrentProcessId( void ) {
	return (DWORD)getpid();
}

BOOL GetExitCodeThread( HANDLE hThread, LPDWORD pnCode ) {
	_Handle_t *pThread = _HandleGet( hThread, _HANDLE_THREAD );

	if( !pThread ) {
		return FALSE;
	}

	pthread_mutex_lock( &_Lock );
	*pnCode = pThread->bFinished ? pThread->nExitCode : STILL_ACTIVE;
	pthread_mutex_unlock( &_Lock );
	return TRUE;
}

// pthreads cannot stop a thread safely at an arbitrary instruction. The thread ends when it next
// waits or sleeps in this file, and a thread that never does so keeps running.
BOOL TerminateThread( HANDLE hThread, DWORD nCode ) {
	_Handle_t *pThread = _HandleGet( hThread, _HANDLE_THREAD );

	if( !pThread ) {
		return FALSE;
	}

	pthread_mutex_lock( &_Lock );
	pThread->nTerminateCode = nCode;
	pThread->bTerminate = TRUE;
	pthread_cond_broadcast( &_Cond );
	pthread_mutex_unlock( &_Lock );
	return TRUE;
}

HANDLE CreateEventA( LPSECURITY_ATTRIBUTES pSecurity, BOOL bManualReset, BOOL bInitialState, LPCSTR pszName ) {
	_Handle_t *pEvent;
	HANDLE hEvent = _HandleAlloc( _HANDLE_EVENT, 1, &pEvent );

	if( hEvent ) {
		pEvent->bManualReset = bManualReset;
		pEvent->bSignaled = bInitialState;
	}
	return hEvent;
}

BOOL SetEvent( HANDLE hEvent ) {
	_Handle_t *pEvent = _HandleGet( hEvent, _HANDLE_EVENT );

	if( !pEvent ) {
		return FALSE;
	}

	pthread_mutex_lock( &_Lock );
	pEvent->bSignaled = TRUE;
	pthread_cond_broadcast( &_Cond );
	pthread_mutex_unlock( &_Lock );
	return TRUE;
}

BOOL ResetEvent( HANDLE hEvent ) {
	_Handle_t *pEvent = _HandleGet( hEvent, _HANDLE_EVENT );

	if( !pEvent ) {
		return FALSE;
	}

	pthread_mutex_lock( &_Lock );
	pEvent->bSignaled = FALSE;
	pthread_mutex_unlock( &_Lock );
	return TRUE;
}

HANDLE CreateMutexA( LPSECURITY_ATTRIBUTES pSecurity, BOOL bInitialOwner, LPCSTR pszName ) {
	DWORD nThreadId = _ThisThreadId();
	_Handle_t *pMutex;
	HANDLE hMutex = _HandleAlloc( _HANDLE_MUTEX, 1, &pMutex );

	if( hMutex && bInitialOwner ) {
		pMutex->nOwnerThreadId = nThreadId;
		pMutex->nLockCount = 1;
	}
	return hMutex;
}

BOOL ReleaseMutex( HANDLE hMutex ) {
	DWORD nThreadId = _ThisThreadId();
	_Handle_t *pMutex = _HandleGet( hMutex, _HANDLE_MUTEX );

	if( !pMutex ) {
		return FALSE;
	}

	pthread_mutex_lock( &_Lock );
	if( !pMutex->nLockCount || pMutex->nOwnerThreadId != nThreadId ) {
		pthread_mutex_unlock( &_Lock );
		SetLastError( ERROR_NOT_OWNER );
		return FALSE;
	}
	if( --pMutex->nLockCount == 0 ) {
		pMutex->nOwnerThreadId = 0;
		pthread_cond_broadcast( &_Cond );
	}
	pthread_mutex_unlock( &_Lock );
	return TRUE;
}

HANDLE CreateSemaphoreA( LPSECURITY_ATTRIBUTES pSecurity, LONG nInitial, LONG nMax, LPCSTR pszName ) {
	_Handle_t *pSemaphore;
	HANDLE hSemaphore;

	if( nMax <= 0 || nInitial < 0 || nInitial > nMax ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return NULL;
	}

	hSemaphore = _HandleAlloc( _HANDLE_SEMAPHORE, 1, &pSemaphore );
	if( hSemaphore ) {
		pSemaphore->nCount = nInitial;
		pSemaphore->nMaxCount = nMax;
	}
	return hSemaphore;
}

BOOL ReleaseSemaphore( HANDLE hSemaphore, LONG nCount, LPLONG pnPrevious ) {
	_Handle_t *pSemaphore = _HandleGet( hSemaphore, _HANDLE_SEMAPHORE );

	if( !pSemaphore ) {
		return FALSE;
	}

	pthread_mutex_lock( &_Lock );
	if( nCount <= 0 || nCount > pSemaphore->nMaxCount - pSemaphore->nCount ) {
		pthread_mutex_unlock( &_Lock );
		SetLastError( ERROR_TOO_MANY_POSTS );
		return FALSE;
	}
	if( pnPrevious ) {
		*pnPrevious = pSemaphore->nCount;
	}
	pSemaphore->nCount += nCount;
	pthread_cond_broadcast( &_Cond );
	pthread_mutex_unlock( &_Lock );
	return TRUE;
}

void InitializeCriticalSection( CRITICAL_SECTION *pSection ) {
	pthread_mutex_t *pMutex = (pthread_mutex_t *)malloc( sizeof( pthread_mutex_t ) );
	pthread_mutexattr_t Attr;

	FASSERT( pMutex );
	pthread_mutexattr_init( &Attr );
	pthread_mutexattr_settype( &Attr, PTHREAD_MUTEX_RECURSIVE );
	pthread_mutex_init( pMutex, &Attr );
	pthread_mutexattr_destroy( &Attr );
	pSection->pImpl = pMutex;
}

void DeleteCriticalSection( CRITICAL_SECTION *pSection ) {
	if( pSection->pImpl ) {
		pthread_mutex_destroy( (pthread_mutex_t *)pSection->pImpl );
		free( pSection->pImpl );
		pSection->pImpl = NULL;
	}
}

void EnterCriticalSection( CRITICAL_SECTION *pSection ) {
	FASSERT( pSection->pImpl );
	pthread_mutex_lock( (pthread_mutex_t *)pSection->pImpl );
}

void LeaveCriticalSection( CRITICAL_SECTION *pSection ) {
	FASSERT( pSection->pImpl );
	pthread_mutex_unlock( (pthread_mutex_t *)pSection->pImpl );
}

BOOL TryEnterCriticalSection( CRITICAL_SECTION *pSection ) {
	FASSERT( pSection->pImpl );
	return pthread_mutex_trylock( (pthread_mutex_t *)pSection->pImpl ) == 0;
}

LONG InterlockedIncrement( LONG volatile *pn ) {
	return __sync_add_and_fetch( pn, 1 );
}

LONG InterlockedDecrement( LONG volatile *pn ) {
	return __sync_sub_and_fetch( pn, 1 );
}

LONG InterlockedExchange( LONG volatile *pn, LONG nValue ) {
	return __atomic_exchange_n( pn, nValue, __ATOMIC_SEQ_CST );
}

LONG InterlockedCompareExchange( LONG volatile *pn, LONG nExchange, LONG nComparand ) {
	return __sync_val_compare_and_swap( pn, nComparand, nExchange );
}

LONG InterlockedExchangeAdd( LONG volatile *pn, LONG nValue ) {
	return __sync_fetch_and_add( pn, nValue );
}


//////////////////////////////////////////////////////////////////////////////////////
// Paths:
//////////////////////////////////////////////////////////////////////////////////////

// Replaces each component of pszPath that does not exist as written with the directory entry
// that has the same letters in another case. A match has the same length, so the string is
// changed in place. The components after the first one that has no match stay as written.
static void _ResolveCase( char *pszPath ) {
	char *pszComponent = pszPath;
	struct stat Stat;

	while( *pszComponent == '/' ) {
		pszComponent++;
	}

	while( *pszComponent ) {
		char *pszEnd = strchr( pszComponent, '/' );

		if( pszEnd ) {
			*pszEnd = 0;
		}

		if( lstat( pszPath, &Stat ) != 0 ) {
			BOOL bFound = FALSE;
			struct dirent *pEntry;
			DIR *pDir;

			if( pszComponent == pszPath ) {
				pDir = opendir( "." );
			} else if( pszComponent == pszPath + 1 ) {
				pDir = opendir( "/" );
			} else {
				pszComponent[ -1 ] = 0;
				pDir = opendir( pszPath );
				pszComponent[ -1 ] = '/';
			}

			if( pDir ) {
				while( ( pEntry = readdir( pDir ) ) != NULL ) {
					if( !strcasecmp( pEntry->d_name, pszComponent ) ) {
						memcpy( pszComponent, pEntry->d_name, strlen( pszComponent ) );
						bFound = TRUE;
						break;
					}
				}
				closedir( pDir );
			}

			if( !bFound ) {
				if( pszEnd ) {
					*pszEnd = '/';
				}
				return;
			}
		}

		if( !pszEnd ) {
			return;
		}
		*pszEnd = '/';
		pszComponent = pszEnd + 1;
		while( *pszComponent == '/' ) {
			pszComponent++;
		}
	}
}

void ma_PosixPath( char *pszDest, size_t nDestBytes, const char *pszWindowsPath ) {
	char szPath[ _PATH_BYTES ];
	struct stat Stat;
	size_t i;

	if( !pszDest || !nDestBytes ) {
		return;
	}
	pszDest[ 0 ] = 0;
	if( !pszWindowsPath ) {
		return;
	}

	if( ( ( pszWindowsPath[ 0 ] >= 'A' && pszWindowsPath[ 0 ] <= 'Z' ) || ( pszWindowsPath[ 0 ] >= 'a' && pszWindowsPath[ 0 ] <= 'z' ) ) && pszWindowsPath[ 1 ] == ':' ) {
		pszWindowsPath += 2;
	}

	for( i = 0; i < sizeof( szPath ) - 1 && pszWindowsPath[ i ]; i++ ) {
		szPath[ i ] = ( pszWindowsPath[ i ] == '\\' ) ? '/' : pszWindowsPath[ i ];
	}
	szPath[ i ] = 0;

	// Windows finds a file whatever the case of its name, and the game data relies on that.
	if( szPath[ 0 ] && lstat( szPath, &Stat ) != 0 ) {
		_ResolveCase( szPath );
	}

	strncpy( pszDest, szPath, nDestBytes - 1 );
	pszDest[ nDestBytes - 1 ] = 0;
}

FILE *ma_fopen( const char *pszName, const char *pszMode ) {
	char szPath[ _PATH_BYTES ];
	char szMode[ 8 ];
	int nLen = 0;

	if( !pszName || !pszMode || !strchr( "rwa", pszMode[ 0 ] ) || !pszMode[ 0 ] ) {
		errno = EINVAL;
		return NULL;
	}

	// MSVC accepts letters such as t and c in the mode, and the C library of macOS does not know them.
	szMode[ nLen++ ] = pszMode[ 0 ];
	if( strchr( pszMode, '+' ) ) {
		szMode[ nLen++ ] = '+';
	}
	if( strchr( pszMode, 'b' ) ) {
		szMode[ nLen++ ] = 'b';
	}
	szMode[ nLen ] = 0;

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	return fopen( szPath, szMode );
}

// Makes an absolute path without "." and ".." components. It does not read the disk, so links stay as written.
static void _MakeAbsolute( char *pszDest, size_t nDestBytes, const char *pszPosixPath ) {
	char szFull[ _PATH_BYTES * 2 ];
	char szResult[ _PATH_BYTES * 2 ];
	size_t nLen = 0;
	char *pszComponent, *pszNext;

	if( pszPosixPath[ 0 ] == '/' ) {
		snprintf( szFull, sizeof( szFull ), "%s", pszPosixPath );
	} else {
		char szCwd[ _PATH_BYTES ];

		if( !getcwd( szCwd, sizeof( szCwd ) ) ) {
			strcpy( szCwd, "/" );
		}
		snprintf( szFull, sizeof( szFull ), "%s/%s", szCwd, pszPosixPath );
	}

	szResult[ 0 ] = 0;
	for( pszComponent = szFull; pszComponent; pszComponent = pszNext ) {
		pszNext = strchr( pszComponent, '/' );
		if( pszNext ) {
			*pszNext++ = 0;
		}

		if( !pszComponent[ 0 ] || !strcmp( pszComponent, "." ) ) {
			continue;
		}
		if( !strcmp( pszComponent, ".." ) ) {
			while( nLen && szResult[ nLen - 1 ] != '/' ) {
				nLen--;
			}
			if( nLen ) {
				nLen--;
			}
			szResult[ nLen ] = 0;
			continue;
		}
		nLen += (size_t)snprintf( szResult + nLen, sizeof( szResult ) - nLen, "/%s", pszComponent );
	}
	if( !nLen ) {
		strcpy( szResult, "/" );
	}

	strncpy( pszDest, szResult, nDestBytes - 1 );
	pszDest[ nDestBytes - 1 ] = 0;
}

static void _WideToUtf8Path( char *pszDest, size_t nDestBytes, LPCWSTR pwszPath ) {
	pszDest[ 0 ] = 0;
	if( pwszPath ) {
		WideCharToMultiByte( CP_UTF8, 0, pwszPath, -1, pszDest, (int)nDestBytes, NULL, NULL );
		pszDest[ nDestBytes - 1 ] = 0;
	}
}

// Copies a result string in the way of the Get...A functions: the return value is the length
// when the string fits, and the buffer size that the string needs when it does not fit.
static DWORD _ReturnString( LPSTR pszBuffer, DWORD nSize, const char *pszResult ) {
	DWORD nLen = (DWORD)strlen( pszResult );

	if( !pszBuffer || nSize <= nLen ) {
		return nLen + 1;
	}
	memcpy( pszBuffer, pszResult, nLen + 1 );
	return nLen;
}

DWORD GetFullPathNameA( LPCSTR pszName, DWORD nSize, LPSTR pszBuffer, LPSTR *ppszFilePart ) {
	char szPath[ _PATH_BYTES ];
	char szFull[ _PATH_BYTES ];
	DWORD nResult;

	if( !pszName || !pszName[ 0 ] ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return 0;
	}

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	_MakeAbsolute( szFull, sizeof( szFull ), szPath );

	nResult = _ReturnString( pszBuffer, nSize, szFull );
	if( ppszFilePart ) {
		*ppszFilePart = NULL;
		if( pszBuffer && nResult < nSize ) {
			char *pszSlash = strrchr( pszBuffer, '/' );
			if( pszSlash && pszSlash[ 1 ] ) {
				*ppszFilePart = pszSlash + 1;
			}
		}
	}
	return nResult;
}

DWORD GetCurrentDirectoryA( DWORD nSize, LPSTR pszBuffer ) {
	char szCwd[ _PATH_BYTES ];

	if( !getcwd( szCwd, sizeof( szCwd ) ) ) {
		_SetErrorFromErrno();
		return 0;
	}
	return _ReturnString( pszBuffer, nSize, szCwd );
}

BOOL SetCurrentDirectoryA( LPCSTR pszName ) {
	char szPath[ _PATH_BYTES ];

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	if( chdir( szPath ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

DWORD GetEnvironmentVariableA( LPCSTR pszName, LPSTR pszBuffer, DWORD nSize ) {
	const char *pszValue = pszName ? getenv( pszName ) : NULL;

	if( !pszValue ) {
		SetLastError( ERROR_ENVVAR_NOT_FOUND );
		return 0;
	}
	return _ReturnString( pszBuffer, nSize, pszValue );
}

DWORD GetTempPathA( DWORD nSize, LPSTR pszBuffer ) {
	const char *pszTmp = getenv( "TMPDIR" );
	char szPath[ _PATH_BYTES ];
	size_t nLen;

	if( !pszTmp || !pszTmp[ 0 ] ) {
		pszTmp = "/tmp";
	}

	// Windows ends this path with a separator, and callers append a file name to it.
	nLen = (size_t)snprintf( szPath, sizeof( szPath ) - 1, "%s", pszTmp );
	if( nLen >= sizeof( szPath ) - 1 ) {
		nLen = sizeof( szPath ) - 2;
	}
	if( szPath[ nLen - 1 ] != '/' ) {
		szPath[ nLen++ ] = '/';
		szPath[ nLen ] = 0;
	}
	return _ReturnString( pszBuffer, nSize, szPath );
}

// Code that runs before main() in another file can ask for the path before _ShimStartup() has run.
static const char *_ExePath( void ) {
	if( !_szExePath[ 0 ] ) {
		_ShimStartup();
	}
	return _szExePath;
}

DWORD GetModuleFileNameA( HMODULE hModule, LPSTR pszName, DWORD nSize ) {
	DWORD nLen = (DWORD)strlen( _ExePath() );

	if( !pszName || !nSize ) {
		return 0;
	}
	if( nLen >= nSize ) {
		memcpy( pszName, _szExePath, nSize - 1 );
		pszName[ nSize - 1 ] = 0;
		SetLastError( ERROR_INSUFFICIENT_BUFFER );
		return nSize;
	}
	memcpy( pszName, _szExePath, nLen + 1 );
	return nLen;
}

DWORD GetModuleFileNameW( HMODULE hModule, LPWSTR pszName, DWORD nSize ) {
	int nChars;

	if( !pszName || !nSize ) {
		return 0;
	}
	nChars = MultiByteToWideChar( CP_UTF8, 0, _ExePath(), -1, pszName, (int)nSize );
	if( !nChars ) {
		pszName[ nSize - 1 ] = 0;
		SetLastError( ERROR_INSUFFICIENT_BUFFER );
		return nSize;
	}
	return (DWORD)( nChars - 1 );
}

HMODULE GetModuleHandleA( LPCSTR pszName ) {
	if( pszName ) {
		SetLastError( ERROR_FILE_NOT_FOUND );
		return NULL;
	}
	return _MODULE_HANDLE;
}


//////////////////////////////////////////////////////////////////////////////////////
// Files:
//////////////////////////////////////////////////////////////////////////////////////

static DWORD _AttributesFromStat( const struct stat *pStat ) {
	DWORD nAttributes = S_ISDIR( pStat->st_mode ) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;

	if( !( pStat->st_mode & S_IWUSR ) ) {
		nAttributes |= FILE_ATTRIBUTE_READONLY;
	}
	return nAttributes;
}

// Returns TRUE when Windows would refuse to open a file with nAccess and nShare beside an open handle that has nOtherAccess and nOtherShare.
static BOOL _ShareConflict( DWORD nAccess, DWORD nShare, DWORD nOtherAccess, DWORD nOtherShare ) {
	return ( ( nAccess & GENERIC_READ ) && !( nOtherShare & FILE_SHARE_READ ) )
		|| ( ( nAccess & GENERIC_WRITE ) && !( nOtherShare & FILE_SHARE_WRITE ) )
		|| ( ( nOtherAccess & GENERIC_READ ) && !( nShare & FILE_SHARE_READ ) )
		|| ( ( nOtherAccess & GENERIC_WRITE ) && !( nShare & FILE_SHARE_WRITE ) );
}

HANDLE CreateFileA( LPCSTR pszName, DWORD nAccess, DWORD nShare, LPSECURITY_ATTRIBUTES pSecurity, DWORD nDisposition, DWORD nFlags, HANDLE hTemplate ) {
	char szPath[ _PATH_BYTES ];
	struct stat Stat;
	_Handle_t *pFile;
	HANDLE hFile;
	BOOL bExisted;
	int nOpenFlags, nFd;
	u32 i;

	if( !pszName || !pszName[ 0 ] ) {
		SetLastError( ERROR_PATH_NOT_FOUND );
		return INVALID_HANDLE_VALUE;
	}
	ma_PosixPath( szPath, sizeof( szPath ), pszName );

	if( ( nAccess & GENERIC_READ ) && ( nAccess & GENERIC_WRITE ) ) {
		nOpenFlags = O_RDWR;
	} else if( nAccess & GENERIC_WRITE ) {
		nOpenFlags = O_WRONLY;
	} else {
		nOpenFlags = O_RDONLY;
	}
	nOpenFlags |= O_CLOEXEC;

	bExisted = ( stat( szPath, &Stat ) == 0 );
	if( bExisted && S_ISDIR( Stat.st_mode ) ) {
		SetLastError( ERROR_ACCESS_DENIED );
		return INVALID_HANDLE_VALUE;
	}

	switch( nDisposition ) {
	case CREATE_NEW:
		if( bExisted ) {
			SetLastError( ERROR_FILE_EXISTS );
			return INVALID_HANDLE_VALUE;
		}
		nOpenFlags |= O_CREAT | O_EXCL;
		break;

	case CREATE_ALWAYS:
		nOpenFlags |= O_CREAT | O_TRUNC;
		break;

	case OPEN_EXISTING:
		break;

	case OPEN_ALWAYS:
		nOpenFlags |= O_CREAT;
		break;

	case TRUNCATE_EXISTING:
		nOpenFlags |= O_TRUNC;
		break;

	default:
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_HANDLE_VALUE;
	}

	// O_TRUNC needs write access in open(), and Windows asks for GENERIC_WRITE in the same cases.
	if( ( nOpenFlags & O_TRUNC ) && !( nAccess & GENERIC_WRITE ) ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_HANDLE_VALUE;
	}

	hFile = _HandleAlloc( _HANDLE_FILE, 1, &pFile );
	if( !hFile ) {
		return INVALID_HANDLE_VALUE;
	}

	// The share test and the open are one step under the lock, so that two threads cannot both pass the test.
	// The test sees the handles of this process only.
	pthread_mutex_lock( &_Lock );
	if( bExisted ) {
		for( i = 0; i < _MAX_HANDLES; i++ ) {
			const _Handle_t *pOther = _apHandles[ i ];

			if( pOther && pOther != pFile && pOther->nType == _HANDLE_FILE && pOther->nFd >= 0
				&& pOther->nDevice == Stat.st_dev && pOther->nInode == Stat.st_ino
				&& _ShareConflict( nAccess, nShare, pOther->nAccess, pOther->nShare ) ) {
				pthread_mutex_unlock( &_Lock );
				CloseHandle( hFile );
				SetLastError( ERROR_SHARING_VIOLATION );
				return INVALID_HANDLE_VALUE;
			}
		}
	}

	nFd = open( szPath, nOpenFlags, 0644 );
	if( nFd < 0 || fstat( nFd, &Stat ) != 0 ) {
		int nSavedErrno = errno;

		pthread_mutex_unlock( &_Lock );
		if( nFd >= 0 ) {
			close( nFd );
		}
		CloseHandle( hFile );
		errno = nSavedErrno;
		_SetErrorFromErrno();
		if( errno == EEXIST ) {
			SetLastError( ERROR_FILE_EXISTS );
		}
		return INVALID_HANDLE_VALUE;
	}

	pFile->nFd = nFd;
	pFile->nAccess = nAccess;
	pFile->nShare = nShare;
	pFile->nDevice = Stat.st_dev;
	pFile->nInode = Stat.st_ino;
	pthread_mutex_unlock( &_Lock );

	SetLastError( ( bExisted && ( nDisposition == CREATE_ALWAYS || nDisposition == OPEN_ALWAYS ) ) ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS );
	return hFile;
}

// Reads until nBytes are read or the file ends. nOffset is the file position to read at, or -1 for the file pointer.
static BOOL _ReadAll( int nFd, void *pBuffer, DWORD nBytes, s64 nOffset, DWORD *pnRead ) {
	DWORD nTotal = 0;

	while( nTotal < nBytes ) {
		ssize_t nResult = ( nOffset >= 0 )
			? pread( nFd, (u8 *)pBuffer + nTotal, nBytes - nTotal, (off_t)( nOffset + nTotal ) )
			: read( nFd, (u8 *)pBuffer + nTotal, nBytes - nTotal );

		if( nResult < 0 ) {
			if( errno == EINTR ) {
				continue;
			}
			*pnRead = nTotal;
			return FALSE;
		}
		if( nResult == 0 ) {
			break;
		}
		nTotal += (DWORD)nResult;
	}

	*pnRead = nTotal;
	return TRUE;
}

BOOL ReadFile( HANDLE hFile, LPVOID pBuffer, DWORD nBytes, LPDWORD pnRead, LPOVERLAPPED pOverlapped ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	DWORD nRead = 0;
	BOOL bOk;

	if( pnRead ) {
		*pnRead = 0;
	}
	if( !pFile ) {
		return FALSE;
	}

	if( pOverlapped ) {
		s64 nOffset = (s64)( ( (u64)pOverlapped->OffsetHigh << 32 ) | pOverlapped->Offset );

		bOk = _ReadAll( pFile->nFd, pBuffer, nBytes, nOffset, &nRead );
		lseek( pFile->nFd, (off_t)( nOffset + nRead ), SEEK_SET );
		pOverlapped->Internal = 0;
		pOverlapped->InternalHigh = nRead;
	} else {
		bOk = _ReadAll( pFile->nFd, pBuffer, nBytes, -1, &nRead );
	}

	if( pnRead ) {
		*pnRead = nRead;
	}
	if( !bOk ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	if( pOverlapped && nBytes && !nRead ) {
		SetLastError( ERROR_HANDLE_EOF );
		return FALSE;
	}
	return TRUE;
}

BOOL ReadFileEx( HANDLE hFile, LPVOID pBuffer, DWORD nBytes, LPOVERLAPPED pOverlapped, LPOVERLAPPED_COMPLETION_ROUTINE pFcn ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	DWORD nRead = 0;
	_Apc_t *pApc;

	if( !pFile ) {
		return FALSE;
	}
	if( !pOverlapped || !pFcn ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}

	if( !_ReadAll( pFile->nFd, pBuffer, nBytes, (s64)( ( (u64)pOverlapped->OffsetHigh << 32 ) | pOverlapped->Offset ), &nRead ) ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	if( nBytes && !nRead ) {
		SetLastError( ERROR_HANDLE_EOF );
		return FALSE;
	}

	pApc = (_Apc_t *)malloc( sizeof( _Apc_t ) );
	if( !pApc ) {
		SetLastError( ERROR_NOT_ENOUGH_MEMORY );
		return FALSE;
	}
	pOverlapped->Internal = 0;
	pOverlapped->InternalHigh = nRead;

	// The caller sets its own state after this function returns and expects the completion routine
	// to see that state. So the routine waits for the next alertable wait of this thread.
	pApc->pNext = NULL;
	pApc->pFcn = pFcn;
	pApc->nError = ERROR_SUCCESS;
	pApc->nBytes = nRead;
	pApc->pOverlapped = pOverlapped;
	if( _pApcTail ) {
		_pApcTail->pNext = pApc;
	} else {
		_pApcHead = pApc;
	}
	_pApcTail = pApc;

	SetLastError( ERROR_SUCCESS );
	return TRUE;
}

BOOL CancelIo( HANDLE hFile ) {
	// Every read is complete when ReadFileEx() returns, so there is no pending read to cancel.
	return _HandleGet( hFile, _HANDLE_FILE ) != NULL;
}

BOOL WriteFile( HANDLE hFile, LPCVOID pBuffer, DWORD nBytes, LPDWORD pnWritten, LPOVERLAPPED pOverlapped ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	DWORD nTotal = 0;

	if( pnWritten ) {
		*pnWritten = 0;
	}
	if( !pFile ) {
		return FALSE;
	}

	if( pOverlapped ) {
		if( lseek( pFile->nFd, (off_t)( ( (u64)pOverlapped->OffsetHigh << 32 ) | pOverlapped->Offset ), SEEK_SET ) < 0 ) {
			_SetErrorFromErrno();
			return FALSE;
		}
	}

	while( nTotal < nBytes ) {
		ssize_t nResult = write( pFile->nFd, (const u8 *)pBuffer + nTotal, nBytes - nTotal );

		if( nResult < 0 ) {
			if( errno == EINTR ) {
				continue;
			}
			if( pnWritten ) {
				*pnWritten = nTotal;
			}
			_SetErrorFromErrno();
			return FALSE;
		}
		nTotal += (DWORD)nResult;
	}

	if( pnWritten ) {
		*pnWritten = nTotal;
	}
	if( pOverlapped ) {
		pOverlapped->Internal = 0;
		pOverlapped->InternalHigh = nTotal;
	}
	return TRUE;
}

static BOOL _Seek( _Handle_t *pFile, s64 nDistance, DWORD nMethod, s64 *pnNewPosition ) {
	int nWhence;
	off_t nResult;

	switch( nMethod ) {
	case FILE_BEGIN:	nWhence = SEEK_SET;		break;
	case FILE_CURRENT:	nWhence = SEEK_CUR;		break;
	case FILE_END:		nWhence = SEEK_END;		break;
	default:
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}

	nResult = lseek( pFile->nFd, (off_t)nDistance, nWhence );
	if( nResult < 0 ) {
		SetLastError( ( errno == EINVAL ) ? ERROR_NEGATIVE_SEEK : ERROR_GEN_FAILURE );
		return FALSE;
	}
	*pnNewPosition = (s64)nResult;
	return TRUE;
}

DWORD SetFilePointer( HANDLE hFile, LONG nDistance, PLONG pnDistanceHigh, DWORD nMethod ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	s64 nOffset, nNewPosition;

	if( !pFile ) {
		return INVALID_SET_FILE_POINTER;
	}

	if( pnDistanceHigh ) {
		nOffset = (s64)( ( (u64)(u32)*pnDistanceHigh << 32 ) | (u32)nDistance );
	} else {
		nOffset = (s64)nDistance;
	}
	if( !_Seek( pFile, nOffset, nMethod, &nNewPosition ) ) {
		return INVALID_SET_FILE_POINTER;
	}

	if( pnDistanceHigh ) {
		*pnDistanceHigh = (LONG)( nNewPosition >> 32 );
	} else if( nNewPosition >= 0xFFFFFFFFll ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_SET_FILE_POINTER;
	}

	// A caller that passes the high part tells a low part of 0xFFFFFFFF from an error by this value.
	SetLastError( ERROR_SUCCESS );
	return (DWORD)nNewPosition;
}

BOOL SetFilePointerEx( HANDLE hFile, LARGE_INTEGER nDistance, PLARGE_INTEGER pnNewPosition, DWORD nMethod ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	s64 nNewPosition;

	if( !pFile || !_Seek( pFile, nDistance.QuadPart, nMethod, &nNewPosition ) ) {
		return FALSE;
	}
	if( pnNewPosition ) {
		pnNewPosition->QuadPart = nNewPosition;
	}
	return TRUE;
}

DWORD GetFileSize( HANDLE hFile, LPDWORD pnSizeHigh ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	struct stat Stat;

	if( !pFile ) {
		return INVALID_FILE_SIZE;
	}
	if( fstat( pFile->nFd, &Stat ) != 0 ) {
		_SetErrorFromErrno();
		return INVALID_FILE_SIZE;
	}

	if( pnSizeHigh ) {
		*pnSizeHigh = (DWORD)( (u64)Stat.st_size >> 32 );
	}
	SetLastError( ERROR_SUCCESS );
	return (DWORD)Stat.st_size;
}

BOOL GetFileSizeEx( HANDLE hFile, PLARGE_INTEGER pnSize ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	struct stat Stat;

	if( !pFile ) {
		return FALSE;
	}
	if( fstat( pFile->nFd, &Stat ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	pnSize->QuadPart = (LONGLONG)Stat.st_size;
	return TRUE;
}

BOOL FlushFileBuffers( HANDLE hFile ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );

	if( !pFile ) {
		return FALSE;
	}
	if( fsync( pFile->nFd ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

BOOL SetEndOfFile( HANDLE hFile ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	off_t nPosition;

	if( !pFile ) {
		return FALSE;
	}
	nPosition = lseek( pFile->nFd, 0, SEEK_CUR );
	if( nPosition < 0 || ftruncate( pFile->nFd, nPosition ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

BOOL GetFileTime( HANDLE hFile, FILETIME *pCreation, FILETIME *pAccess, FILETIME *pWrite ) {
	_Handle_t *pFile = _HandleGet( hFile, _HANDLE_FILE );
	struct stat Stat;

	if( !pFile ) {
		return FALSE;
	}
	if( fstat( pFile->nFd, &Stat ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}

	if( pCreation ) {
#if defined(__APPLE__)
		_TimespecToFileTime( &Stat.st_birthtimespec, pCreation );
#else
		// Linux has no creation time in stat; the inode change time is the
		// closest match.
		_TimespecToFileTime( &Stat.st_ctim, pCreation );
#endif
	}
	if( pAccess ) {
#if defined(__APPLE__)
		_TimespecToFileTime( &Stat.st_atimespec, pAccess );
#else
		_TimespecToFileTime( &Stat.st_atim, pAccess );
#endif
	}
	if( pWrite ) {
#if defined(__APPLE__)
		_TimespecToFileTime( &Stat.st_mtimespec, pWrite );
#else
		_TimespecToFileTime( &Stat.st_mtim, pWrite );
#endif
	}
	return TRUE;
}

DWORD GetFileAttributesA( LPCSTR pszName ) {
	char szPath[ _PATH_BYTES ];
	struct stat Stat;

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	if( !szPath[ 0 ] || stat( szPath, &Stat ) != 0 ) {
		SetLastError( szPath[ 0 ] ? ( ( errno == ENOTDIR ) ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND ) : ERROR_PATH_NOT_FOUND );
		return INVALID_FILE_ATTRIBUTES;
	}
	return _AttributesFromStat( &Stat );
}

BOOL GetFileAttributesExA( LPCSTR pszName, GET_FILEEX_INFO_LEVELS nLevel, LPVOID pData ) {
	WIN32_FILE_ATTRIBUTE_DATA *pInfo = (WIN32_FILE_ATTRIBUTE_DATA *)pData;
	char szPath[ _PATH_BYTES ];
	struct stat Stat;

	if( nLevel != GetFileExInfoStandard || !pInfo ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	if( !szPath[ 0 ] || stat( szPath, &Stat ) != 0 ) {
		SetLastError( szPath[ 0 ] ? ( ( errno == ENOTDIR ) ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND ) : ERROR_PATH_NOT_FOUND );
		return FALSE;
	}

	pInfo->dwFileAttributes = _AttributesFromStat( &Stat );
#if defined(__APPLE__)
	_TimespecToFileTime( &Stat.st_birthtimespec, &pInfo->ftCreationTime );
	_TimespecToFileTime( &Stat.st_atimespec, &pInfo->ftLastAccessTime );
	_TimespecToFileTime( &Stat.st_mtimespec, &pInfo->ftLastWriteTime );
#else
	_TimespecToFileTime( &Stat.st_ctim, &pInfo->ftCreationTime );
	_TimespecToFileTime( &Stat.st_atim, &pInfo->ftLastAccessTime );
	_TimespecToFileTime( &Stat.st_mtim, &pInfo->ftLastWriteTime );
#endif
	pInfo->nFileSizeHigh = S_ISDIR( Stat.st_mode ) ? 0 : (DWORD)( (u64)Stat.st_size >> 32 );
	pInfo->nFileSizeLow = S_ISDIR( Stat.st_mode ) ? 0 : (DWORD)Stat.st_size;
	return TRUE;
}

BOOL SetFileAttributesA( LPCSTR pszName, DWORD nAttributes ) {
	char szPath[ _PATH_BYTES ];
	struct stat Stat;
	mode_t nMode;

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	if( !szPath[ 0 ] || stat( szPath, &Stat ) != 0 ) {
		SetLastError( ERROR_FILE_NOT_FOUND );
		return FALSE;
	}

	// The read-only attribute is the only one that has a POSIX form.
	nMode = Stat.st_mode & 07777;
	if( nAttributes & FILE_ATTRIBUTE_READONLY ) {
		nMode &= ~(mode_t)( S_IWUSR | S_IWGRP | S_IWOTH );
	} else {
		nMode |= S_IWUSR;
	}
	if( chmod( szPath, nMode ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

BOOL DeleteFileA( LPCSTR pszName ) {
	char szPath[ _PATH_BYTES ];
	struct stat Stat;

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	if( szPath[ 0 ] && lstat( szPath, &Stat ) == 0 && S_ISDIR( Stat.st_mode ) ) {
		SetLastError( ERROR_ACCESS_DENIED );
		return FALSE;
	}
	if( !szPath[ 0 ] || unlink( szPath ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

BOOL DeleteFileW( LPCWSTR pszName ) {
	char szName[ _PATH_BYTES ];

	_WideToUtf8Path( szName, sizeof( szName ), pszName );
	return DeleteFileA( szName );
}

// Copies a regular file. macOS has copyfile(); Linux gets a plain read/write
// loop that keeps the mode of the source.
static BOOL _PosixCopyFile( const char *pszFrom, const char *pszTo ) {
#if defined(__APPLE__)
	if( copyfile( pszFrom, pszTo, NULL, COPYFILE_ALL ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
#else
	struct stat Stat;
	int nFrom = open( pszFrom, O_RDONLY );
	int nTo = -1;
	char acBuf[64 * 1024];
	ssize_t nBytes;

	if( nFrom < 0 || fstat( nFrom, &Stat ) != 0 ) {
		if( nFrom >= 0 ) close( nFrom );
		_SetErrorFromErrno();
		return FALSE;
	}
	nTo = open( pszTo, O_WRONLY | O_CREAT | O_TRUNC, Stat.st_mode & 0777 );
	if( nTo < 0 ) {
		close( nFrom );
		_SetErrorFromErrno();
		return FALSE;
	}
	while( ( nBytes = read( nFrom, acBuf, sizeof( acBuf ) ) ) > 0 ) {
		ssize_t nWritten = 0;
		while( nWritten < nBytes ) {
			ssize_t nOne = write( nTo, acBuf + nWritten, (size_t)( nBytes - nWritten ) );
			if( nOne < 0 ) {
				if( errno == EINTR ) continue;
				close( nFrom );
				close( nTo );
				_SetErrorFromErrno();
				return FALSE;
			}
			nWritten += nOne;
		}
	}
	close( nFrom );
	close( nTo );
	if( nBytes < 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
#endif
}

BOOL CopyFileA( LPCSTR pszFrom, LPCSTR pszTo, BOOL bFailIfExists ) {
	char szFrom[ _PATH_BYTES ];
	char szTo[ _PATH_BYTES ];
	struct stat Stat;

	ma_PosixPath( szFrom, sizeof( szFrom ), pszFrom );
	ma_PosixPath( szTo, sizeof( szTo ), pszTo );

	if( stat( szFrom, &Stat ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	if( S_ISDIR( Stat.st_mode ) ) {
		SetLastError( ERROR_ACCESS_DENIED );
		return FALSE;
	}
	if( bFailIfExists && lstat( szTo, &Stat ) == 0 ) {
		SetLastError( ERROR_FILE_EXISTS );
		return FALSE;
	}
	if( !_PosixCopyFile( szFrom, szTo ) ) {
		return FALSE;
	}
	return TRUE;
}

BOOL MoveFileA( LPCSTR pszFrom, LPCSTR pszTo ) {
	char szFrom[ _PATH_BYTES ];
	char szTo[ _PATH_BYTES ];
	struct stat StatFrom, StatTo;

	ma_PosixPath( szFrom, sizeof( szFrom ), pszFrom );
	ma_PosixPath( szTo, sizeof( szTo ), pszTo );

	if( lstat( szFrom, &StatFrom ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}

	// rename() replaces an existing file and MoveFile does not. The same file under a name in
	// another case is not an existing target.
	if( lstat( szTo, &StatTo ) == 0 && !( StatTo.st_dev == StatFrom.st_dev && StatTo.st_ino == StatFrom.st_ino ) ) {
		SetLastError( ERROR_ALREADY_EXISTS );
		return FALSE;
	}

	if( rename( szFrom, szTo ) == 0 ) {
		return TRUE;
	}
	if( errno == EXDEV && S_ISREG( StatFrom.st_mode ) && _PosixCopyFile( szFrom, szTo ) ) {
		unlink( szFrom );
		return TRUE;
	}
	_SetErrorFromErrno();
	return FALSE;
}

BOOL MoveFileW( LPCWSTR pszFrom, LPCWSTR pszTo ) {
	char szFrom[ _PATH_BYTES ];
	char szTo[ _PATH_BYTES ];

	_WideToUtf8Path( szFrom, sizeof( szFrom ), pszFrom );
	_WideToUtf8Path( szTo, sizeof( szTo ), pszTo );
	return MoveFileA( szFrom, szTo );
}

BOOL CreateDirectoryA( LPCSTR pszName, LPSECURITY_ATTRIBUTES pSecurity ) {
	char szPath[ _PATH_BYTES ];

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	if( !szPath[ 0 ] || mkdir( szPath, 0755 ) != 0 ) {
		SetLastError( !szPath[ 0 ] ? ERROR_PATH_NOT_FOUND : ( ( errno == EEXIST ) ? ERROR_ALREADY_EXISTS : ( ( errno == ENOENT ) ? ERROR_PATH_NOT_FOUND : ERROR_ACCESS_DENIED ) ) );
		return FALSE;
	}
	return TRUE;
}

BOOL CreateDirectoryW( LPCWSTR pszName, LPSECURITY_ATTRIBUTES pSecurity ) {
	char szName[ _PATH_BYTES ];

	_WideToUtf8Path( szName, sizeof( szName ), pszName );
	return CreateDirectoryA( szName, pSecurity );
}

BOOL RemoveDirectoryA( LPCSTR pszName ) {
	char szPath[ _PATH_BYTES ];

	ma_PosixPath( szPath, sizeof( szPath ), pszName );
	if( !szPath[ 0 ] || rmdir( szPath ) != 0 ) {
		_SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}


//////////////////////////////////////////////////////////////////////////////////////
// File search:
//////////////////////////////////////////////////////////////////////////////////////

// Matches a name against a pattern with * and ?, without regard to case.
static BOOL _WildMatch( const char *pszPattern, const char *pszName ) {
	const char *pszStar = NULL;
	const char *pszStarName = NULL;

	while( *pszName ) {
		if( *pszPattern == '*' ) {
			pszStar = ++pszPattern;
			pszStarName = pszName;
		} else if( *pszPattern == '?' || tolower( (unsigned char)*pszPattern ) == tolower( (unsigned char)*pszName ) ) {
			pszPattern++;
			pszName++;
		} else if( pszStar ) {
			pszPattern = pszStar;
			pszName = ++pszStarName;
		} else {
			return FALSE;
		}
	}
	while( *pszPattern == '*' ) {
		pszPattern++;
	}
	return *pszPattern == 0;
}

static BOOL _FindMatch( const char *pszPattern, const char *pszName ) {
	char szDotted[ MAX_PATH + 1 ];

	if( _WildMatch( pszPattern, pszName ) ) {
		return TRUE;
	}

	// Windows treats a name without a dot as a name with an empty extension, so "*.*" matches every name.
	if( strchr( pszName, '.' ) ) {
		return FALSE;
	}
	snprintf( szDotted, sizeof( szDotted ), "%s.", pszName );
	return _WildMatch( pszPattern, szDotted );
}

static int _CompareNames( const void *pA, const void *pB ) {
	return strcasecmp( (const char *)pA, (const char *)pB );
}

static BOOL _FindFill( _Handle_t *pFind, WIN32_FIND_DATAA *pData ) {
	char szPath[ _PATH_BYTES + MAX_PATH ];
	struct stat Stat;
	const char *pszName;

	if( pFind->nFindNext >= pFind->nFindCount ) {
		SetLastError( ERROR_NO_MORE_FILES );
		return FALSE;
	}
	pszName = pFind->paszFindNames[ pFind->nFindNext++ ];

	memset( pData, 0, sizeof( *pData ) );
	strcpy( pData->cFileName, pszName );

	snprintf( szPath, sizeof( szPath ), "%s/%s", pFind->pszFindDir, pszName );
	if( stat( szPath, &Stat ) != 0 && lstat( szPath, &Stat ) != 0 ) {
		pData->dwFileAttributes = FILE_ATTRIBUTE_ARCHIVE;
		return TRUE;
	}

	pData->dwFileAttributes = _AttributesFromStat( &Stat );
#if defined(__APPLE__)
	_TimespecToFileTime( &Stat.st_birthtimespec, &pData->ftCreationTime );
	_TimespecToFileTime( &Stat.st_atimespec, &pData->ftLastAccessTime );
	_TimespecToFileTime( &Stat.st_mtimespec, &pData->ftLastWriteTime );
#else
	_TimespecToFileTime( &Stat.st_ctim, &pData->ftCreationTime );
	_TimespecToFileTime( &Stat.st_atim, &pData->ftLastAccessTime );
	_TimespecToFileTime( &Stat.st_mtim, &pData->ftLastWriteTime );
#endif
	if( !S_ISDIR( Stat.st_mode ) ) {
		pData->nFileSizeHigh = (DWORD)( (u64)Stat.st_size >> 32 );
		pData->nFileSizeLow = (DWORD)Stat.st_size;
	}
	return TRUE;
}

HANDLE FindFirstFileA( LPCSTR pszPattern, WIN32_FIND_DATAA *pData ) {
	char szPath[ _PATH_BYTES ];
	const char *pszDir, *pszNamePattern;
	char *pszSlash;
	char (*paszNames)[ MAX_PATH ] = NULL;
	u32 nCount = 0, nCapacity = 0;
	struct dirent *pEntry;
	_Handle_t *pFind;
	HANDLE hFind;
	DIR *pDir;

	if( !pszPattern || !pszPattern[ 0 ] || !pData ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_HANDLE_VALUE;
	}

	ma_PosixPath( szPath, sizeof( szPath ), pszPattern );
	pszSlash = strrchr( szPath, '/' );
	if( !pszSlash ) {
		pszDir = ".";
		pszNamePattern = szPath;
	} else if( pszSlash == szPath ) {
		pszDir = "/";
		pszNamePattern = pszSlash + 1;
	} else {
		*pszSlash = 0;
		pszDir = szPath;
		pszNamePattern = pszSlash + 1;
	}

	pDir = opendir( pszDir );
	if( !pDir ) {
		SetLastError( ERROR_PATH_NOT_FOUND );
		return INVALID_HANDLE_VALUE;
	}

	while( ( pEntry = readdir( pDir ) ) != NULL ) {
		// Finder writes these two kinds of file into any folder, and the game data on Windows has none of them.
		if( !strcmp( pEntry->d_name, ".DS_Store" ) || !strncmp( pEntry->d_name, "._", 2 ) ) {
			continue;
		}
		if( strlen( pEntry->d_name ) >= MAX_PATH || !_FindMatch( pszNamePattern, pEntry->d_name ) ) {
			continue;
		}

		if( nCount == nCapacity ) {
			void *pNew = realloc( paszNames, (size_t)( nCapacity ? nCapacity * 2 : 32 ) * MAX_PATH );
			if( !pNew ) {
				break;
			}
			paszNames = (char (*)[ MAX_PATH ])pNew;
			nCapacity = nCapacity ? nCapacity * 2 : 32;
		}
		strcpy( paszNames[ nCount++ ], pEntry->d_name );
	}
	closedir( pDir );

	if( !nCount ) {
		free( paszNames );
		SetLastError( ERROR_FILE_NOT_FOUND );
		return INVALID_HANDLE_VALUE;
	}

	// NTFS returns the names in alphabetical order, and readdir() returns them in no fixed order.
	qsort( paszNames, nCount, MAX_PATH, _CompareNames );

	hFind = _HandleAlloc( _HANDLE_FIND, 1, &pFind );
	if( !hFind ) {
		free( paszNames );
		return INVALID_HANDLE_VALUE;
	}
	pFind->pszFindDir = strdup( pszDir );
	pFind->paszFindNames = paszNames;
	pFind->nFindCount = nCount;
	pFind->nFindNext = 0;

	_FindFill( pFind, pData );
	return hFind;
}

BOOL FindNextFileA( HANDLE hFind, WIN32_FIND_DATAA *pData ) {
	_Handle_t *pFind = _HandleGet( hFind, _HANDLE_FIND );

	return pFind ? _FindFill( pFind, pData ) : FALSE;
}

BOOL FindClose( HANDLE hFind ) {
	return _HandleGet( hFind, _HANDLE_FIND ) ? CloseHandle( hFind ) : FALSE;
}

static void _FindDataToWide( const WIN32_FIND_DATAA *pNarrow, WIN32_FIND_DATAW *pWide ) {
	memset( pWide, 0, sizeof( *pWide ) );
	pWide->dwFileAttributes = pNarrow->dwFileAttributes;
	pWide->ftCreationTime = pNarrow->ftCreationTime;
	pWide->ftLastAccessTime = pNarrow->ftLastAccessTime;
	pWide->ftLastWriteTime = pNarrow->ftLastWriteTime;
	pWide->nFileSizeHigh = pNarrow->nFileSizeHigh;
	pWide->nFileSizeLow = pNarrow->nFileSizeLow;
	MultiByteToWideChar( CP_UTF8, 0, pNarrow->cFileName, -1, pWide->cFileName, MAX_PATH );
	pWide->cFileName[ MAX_PATH - 1 ] = 0;
}

HANDLE FindFirstFileW( LPCWSTR pszPattern, WIN32_FIND_DATAW *pData ) {
	char szPattern[ _PATH_BYTES ];
	WIN32_FIND_DATAA Narrow;
	HANDLE hFind;

	_WideToUtf8Path( szPattern, sizeof( szPattern ), pszPattern );
	hFind = FindFirstFileA( szPattern, &Narrow );
	if( hFind != INVALID_HANDLE_VALUE ) {
		_FindDataToWide( &Narrow, pData );
	}
	return hFind;
}

BOOL FindNextFileW( HANDLE hFind, WIN32_FIND_DATAW *pData ) {
	WIN32_FIND_DATAA Narrow;

	if( !FindNextFileA( hFind, &Narrow ) ) {
		return FALSE;
	}
	_FindDataToWide( &Narrow, pData );
	return TRUE;
}


//////////////////////////////////////////////////////////////////////////////////////
// Wide file functions of the MSVC C runtime:
//////////////////////////////////////////////////////////////////////////////////////

FILE *ma_wfopen( const WCHAR *pszName, const WCHAR *pszMode ) {
	char szName[ _PATH_BYTES ];
	char szMode[ 16 ];

	_WideToUtf8Path( szName, sizeof( szName ), pszName );
	_WideToUtf8Path( szMode, sizeof( szMode ), pszMode );
	return ma_fopen( szName, szMode );
}

long ma_filelength( int nFd ) {
	struct stat Stat;

	return ( fstat( nFd, &Stat ) == 0 ) ? (long)Stat.st_size : -1L;
}

WCHAR *ma_wgetcwd( WCHAR *pszBuffer, int nMaxChars ) {
	char szCwd[ _PATH_BYTES ];

	if( !pszBuffer || nMaxChars <= 0 || !getcwd( szCwd, sizeof( szCwd ) ) ) {
		return NULL;
	}
	if( !MultiByteToWideChar( CP_UTF8, 0, szCwd, -1, pszBuffer, nMaxChars ) ) {
		errno = ERANGE;
		return NULL;
	}
	return pszBuffer;
}

static void _FindDataToCrt( const WIN32_FIND_DATAW *pWide, struct _wfinddata_t *pData ) {
	pData->attrib = pWide->dwFileAttributes;
	pData->time_create = _FileTimeToUnix( &pWide->ftCreationTime );
	pData->time_access = _FileTimeToUnix( &pWide->ftLastAccessTime );
	pData->time_write = _FileTimeToUnix( &pWide->ftLastWriteTime );
	pData->size = pWide->nFileSizeLow;
	memcpy( pData->name, pWide->cFileName, sizeof( pData->name ) );
}

// The engine keeps the result in a u32. A handle of this file is a small number, so that is safe.
intptr_t ma_wfindfirst( const WCHAR *pszPattern, struct _wfinddata_t *pData ) {
	WIN32_FIND_DATAW Wide;
	HANDLE hFind = FindFirstFileW( pszPattern, &Wide );

	if( hFind == INVALID_HANDLE_VALUE ) {
		errno = ENOENT;
		return -1;
	}
	_FindDataToCrt( &Wide, pData );
	return (intptr_t)hFind;
}

int ma_wfindnext( intptr_t hFind, struct _wfinddata_t *pData ) {
	WIN32_FIND_DATAW Wide;

	if( !FindNextFileW( (HANDLE)hFind, &Wide ) ) {
		errno = ENOENT;
		return -1;
	}
	_FindDataToCrt( &Wide, pData );
	return 0;
}

int ma_findclose( intptr_t hFind ) {
	if( !FindClose( (HANDLE)hFind ) ) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}


//////////////////////////////////////////////////////////////////////////////////////
// .ini files:
//////////////////////////////////////////////////////////////////////////////////////

typedef struct {
	const char *pszRawStart;	// First character of the line
	const char *pszRawEnd;		// One past the line end characters
	const char *pszText;		// The line without blanks at both ends
	size_t nTextLen;
} _IniLine_t;

static void _TrimSpan( const char **ppszText, size_t *pnLen ) {
	while( *pnLen && ( **ppszText == ' ' || **ppszText == '\t' ) ) {
		( *ppszText )++;
		( *pnLen )--;
	}
	while( *pnLen && ( ( *ppszText )[ *pnLen - 1 ] == ' ' || ( *ppszText )[ *pnLen - 1 ] == '\t' || ( *ppszText )[ *pnLen - 1 ] == '\r' ) ) {
		( *pnLen )--;
	}
}

// Windows compares section names and key names without regard to case.
static BOOL _SpanEquals( const char *pszSpan, size_t nLen, const char *psz ) {
	return strlen( psz ) == nLen && !strncasecmp( pszSpan, psz, nLen );
}

static BOOL _IniNextLine( const char **ppszCursor, const char *pszFileEnd, _IniLine_t *pLine ) {
	const char *pszEnd;

	if( *ppszCursor >= pszFileEnd ) {
		return FALSE;
	}

	pLine->pszRawStart = *ppszCursor;
	pszEnd = (const char *)memchr( *ppszCursor, '\n', (size_t)( pszFileEnd - *ppszCursor ) );
	pLine->pszRawEnd = pszEnd ? pszEnd + 1 : pszFileEnd;
	pLine->pszText = pLine->pszRawStart;
	pLine->nTextLen = (size_t)( ( pszEnd ? pszEnd : pszFileEnd ) - pLine->pszRawStart );
	_TrimSpan( &pLine->pszText, &pLine->nTextLen );

	*ppszCursor = pLine->pszRawEnd;
	return TRUE;
}

static BOOL _IniIsSection( const _IniLine_t *pLine, const char **ppszName, size_t *pnNameLen ) {
	const char *pszClose;

	if( !pLine->nTextLen || pLine->pszText[ 0 ] != '[' ) {
		return FALSE;
	}
	pszClose = (const char *)memchr( pLine->pszText, ']', pLine->nTextLen );
	if( !pszClose ) {
		return FALSE;
	}
	*ppszName = pLine->pszText + 1;
	*pnNameLen = (size_t)( pszClose - *ppszName );
	_TrimSpan( ppszName, pnNameLen );
	return TRUE;
}

static BOOL _IniIsKey( const _IniLine_t *pLine, const char **ppszKey, size_t *pnKeyLen, const char **ppszValue, size_t *pnValueLen ) {
	const char *pszEquals;

	if( !pLine->nTextLen || pLine->pszText[ 0 ] == ';' || pLine->pszText[ 0 ] == '[' ) {
		return FALSE;
	}
	pszEquals = (const char *)memchr( pLine->pszText, '=', pLine->nTextLen );
	if( !pszEquals ) {
		return FALSE;
	}
	*ppszKey = pLine->pszText;
	*pnKeyLen = (size_t)( pszEquals - pLine->pszText );
	_TrimSpan( ppszKey, pnKeyLen );
	*ppszValue = pszEquals + 1;
	*pnValueLen = pLine->nTextLen - (size_t)( pszEquals + 1 - pLine->pszText );
	_TrimSpan( ppszValue, pnValueLen );
	return TRUE;
}

// Windows looks for a bare file name in the Windows folder. The macOS build has no such folder,
// so a bare file name means a file in the folder of the executable.
static void _IniPath( char *pszDest, size_t nDestBytes, LPCSTR pszFile ) {
	char szName[ _PATH_BYTES * 2 ];

	if( !pszFile ) {
		pszFile = "win.ini";
	}

	if( !strpbrk( pszFile, "/\\:" ) ) {
		const char *pszExePath = _ExePath();
		const char *pszSlash = strrchr( pszExePath, '/' );
		snprintf( szName, sizeof( szName ), "%.*s/%s", pszSlash ? (int)( pszSlash - pszExePath ) : 0, pszExePath, pszFile );
	} else {
		snprintf( szName, sizeof( szName ), "%s", pszFile );
	}
	ma_PosixPath( pszDest, nDestBytes, szName );
}

// Returns the bytes of the file in memory that the caller frees, or NULL when the file cannot be read.
static char *_IniLoad( LPCSTR pszFile, size_t *pnBytes ) {
	char szPath[ _PATH_BYTES ];
	char *pData = NULL;
	long nBytes;
	FILE *pFile;

	*pnBytes = 0;
	_IniPath( szPath, sizeof( szPath ), pszFile );

	pFile = fopen( szPath, "rb" );
	if( !pFile ) {
		return NULL;
	}
	if( fseek( pFile, 0, SEEK_END ) == 0 && ( nBytes = ftell( pFile ) ) >= 0 && fseek( pFile, 0, SEEK_SET ) == 0 ) {
		pData = (char *)malloc( (size_t)nBytes + 1 );
		if( pData ) {
			*pnBytes = fread( pData, 1, (size_t)nBytes, pFile );
			pData[ *pnBytes ] = 0;
		}
	}
	fclose( pFile );
	return pData;
}

static BOOL _IniFindValue( const char *pData, size_t nBytes, LPCSTR pszSection, LPCSTR pszKey, const char **ppszValue, size_t *pnValueLen ) {
	const char *pszCursor = pData;
	const char *pszName, *pszValue;
	size_t nNameLen, nValueLen;
	BOOL bInSection = FALSE;
	_IniLine_t Line;

	while( _IniNextLine( &pszCursor, pData + nBytes, &Line ) ) {
		if( _IniIsSection( &Line, &pszName, &nNameLen ) ) {
			bInSection = _SpanEquals( pszName, nNameLen, pszSection );
		} else if( bInSection && _IniIsKey( &Line, &pszName, &nNameLen, &pszValue, &nValueLen ) && _SpanEquals( pszName, nNameLen, pszKey ) ) {
			// Windows drops one pair of quotation marks around a value.
			if( nValueLen >= 2 && ( pszValue[ 0 ] == '"' || pszValue[ 0 ] == '\'' ) && pszValue[ nValueLen - 1 ] == pszValue[ 0 ] ) {
				pszValue++;
				nValueLen -= 2;
			}
			*ppszValue = pszValue;
			*pnValueLen = nValueLen;
			return TRUE;
		}
	}
	return FALSE;
}

// Writes the section names, or the key names of one section, as strings that follow each other, with one more terminator after the last.
static DWORD _IniList( const char *pData, size_t nBytes, LPCSTR pszSection, LPSTR pszOut, DWORD nSize ) {
	const char *pszCursor = pData;
	const char *pszName, *pszValue;
	size_t nNameLen, nValueLen;
	BOOL bInSection = FALSE;
	DWORD nUsed = 0;
	_IniLine_t Line;

	if( nSize < 2 ) {
		pszOut[ 0 ] = 0;
		return 0;
	}

	while( _IniNextLine( &pszCursor, pData + nBytes, &Line ) ) {
		if( _IniIsSection( &Line, &pszName, &nNameLen ) ) {
			bInSection = pszSection && _SpanEquals( pszName, nNameLen, pszSection );
			if( pszSection ) {
				continue;
			}
		} else if( !bInSection || !_IniIsKey( &Line, &pszName, &nNameLen, &pszValue, &nValueLen ) ) {
			continue;
		}

		if( nUsed + nNameLen + 2 > nSize ) {
			// The list does not fit. Windows fills the buffer and returns its size minus two.
			if( nSize < 2 ) {
				return 0;
			}
			if( nUsed < nSize - 2 ) {
				memcpy( pszOut + nUsed, pszName, nSize - 2 - nUsed );
			}
			pszOut[ nSize - 2 ] = 0;
			pszOut[ nSize - 1 ] = 0;
			return nSize - 2;
		}
		memcpy( pszOut + nUsed, pszName, nNameLen );
		nUsed += (DWORD)nNameLen;
		pszOut[ nUsed++ ] = 0;
	}

	pszOut[ nUsed ] = 0;
	if( !nUsed ) {
		pszOut[ 1 ] = 0;
	}
	return nUsed;
}

DWORD GetPrivateProfileStringA( LPCSTR pszSection, LPCSTR pszKey, LPCSTR pszDefault, LPSTR pszOut, DWORD nSize, LPCSTR pszFile ) {
	const char *pszValue;
	size_t nBytes, nValueLen;
	char *pData;

	if( !pszOut || !nSize ) {
		return 0;
	}

	pData = _IniLoad( pszFile, &nBytes );
	if( pData && ( !pszSection || !pszKey ) ) {
		DWORD nResult = _IniList( pData, nBytes, pszSection, pszOut, nSize );
		free( pData );
		return nResult;
	}

	if( !pData || !pszSection || !pszKey || !_IniFindValue( pData, nBytes, pszSection, pszKey, &pszValue, &nValueLen ) ) {
		pszValue = pszDefault ? pszDefault : "";
		nValueLen = strlen( pszValue );
		while( nValueLen && pszValue[ nValueLen - 1 ] == ' ' ) {
			nValueLen--;
		}
	}

	if( nValueLen > nSize - 1 ) {
		nValueLen = nSize - 1;
	}
	memcpy( pszOut, pszValue, nValueLen );
	pszOut[ nValueLen ] = 0;
	free( pData );
	return (DWORD)nValueLen;
}

UINT GetPrivateProfileIntA( LPCSTR pszSection, LPCSTR pszKey, INT nDefault, LPCSTR pszFile ) {
	const char *pszValue;
	size_t nBytes, nValueLen, i = 0;
	BOOL bNegative = FALSE;
	UINT nValue = 0;
	char *pData;

	pData = _IniLoad( pszFile, &nBytes );
	if( !pData || !pszSection || !pszKey || !_IniFindValue( pData, nBytes, pszSection, pszKey, &pszValue, &nValueLen ) ) {
		free( pData );
		return (UINT)nDefault;
	}

	if( i < nValueLen && ( pszValue[ i ] == '-' || pszValue[ i ] == '+' ) ) {
		bNegative = ( pszValue[ i ] == '-' );
		i++;
	}
	for( ; i < nValueLen && pszValue[ i ] >= '0' && pszValue[ i ] <= '9'; i++ ) {
		nValue = nValue * 10u + (UINT)( pszValue[ i ] - '0' );
	}

	free( pData );
	return bNegative ? ( 0u - nValue ) : nValue;
}

BOOL WritePrivateProfileStringA( LPCSTR pszSection, LPCSTR pszKey, LPCSTR pszValue, LPCSTR pszFile ) {
	const size_t nNone = (size_t)-1;
	size_t nSectionStart = nNone, nSectionEnd = 0, nInsert = 0, nKeyStart = nNone, nKeyEnd = 0;
	size_t nBytes, nNameLen, nValueLen, nOut = 0;
	const char *pszCursor, *pszName, *pszLineValue;
	char szPath[ _PATH_BYTES ];
	BOOL bInSection = FALSE;
	char *pData, *pOut;
	_IniLine_t Line;
	FILE *pFile;
	BOOL bOk;

	// Windows takes a NULL section as a request to write its cache to the disk. This file has no cache.
	if( !pszSection ) {
		return TRUE;
	}

	pData = _IniLoad( pszFile, &nBytes );
	if( !pData ) {
		pData = (char *)calloc( 1, 1 );
		nBytes = 0;
		if( !pData ) {
			SetLastError( ERROR_NOT_ENOUGH_MEMORY );
			return FALSE;
		}
	}

	// Find the first section with this name, the key in it, and the end of its last line that is not blank.
	// The loop stops at the header of the next section, so nSectionEnd is then the start of that header.
	pszCursor = pData;
	while( _IniNextLine( &pszCursor, pData + nBytes, &Line ) ) {
		if( _IniIsSection( &Line, &pszName, &nNameLen ) ) {
			if( bInSection ) {
				break;
			}
			if( nSectionStart == nNone && _SpanEquals( pszName, nNameLen, pszSection ) ) {
				bInSection = TRUE;
				nSectionStart = (size_t)( Line.pszRawStart - pData );
				nInsert = (size_t)( Line.pszRawEnd - pData );
			}
		} else if( bInSection ) {
			if( Line.nTextLen ) {
				nInsert = (size_t)( Line.pszRawEnd - pData );
			}
			if( pszKey && nKeyStart == nNone && _IniIsKey( &Line, &pszName, &nNameLen, &pszLineValue, &nValueLen ) && _SpanEquals( pszName, nNameLen, pszKey ) ) {
				nKeyStart = (size_t)( Line.pszRawStart - pData );
				nKeyEnd = (size_t)( Line.pszRawEnd - pData );
			}
		}
		nSectionEnd = (size_t)( Line.pszRawEnd - pData );
	}

	pOut = (char *)malloc( nBytes + strlen( pszSection ) + ( pszKey ? strlen( pszKey ) : 0 ) + ( pszValue ? strlen( pszValue ) : 0 ) + 16 );
	if( !pOut ) {
		free( pData );
		SetLastError( ERROR_NOT_ENOUGH_MEMORY );
		return FALSE;
	}

	#define _APPEND_BYTES( pBytes, nCount )	{ memcpy( pOut + nOut, ( pBytes ), ( nCount ) ); nOut += ( nCount ); }
	#define _APPEND_STRING( psz )			_APPEND_BYTES( ( psz ), strlen( psz ) )

	if( !pszKey || !pszValue ) {
		// A NULL key deletes the section, and a NULL value deletes the key.
		size_t nCutStart = !pszKey ? nSectionStart : nKeyStart;
		size_t nCutEnd = !pszKey ? nSectionEnd : nKeyEnd;

		if( nCutStart == nNone ) {
			free( pOut );
			free( pData );
			return TRUE;
		}
		_APPEND_BYTES( pData, nCutStart );
		_APPEND_BYTES( pData + nCutEnd, nBytes - nCutEnd );
	} else if( nKeyStart != nNone ) {
		_APPEND_BYTES( pData, nKeyStart );
		_APPEND_STRING( pszKey );
		_APPEND_STRING( "=" );
		_APPEND_STRING( pszValue );
		_APPEND_STRING( "\r\n" );
		_APPEND_BYTES( pData + nKeyEnd, nBytes - nKeyEnd );
	} else {
		if( nSectionStart == nNone ) {
			nInsert = nBytes;
		}
		_APPEND_BYTES( pData, nInsert );
		if( nInsert && pData[ nInsert - 1 ] != '\n' ) {
			_APPEND_STRING( "\r\n" );
		}
		if( nSectionStart == nNone ) {
			_APPEND_STRING( "[" );
			_APPEND_STRING( pszSection );
			_APPEND_STRING( "]\r\n" );
		}
		_APPEND_STRING( pszKey );
		_APPEND_STRING( "=" );
		_APPEND_STRING( pszValue );
		_APPEND_STRING( "\r\n" );
		_APPEND_BYTES( pData + nInsert, nBytes - nInsert );
	}

	#undef _APPEND_BYTES
	#undef _APPEND_STRING

	_IniPath( szPath, sizeof( szPath ), pszFile );
	pFile = fopen( szPath, "wb" );
	bOk = pFile && ( fwrite( pOut, 1, nOut, pFile ) == nOut );
	if( !bOk ) {
		_SetErrorFromErrno();
	}
	if( pFile && fclose( pFile ) != 0 ) {
		bOk = FALSE;
	}

	free( pOut );
	free( pData );
	return bOk;
}


//////////////////////////////////////////////////////////////////////////////////////
// Strings:
//////////////////////////////////////////////////////////////////////////////////////

void OutputDebugStringA( LPCSTR psz ) {
	if( psz ) {
		fputs( psz, stderr );
	}
}

void OutputDebugStringW( LPCWSTR psz ) {
	int nBytes = psz ? WideCharToMultiByte( CP_UTF8, 0, psz, -1, NULL, 0, NULL, NULL ) : 0;
	char *pszNarrow;

	if( nBytes <= 0 ) {
		return;
	}
	pszNarrow = (char *)malloc( (size_t)nBytes );
	if( pszNarrow ) {
		WideCharToMultiByte( CP_UTF8, 0, psz, -1, pszNarrow, nBytes, NULL, NULL );
		fputs( pszNarrow, stderr );
		free( pszNarrow );
	}
}

// Every code page other than UTF-8 is read as Windows-1252, which is the code page of the game text.
int MultiByteToWideChar( UINT nCodePage, DWORD nFlags, LPCSTR pszSrc, int nSrc, LPWSTR pszDst, int nDst ) {
	const u8 *pSrc = (const u8 *)pszSrc;
	int nOut = 0;
	int i = 0;

	if( !pszSrc || !nSrc || nDst < 0 ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return 0;
	}
	if( nSrc < 0 ) {
		nSrc = (int)strlen( pszSrc ) + 1;
	}

	while( i < nSrc ) {
		u32 nChar = pSrc[ i++ ];

		if( nCodePage == CP_UTF8 ) {
			int nMore = ( nChar >= 0xF0 ) ? 3 : ( ( nChar >= 0xE0 ) ? 2 : ( ( nChar >= 0xC0 ) ? 1 : 0 ) );

			if( nChar >= 0x80 ) {
				if( nChar < 0xC0 || nChar >= 0xF8 || i + nMore > nSrc ) {
					nChar = 0xFFFD;
				} else {
					nChar &= ( 0x3F >> nMore );
					for( ; nMore; nMore-- ) {
						if( ( pSrc[ i ] & 0xC0 ) != 0x80 ) {
							nChar = 0xFFFD;
							break;
						}
						nChar = ( nChar << 6 ) | ( pSrc[ i++ ] & 0x3F );
					}
					if( nChar > 0x10FFFF ) {
						nChar = 0xFFFD;
					}
				}
			}
		} else if( nChar >= 0x80 && nChar < 0xA0 ) {
			nChar = _anCodePage1252[ nChar - 0x80 ];
		}

		if( nChar >= 0x10000 ) {
			if( nDst ) {
				if( nOut + 2 > nDst ) {
					SetLastError( ERROR_INSUFFICIENT_BUFFER );
					return 0;
				}
				pszDst[ nOut ] = (WCHAR)( 0xD800 + ( ( nChar - 0x10000 ) >> 10 ) );
				pszDst[ nOut + 1 ] = (WCHAR)( 0xDC00 + ( ( nChar - 0x10000 ) & 0x3FF ) );
			}
			nOut += 2;
		} else {
			if( nDst ) {
				if( nOut + 1 > nDst ) {
					SetLastError( ERROR_INSUFFICIENT_BUFFER );
					return 0;
				}
				pszDst[ nOut ] = (WCHAR)nChar;
			}
			nOut++;
		}
	}

	return nOut;
}

int WideCharToMultiByte( UINT nCodePage, DWORD nFlags, LPCWSTR pszSrc, int nSrc, LPSTR pszDst, int nDst, LPCSTR pszDefault, LPBOOL pbUsedDefault ) {
	char acBytes[ 4 ];
	int nOut = 0;
	int i = 0;

	if( pbUsedDefault ) {
		*pbUsedDefault = FALSE;
	}
	if( !pszSrc || !nSrc || nDst < 0 ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return 0;
	}
	if( nSrc < 0 ) {
		nSrc = (int)wcslen( pszSrc ) + 1;
	}

	while( i < nSrc ) {
		u32 nChar = (u16)pszSrc[ i++ ];
		int nBytes;

		if( nCodePage == CP_UTF8 ) {
			if( nChar >= 0xD800 && nChar < 0xDC00 && i < nSrc && (u16)pszSrc[ i ] >= 0xDC00 && (u16)pszSrc[ i ] < 0xE000 ) {
				nChar = 0x10000 + ( ( nChar - 0xD800 ) << 10 ) + ( (u16)pszSrc[ i++ ] - 0xDC00 );
			} else if( nChar >= 0xD800 && nChar < 0xE000 ) {
				nChar = 0xFFFD;
			}

			if( nChar < 0x80 ) {
				acBytes[ 0 ] = (char)nChar;
				nBytes = 1;
			} else if( nChar < 0x800 ) {
				acBytes[ 0 ] = (char)( 0xC0 | ( nChar >> 6 ) );
				acBytes[ 1 ] = (char)( 0x80 | ( nChar & 0x3F ) );
				nBytes = 2;
			} else if( nChar < 0x10000 ) {
				acBytes[ 0 ] = (char)( 0xE0 | ( nChar >> 12 ) );
				acBytes[ 1 ] = (char)( 0x80 | ( ( nChar >> 6 ) & 0x3F ) );
				acBytes[ 2 ] = (char)( 0x80 | ( nChar & 0x3F ) );
				nBytes = 3;
			} else {
				acBytes[ 0 ] = (char)( 0xF0 | ( nChar >> 18 ) );
				acBytes[ 1 ] = (char)( 0x80 | ( ( nChar >> 12 ) & 0x3F ) );
				acBytes[ 2 ] = (char)( 0x80 | ( ( nChar >> 6 ) & 0x3F ) );
				acBytes[ 3 ] = (char)( 0x80 | ( nChar & 0x3F ) );
				nBytes = 4;
			}
		} else {
			u32 nByte = nChar;

			if( nChar >= 0x80 && ( nChar < 0xA0 || nChar > 0xFF ) ) {
				for( nByte = 0x80; nByte < 0xA0 && _anCodePage1252[ nByte - 0x80 ] != nChar; nByte++ ) {
				}
				if( nByte == 0xA0 ) {
					nByte = (u8)( pszDefault ? pszDefault[ 0 ] : '?' );
					if( pbUsedDefault ) {
						*pbUsedDefault = TRUE;
					}
				}
			}
			acBytes[ 0 ] = (char)nByte;
			nBytes = 1;
		}

		if( nDst ) {
			if( nOut + nBytes > nDst ) {
				SetLastError( ERROR_INSUFFICIENT_BUFFER );
				return 0;
			}
			memcpy( pszDst + nOut, acBytes, (size_t)nBytes );
		}
		nOut += nBytes;
	}

	return nOut;
}


//////////////////////////////////////////////////////////////////////////////////////
// Memory:
//////////////////////////////////////////////////////////////////////////////////////

void GlobalMemoryStatus( MA_MEMORYSTATUS *pStatus ) {
	u64 nTotalBytes = 0;
	u64 nAvailBytes = 0;

#if defined(__APPLE__)
	mach_msg_type_number_t nInfoCount = HOST_VM_INFO64_COUNT;
	vm_statistics64_data_t VmInfo;
	size_t nLen = sizeof( u64 );

	sysctlbyname( "hw.memsize", &nTotalBytes, &nLen, NULL, 0 );
	if( host_statistics64( mach_host_self(), HOST_VM_INFO64, (host_info64_t)&VmInfo, &nInfoCount ) == KERN_SUCCESS ) {
		nAvailBytes = ( (u64)VmInfo.free_count + (u64)VmInfo.inactive_count ) * (u64)vm_page_size;
	}
#else
	struct sysinfo Info;

	if( sysinfo( &Info ) == 0 ) {
		u64 nUnit = (u64)Info.mem_unit;
		nTotalBytes = (u64)Info.totalram * nUnit;
		nAvailBytes = ( (u64)Info.freeram + (u64)Info.bufferram ) * nUnit;
	}
#endif
	if( nAvailBytes > nTotalBytes ) {
		nAvailBytes = nTotalBytes;
	}

	memset( pStatus, 0, sizeof( *pStatus ) );
	pStatus->dwLength = sizeof( *pStatus );
	pStatus->dwMemoryLoad = nTotalBytes ? (DWORD)( 100 - ( nAvailBytes * 100 ) / nTotalBytes ) : 0;
	pStatus->dwTotalPhys = (SIZE_T)nTotalBytes;
	pStatus->dwAvailPhys = (SIZE_T)nAvailBytes;
	pStatus->dwTotalPageFile = (SIZE_T)nTotalBytes;
	pStatus->dwAvailPageFile = (SIZE_T)nAvailBytes;

	// The engine can address the 4 GB window of ma_window_Alloc() only.
	pStatus->dwTotalVirtual = (SIZE_T)0x100000000ull;
	pStatus->dwAvailVirtual = (SIZE_T)0x100000000ull;
}

static int _PosixProtection( DWORD nProtect ) {
	switch( nProtect & 0xff ) {
	case PAGE_NOACCESS:		return PROT_NONE;
	case PAGE_READONLY:		return PROT_READ;

	// macOS on arm64 refuses memory that is writable and executable. The port does not run code from this memory.
	default:				return PROT_READ | PROT_WRITE;
	}
}

LPVOID VirtualAlloc( LPVOID pAddress, SIZE_T nBytes, DWORD nType, DWORD nProtect ) {
	size_t nPageBytes = (size_t)getpagesize();
	void *pMemory;

	if( !nBytes ) {
		SetLastError( ERROR_INVALID_PARAMETER );
		return NULL;
	}

	if( pAddress ) {
		uintptr_t nStart = (uintptr_t)pAddress & ~(uintptr_t)( nPageBytes - 1 );
		uintptr_t nEnd = ( (uintptr_t)pAddress + nBytes + nPageBytes - 1 ) & ~(uintptr_t)( nPageBytes - 1 );

		// An address names memory that an earlier call reserved. That memory is already usable, so a commit sets the protection only.
		if( !( nType & MEM_COMMIT ) || mprotect( (void *)nStart, nEnd - nStart, _PosixProtection( nProtect ) ) != 0 ) {
			SetLastError( ERROR_INVALID_ADDRESS );
			return NULL;
		}
		return (LPVOID)nStart;
	}

	nBytes = ( nBytes + nPageBytes - 1 ) & ~( nPageBytes - 1 );
	// A whole number of pages keeps the header of the next heap block out of the pages that
	// mprotect() changes.
	nBytes = ( nBytes + nPageBytes - 1 ) & ~( nPageBytes - 1 );
	pMemory = ma_window_Alloc( nBytes, nPageBytes );
	if( !pMemory ) {
		DEVPRINTF( "VirtualAlloc(): Could not allocate %u bytes.\n", (u32)nBytes );
		SetLastError( ERROR_NOT_ENOUGH_MEMORY );
		return NULL;
	}
	// Windows hands out zeroed pages, and ma_window_Alloc() can return memory that was used before.
	memset( pMemory, 0, nBytes );
	if( _PosixProtection( nProtect ) != ( PROT_READ | PROT_WRITE ) ) {
		mprotect( pMemory, nBytes, _PosixProtection( nProtect ) );
	}
	return pMemory;
}

BOOL VirtualFree( LPVOID pAddress, SIZE_T nBytes, DWORD nType ) {
	if( !pAddress ) {
		return FALSE;
	}
	if( nType & MEM_RELEASE ) {
		// The freed pages go back to the heap, which hands them out again as normal memory, so
		// all of them must be readable and writable. nBytes is 0 for MEM_RELEASE as on Windows,
		// so the size comes from the heap.
		size_t nPageBytes = (size_t)getpagesize();
		size_t nBlockBytes = ma_window_UsableSize( pAddress ) & ~( nPageBytes - 1 );
		if( nBlockBytes ) {
			mprotect( pAddress, nBlockBytes, PROT_READ | PROT_WRITE );
		}
		ma_window_Free( pAddress );
	}
	return TRUE;
}

BOOL VirtualProtect( LPVOID pAddress, SIZE_T nBytes, DWORD nProtect, PDWORD pnOldProtect ) {
	size_t nPageBytes = (size_t)getpagesize();
	uintptr_t nStart = (uintptr_t)pAddress & ~(uintptr_t)( nPageBytes - 1 );
	uintptr_t nEnd = ( (uintptr_t)pAddress + nBytes + nPageBytes - 1 ) & ~(uintptr_t)( nPageBytes - 1 );

	if( mprotect( (void *)nStart, nEnd - nStart, _PosixProtection( nProtect ) ) != 0 ) {
		SetLastError( ERROR_INVALID_ADDRESS );
		return FALSE;
	}

	// The earlier protection is not recorded. Memory from VirtualAlloc() starts as PAGE_READWRITE.
	if( pnOldProtect ) {
		*pnOldProtect = PAGE_READWRITE;
	}
	return TRUE;
}


//////////////////////////////////////////////////////////////////////////////////////
// COM and startup:
//////////////////////////////////////////////////////////////////////////////////////

// File mapping is not implemented. The movie player is the only caller, and it reads the file
// in the normal way when CreateFileMappingA() returns NULL.
HANDLE CreateFileMappingA( HANDLE hFile, LPSECURITY_ATTRIBUTES pSecurity, DWORD nProtect, DWORD nMaxSizeHigh, DWORD nMaxSizeLow, LPCSTR pszName ) {
	SetLastError( ERROR_NOT_ENOUGH_MEMORY );
	return NULL;
}

LPVOID MapViewOfFile( HANDLE hMapping, DWORD nAccess, DWORD nOffsetHigh, DWORD nOffsetLow, SIZE_T nBytes ) {
	SetLastError( ERROR_INVALID_HANDLE );
	return NULL;
}

BOOL UnmapViewOfFile( LPCVOID pView ) {
	SetLastError( ERROR_INVALID_ADDRESS );
	return FALSE;
}

HRESULT CoInitialize( LPVOID pReserved ) {
	return S_OK;
}

void CoUninitialize( void ) {
}

// This runs before main(). The start path of the executable can be relative, and it is only
// correct before the game changes the current directory.
__attribute__((constructor)) static void _ShimStartup( void ) {
	char szStarted[ _PATH_BYTES ];

	if( !_nStartNanoseconds ) {
		_nStartNanoseconds = _Nanoseconds();
	}
#if defined(__APPLE__)
	{
		uint32_t nSize = sizeof( szStarted );

		if( _NSGetExecutablePath( szStarted, &nSize ) != 0 ) {
			strcpy( szStarted, "/" );
		}
	}
#else
	{
		// /proc/self/exe is the running executable. A readlink that does not fit
		// leaves the buffer empty, which the caller treats as the root.
		ssize_t nBytes = readlink( "/proc/self/exe", szStarted, sizeof( szStarted ) - 1 );

		if( nBytes <= 0 ) {
			strcpy( szStarted, "/" );
		} else {
			szStarted[nBytes] = 0;
		}
	}
#endif
	_MakeAbsolute( _szExePath, sizeof( _szExePath ), szStarted );
}
