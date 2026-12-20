// main_win.cpp - Win32 entry point for the PC (fang2) build of Metal Arms.
//
// The retail PC build used MFC: App/ma/win/ma_win.cpp declared a CWinApp whose
// InitInstance() created CMa_winDlg, a modal dialog that collected the master
// file, video mode and a pile of debug toggles, then called gameloop_Start()
// from its Run button. mingw has no MFC, so this replaces that shell.
//
// What it keeps:
//   - the same fang_Init() / Fang_ConfigDefs / fang_Startup() sequence,
//   - the same gameloop_Start() parameters,
//   - settings persistence through the existing CSettings,
//   - the same video-mode defaults the engine would have picked.
//
// What it drops:
//   - the settings/asset-picker dialogs themselves (CMa_winDlg, CPickAsset,
//     CVidMode, CInputEmulation are all CDialog subclasses),
//   - the debug-only toggles, which only mattered to the developer's shell.
//
// The game itself is untouched: the engine registers its own window class in
// fdx8vid.cpp and creates the rendering window itself.

#include "fang.h"
#include "ffile.h"
#include "pc_mods.h"
#include "fvid.h"
#include "fdx8vid.h"

#include "../gameloop.h"
#include "../gamepad.h"	// Gamepad_fMouseSensitivity
#include "faudio.h"		// FAudio_f2DVolumeScale, FAudio_fMinDistanceFraction
#include "fpadio.h"		// fpadio_SetSynthKeyOverrides, FPADIO_INPUT_*
#include "Settings.h"
#include "xiso_extract.h"

#if defined(MA_LINUX)
#include <SDL3/SDL.h>
#endif
#include "fmovie2.h"
#include "floop.h"
#include "ffile.h"

#include <windows.h>
#if defined(__APPLE__) || defined(MA_LINUX)
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>
#include <ucontext.h>
#else
#include <mmsystem.h>	// timeBeginPeriod/timeEndPeriod
#include <tlhelp32.h>
#include <commdlg.h>
#include <shlobj.h>
#endif
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

// Matches the retail PC defaults (App/ma/win/ma_winDlg.cpp).
// The retail Xbox main hardcodes "d:\\MOVIES\\". Derive it from the master
// file instead, so an install on any other drive still finds its movies.
static char _szMoviePath[512] = "MOVIES\\";

// ---------------------------------------------------------------------------
// Diagnostics
// ---------------------------------------------------------------------------
//
// The engine routes every DEVPRINTF through Fang_ConfigDefs.pFang_FcnPrintf.
// Leaving that NULL, as this file originally did, throws all of it away, so a
// failure during startup produced no output at all.
//
// Destinations, split by urgency (2026-10-09): stdout carries only urgent
// lines -- startup status, the crash dump, and engine lines that look like
// errors (_FangPrintf). Debug volume goes to ma_win_log.txt beside the
// executable instead: each line to an unredirected Wine console is a console
// round-trip, which is what made loads crawl.
//
// The file is gated on the Debug/LogFile ini flag, read before the launch
// dialog and re-applied after it, so the dialog's "Debug log file" checkbox
// wins for the session. Default OFF: a normal launch writes nothing, and the
// engine's output is then the error-looking lines on stdout only. Tick the
// box for a run you intend to read. The crash handler flushes whichever is
// open.
static FILE *_pLogFile = NULL;
//R69: bump this every round; it is printed in the log header (see the banner).
#define MA_PORT_ROUND	"R167"
// Optional banner tag for one-off configurations (CMake MA_BUILD_TAG, e.g.
// " (O2)"); empty in the normal build so the round alone identifies the exe.
#ifndef MA_PORT_BUILD_TAG
#define MA_PORT_BUILD_TAG ""
#endif

static BOOL _bLogFileEnabled = FALSE;

//R62: defined in ma_winDlg.cpp (next to the _DevPrintf choke point).
extern BOOL FWin_bTEMPDebugProbes;
//R68: separate diagnostic for the wire/light-pass question (see fdx8mesh.cpp).
extern BOOL FWin_bTEMPDebugLightForce;
//R70: cull-only half of the wire diagnostic (see fdx8mesh.cpp).
extern BOOL FWin_bTEMPDebugCullNone;
#define _LOGFILE_DEFAULT 0

// PC port: development mode (-dev / autorun) vs retail mode (default / play).
// Retail hides the launch dialog's dev rows, keeps the debug log off no matter
// what the ini says, and sets Gameloop_bRetailMode before the game starts.
static BOOL _bDevMode = FALSE;

// R165: input backend selection. SDL is the default because it gives the
// OpenCE-style cross-platform controller path; XInput and DirectInput remain
// selectable for A/B testing and for Windows XP.
static FPadio_Backend_e _eInputBackend = FPADIO_BACKEND_SDL;


static void _TraceV( const char *pszFormat, va_list Args )
{
	char szBuf[2048];
	vsnprintf( szBuf, sizeof(szBuf), pszFormat, Args );
	printf( "%s", szBuf );
	fflush( stdout );
	if ( _pLogFile ) { fputs( szBuf, _pLogFile ); fflush( _pLogFile ); }
}

static void _Trace( const char *pszFormat, ... )
{
	char szBuf[2048];
	va_list args;
	va_start( args, pszFormat );
	vsnprintf( szBuf, sizeof(szBuf), pszFormat, args );
	va_end( args );

	printf( "%s", szBuf );
	fflush( stdout );
	if ( _pLogFile ) {
		fputs( szBuf, _pLogFile );
		fflush( _pLogFile );
	}
}

static const char *_InputBackendName( FPadio_Backend_e oeBackend )
{
	switch( oeBackend ) {
	case FPADIO_BACKEND_SDL: return "SDL";
	case FPADIO_BACKEND_XINPUT: return "XInput";
	case FPADIO_BACKEND_DIRECTINPUT: return "DirectInput";
	case FPADIO_BACKEND_AUTO:
	default: return "Auto";
	}
}

static FPadio_Backend_e _ParseInputBackend( const char *pszName )
{
	if( !pszName ) return FPADIO_BACKEND_SDL;
	if( !_stricmp( pszName, "sdl" ) || !_stricmp( pszName, "sdl3" ) ) return FPADIO_BACKEND_SDL;
	if( !_stricmp( pszName, "xinput" ) ) return FPADIO_BACKEND_XINPUT;
	if( !_stricmp( pszName, "directinput" ) || !_stricmp( pszName, "dinput" ) ) return FPADIO_BACKEND_DIRECTINPUT;
	if( !_stricmp( pszName, "auto" ) ) return FPADIO_BACKEND_AUTO;
	return FPADIO_BACKEND_SDL;
}

// <exe dir>\ma_win_log.txt -- beside the executable, like every other file
// this port writes, so nothing lands in the Windows directory.
static void _LogFileBuildPath( char *pszOut, int nOutLen )
{
	if( !pszOut || nOutLen <= 0 ) return;
	pszOut[0] = '\0';
	// MA_LOG names the log file, and the non-Windows builds keep forward slashes.
	{
		const char *pszEnv = getenv( "MA_LOG" );
		if( pszEnv && pszEnv[0] ) {
			strncpy( pszOut, pszEnv, (size_t)nOutLen - 1 );
			pszOut[nOutLen - 1] = '\0';
			return;
		}
	}
	char szExe[MAX_PATH] = "";
	DWORD nLen = GetModuleFileName( NULL, szExe, MAX_PATH );
	if ( nLen == 0 || nLen >= MAX_PATH || nLen + 1 > (DWORD)nOutLen ) return;

	memcpy( pszOut, szExe, nLen + 1 );
	char *pSlash = strrchr( pszOut, '\\' );
	char *pFwd = strrchr( pszOut, '/' );
	if ( pFwd && ( !pSlash || pFwd > pSlash ) ) pSlash = pFwd;
	if ( pSlash ) { *(pSlash+1) = '\0'; } else { pszOut[0] = '\0'; }
	const size_t nUsed = strlen( pszOut );
	if( nUsed + 1 < (size_t)nOutLen ) {
		strncat( pszOut, "ma_win_log.txt", (size_t)nOutLen - nUsed - 1 );
	}
}

// Open or close the file log so it matches _bLogFileEnabled. Split out of
// _OpenLog because the launch dialog changes the flag after WinMain's first
// call: tick the box and the file opens for that session, untick and it closes.
static void _ApplyLogFileState( void )
{
	if( _bLogFileEnabled && !_pLogFile ) {
		char szLog[MAX_PATH];
		_LogFileBuildPath( szLog, MAX_PATH );
		if( szLog[0] ) {
			_pLogFile = fopen( szLog, "w" );
			if( _pLogFile ) {
				_Trace( "[ma] log file    : %s\n", szLog );
			}
		}
	}
	else if( !_bLogFileEnabled && _pLogFile ) {
		fclose( _pLogFile );
		_pLogFile = NULL;
	}
}

static void _OpenLog( void )
{
	// First lines of the run. These used to print before _LoadConfig ran (and
	// before the file could open), which is why _OpenLog moved after the config
	// read in WinMain.
	_ApplyLogFileState();

	char szExe[MAX_PATH] = "";
	if( GetModuleFileName( NULL, szExe, MAX_PATH ) ) {
		_Trace( "[ma] WinMain, exe = %s\n", szExe );
	}
	_Trace( "[ma] audio mix   : Volume2D=%.3f (%.1f dB) MinDistanceFraction=%.3f\n",
		FAudio_f2DVolumeScale,
		20.0f * (float)log10( (double)( FAudio_f2DVolumeScale > 0.0001f ? FAudio_f2DVolumeScale : 0.0001f ) ),
		FAudio_fMinDistanceFraction );
	_Trace( "[ma] input       : backend=%s\n", _InputBackendName( _eInputBackend ) );
}

// Also used by compat/mfc.cpp to report the game thread's lifecycle, which has
// to happen before and independently of the engine's own logging.
extern "C" void ma_win_Trace( const char *pszFormat, ... )
{
	va_list args;
	va_start( args, pszFormat );
	_TraceV( pszFormat, args );
	va_end( args );
}

// The engine's own logging: same signature as FangFcnPrintf_t. Debug-level --
// goes to the file log only, never to stdout, except lines that look like real
// errors: those reach stdout even with the file log off, so a broken run still
// says why it broke.
static void _FangPrintf( const char *pszFormat, FANG_VA_LIST Args )
{
	char szBuf[2048];
	vsnprintf( szBuf, sizeof(szBuf), pszFormat, Args );

	//[Debug] TempProbes (default off) gates the wire/orb investigative probes.
	//This is the real DEVPRINTF sink; the copy of this gate in the old MFC shell
	//(ma_winDlg.cpp) is not part of the build, which is why the probes kept
	//printing with TempProbes=0.
	if( !FWin_bTEMPDebugProbes &&
		( !strncmp( szBuf, "[ma] TEMP ", 10 ) || !strncmp( szBuf, "[AI] TEMP ", 10 ) ) ) {
		return;
	}

	if( _pLogFile ) {
		fputs( szBuf, _pLogFile );
		fflush( _pLogFile );
	}

	if( strstr( szBuf, "Error" ) || strstr( szBuf, "error" ) || strstr( szBuf, "ERROR" )
		|| strstr( szBuf, "failed" ) || strstr( szBuf, "Failed" ) || strstr( szBuf, "FAILED" )
		|| strstr( szBuf, "Could not" ) || strstr( szBuf, "could not" ) ) {
		printf( "%s", szBuf );
		fflush( stdout );
	}
}

// ---------------------------------------------------------------------------
// Crash logging
// ---------------------------------------------------------------------------
//
// A vectored exception handler installed before anything else runs, so a crash
// is recorded with its faulting address even when Windows Error Reporting
// swallows the process into a dialog. The address is what matters: ma_win.exe is
// built with DWARF, so it can be resolved to a source line afterwards.
//
// This deliberately logs only. Handling the fault would turn a hard crash into
// undefined behaviour.
#if defined(__APPLE__) || defined(MA_LINUX)

// The non-Windows builds log a fatal signal with the same first line as the
// Windows crash logger. With a non-relocated image the addresses resolve with
// addr2line directly.
static void _CrashSignal( int nSignal, siginfo_t *pInfo, void *pContext )
{
	char szLine[256];
	void *apFrames[64];
	ucontext_t *pUser = (ucontext_t *)pContext;
#if defined(__x86_64__)
	unsigned long long nPC = pUser ? (unsigned long long)pUser->uc_mcontext.gregs[REG_RIP] : 0;
	unsigned long long *pFrame = pUser ? (unsigned long long *)pUser->uc_mcontext.gregs[REG_RBP] : NULL;
#elif defined(__aarch64__) && defined(__APPLE__)
	unsigned long long nPC = pUser ? (unsigned long long)pUser->uc_mcontext->__ss.__pc : 0;
	unsigned long long *pFrame = pUser ? (unsigned long long *)pUser->uc_mcontext->__ss.__fp : NULL;
#elif defined(__aarch64__)
	// Linux: x29 is the frame pointer and the frame record holds [x29, x30],
	// the same pair the walk below expects on x86_64.
	unsigned long long nPC = pUser ? (unsigned long long)pUser->uc_mcontext.pc : 0;
	unsigned long long *pFrame = pUser ? (unsigned long long *)pUser->uc_mcontext.regs[29] : NULL;
#else
	unsigned long long nPC = 0;
	unsigned long long *pFrame = NULL;
#endif
	int nFrames = 0;
	int nLen = snprintf( szLine, sizeof(szLine),
		"[ma] *** CRASH *** signal %d, fault address %p, pc 0x%llx\n",
		nSignal, pInfo ? pInfo->si_addr : NULL, nPC );

	// The line is written before the frames are read, so that a fault in the
	// frame walk does not lose it.
	write( STDOUT_FILENO, szLine, (size_t)nLen );
	if( _pLogFile ) {
		fflush( _pLogFile );
		write( fileno( _pLogFile ), szLine, (size_t)nLen );
	}

	// The DWARF unwinder follows frames on the heap stack on x86_64; the frame
	// records are followed by hand as well, because the window stack is a heap
	// block inside the 4 GB window and not the stack the system knows.
	nFrames = backtrace( apFrames, 64 );
	write( STDOUT_FILENO, "[ma] backtrace:\n", 16 );
	backtrace_symbols_fd( apFrames, nFrames, STDOUT_FILENO );
	if( _pLogFile ) {
		backtrace_symbols_fd( apFrames, nFrames, fileno( _pLogFile ) );
	}
	if( pFrame && ma_window_Contains( pFrame ) ) {
		nFrames = 0;
		apFrames[nFrames++] = (void *)nPC;
		while( nFrames < 64 && !( (unsigned long long)pFrame & 7 ) && ma_window_Contains( pFrame ) && pFrame[1] ) {
			unsigned long long *pCaller = (unsigned long long *)pFrame[0];

			apFrames[nFrames++] = (void *)pFrame[1];
			if( pCaller <= pFrame ) {
				break;
			}
			pFrame = pCaller;
		}
		write( STDOUT_FILENO, "[ma] frame walk:\n", 17 );
		backtrace_symbols_fd( apFrames, nFrames, STDOUT_FILENO );
		if( _pLogFile ) {
			backtrace_symbols_fd( apFrames, nFrames, fileno( _pLogFile ) );
		}
	}

	signal( nSignal, SIG_DFL );
	raise( nSignal );
}

static void _InstallCrashSignals( void )
{
	static const int anSignals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP };
	static char acSignalStack[256 * 1024];
	stack_t SignalStack;
	struct sigaction Action;
	u32 i;

	// The handler gets its own stack, so that it also runs after a stack overflow.
	memset( &SignalStack, 0, sizeof(SignalStack) );
	SignalStack.ss_sp = acSignalStack;
	SignalStack.ss_size = sizeof(SignalStack);
	sigaltstack( &SignalStack, NULL );

	memset( &Action, 0, sizeof(Action) );
	Action.sa_sigaction = _CrashSignal;
	Action.sa_flags = SA_SIGINFO | SA_ONSTACK;
	sigemptyset( &Action.sa_mask );
	for( i = 0; i < sizeof(anSignals) / sizeof(anSignals[0]); i++ ) {
		sigaction( anSignals[i], &Action, NULL );
	}
}

#else

static LONG WINAPI _CrashLogger( EXCEPTION_POINTERS *pEP )
{
	if( !pEP || !pEP->ExceptionRecord ) return EXCEPTION_CONTINUE_SEARCH;

	const EXCEPTION_RECORD *pRec = pEP->ExceptionRecord;

	// 0x40010005 and 0x40010006 are the OutputDebugString family (the ANSI and
	// Unicode variants), raised inside kernel32/kernelbase when nothing is
	// attached to read the string. They are not faults -- execution continues --
	// and they arrive in bursts, including from the console Ctrl-C handler during
	// shutdown, so logging them only buries a real one.
	if( pRec->ExceptionCode == 0x40010005u || pRec->ExceptionCode == 0x40010006u ) {
		return EXCEPTION_CONTINUE_SEARCH;
	}

	_Trace( "\n[ma] *** CRASH ***\n" );
	_Trace( "[ma] exception code : 0x%08lX\n", (unsigned long)pRec->ExceptionCode );
	_Trace( "[ma] faulting addr  : 0x%08lX\n", (unsigned long)pRec->ExceptionAddress );
	// ExceptionInformation is not a register dump: on an AV it holds only
	// [0]=read/write and [1]=target address, and the slots past that are stale
	// garbage.  The real register state lives in ContextRecord.
	const CONTEXT *pCtx = pEP->ContextRecord;
	if( pCtx )
	{
		_Trace( "[ma] EIP=%08lX ESP=%08lX EBP=%08lX\n",
			(unsigned long)pCtx->Eip, (unsigned long)pCtx->Esp, (unsigned long)pCtx->Ebp );
		_Trace( "[ma] EAX=%08lX EBX=%08lX ECX=%08lX EDX=%08lX ESI=%08lX EDI=%08lX\n",
			(unsigned long)pCtx->Eax, (unsigned long)pCtx->Ebx,
			(unsigned long)pCtx->Ecx, (unsigned long)pCtx->Edx,
			(unsigned long)pCtx->Esi, (unsigned long)pCtx->Edi );
	}

	if( pRec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && pRec->NumberParameters >= 2 )
	{
		_Trace( "[ma] access %s   target 0x%08lX\n",
			pRec->ExceptionInformation[0] ? "WRITE" : "READ",
			(unsigned long)pRec->ExceptionInformation[1] );
	}

	// Name the module the address belongs to, so a fault inside a DLL is
	// distinguishable from one in our own code.
	HMODULE hMod = NULL;
	if( GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
	                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        (LPCTSTR)pRec->ExceptionAddress, &hMod ) )
	{
		char szMod[MAX_PATH] = "";
		if( GetModuleFileNameA( hMod, szMod, MAX_PATH ) )
		{
			_Trace( "[ma] in module      : %s\n", szMod );
		}
		_Trace( "[ma] module base    : 0x%08lX  (offset 0x%08lX)\n",
			(unsigned long)(ULONG_PTR)hMod,
			(unsigned long)( (ULONG_PTR)pRec->ExceptionAddress - (ULONG_PTR)hMod ) );
	}
	// Return addresses of the faulting call chain.  This runs on the faulting
	// thread, so the range from ESP upward is already-used, committed stack.
	if( pCtx )
	{
		const unsigned int *pStack = (const unsigned int *)(ULONG_PTR)pCtx->Esp;
		int i;
		_Trace( "[ma] stack:" );
		for( i = 0; i < 24; i++ ) _Trace( " %08X", pStack[i] );
		_Trace( "\n" );

		// EBP is not reliable at -O2 (frame pointers are omitted), so scan the
		// used stack for words that point into this executable. These are the
		// likely return addresses; symbolize the offsets with the matching .dbg.
		HMODULE hMain = GetModuleHandleA( NULL );
		if( hMain )
		{
			const unsigned int uMain = (unsigned int)(ULONG_PTR)hMain;
			_Trace( "[ma] stackret:" );
			int nPrinted = 0;
			for( i = 0; i < 256 && nPrinted < 32; ++i )
			{
				const unsigned int uValue = pStack[i];
				if( !uValue ) continue;
				HMODULE hFound = NULL;
				if( GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
										GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
										(LPCSTR)(ULONG_PTR)uValue, &hFound ) &&
					hFound == hMain )
				{
					_Trace( " %08X(+%X)", uValue, uValue - uMain );
					++nPrinted;
				}
			}
			_Trace( "\n" );
		}
	}

	// Module bases, so stack words and the fault address can be attributed to
	// a module offline (GetModuleHandleEx above only covers the fault address).
	HANDLE hSnap = CreateToolhelp32Snapshot( TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId() );
	if( hSnap != INVALID_HANDLE_VALUE )
	{
		MODULEENTRY32 Me;
		int nMods = 0;
		memset( &Me, 0, sizeof( Me ) );
		Me.dwSize = sizeof( Me );
		if( Module32First( hSnap, &Me ) )
		{
			do
			{
				_Trace( "[ma] module %08lX %s\n", (unsigned long)(ULONG_PTR)Me.modBaseAddr, Me.szModule );
			} while( ++nMods < 96 && Module32Next( hSnap, &Me ) );
		}
		CloseHandle( hSnap );
	}

	fflush( stdout );
	if( _pLogFile ) fflush( _pLogFile );
	return EXCEPTION_CONTINUE_SEARCH;
}

#endif	// !__APPLE__ && !MA_LINUX

// ---------------------------------------------------------------------------
// Global startup configuration, filled by the dialog and read by _RunGame.
// ---------------------------------------------------------------------------

static char _szMasterFile[512]	= "";
static char _szModRoot[512]		= "";  // runtime profile folder; empty = vanilla
static BOOL _bModRootFromCommandLine = FALSE;
static BOOL _bModRootFromEnvironment = FALSE;
static BOOL _bModsEnabled = FALSE;  // launcher checkbox; default off = retail behavior
static char _szGameRootPath[512]	= "";  // dir of master file, trailing slash; loose .wvs live here
static char _szExeDir[512]		= "";  // exe dir, trailing slash
static char _szAssetsDir[512]		= "";  // <exe>\assets\ when that layout is present
static char _szLevelFile[256]	= "";
static char _szScreenshotDir[512]	= "";
static u32  _nScreenWidth			= 640;
static u32  _nScreenHeight		= 480;
static u32  _nColorBits			= 32;
static BOOL _bFullscreen		= FALSE;
static u32  _nDisplay			= 0;	// D3D adapter number, 0 = the main display of Windows
static u32  _nMSAA				= 0;	//R139: requested sample count, 0=off
static s32  _nFrameRateCap		= 60;	// frames per second while the governor is off, 0 = no limit

// Debug settings that the launch dialog exposes. They are gated on Developer
// mode and ignored in retail.
static BOOL _bPlayerDeath		= TRUE;	// debug: off = player never dies
static BOOL _bViewBounds		= GAMELOOP_DEFAULT_VIEW_BOUNDS;
static BOOL _bDebugAI			= FALSE;
// Debug weapon toggle: the pre-R129 Scatter Blaster applied the whole damage
// profile to every pellet. Off keeps the retail one-representative-pellet
// grouping. The stored setting survives between runs; the global the weapon
// reads is gated to developer mode in _RunGame.
static BOOL _bBrokenScatterBlaster = FALSE;
BOOL MA_bBrokenScatterBlaster	= FALSE;

// Control identifiers.
#define _ID_MASTEREDIT		1000
#define _ID_BROWSE			1001
#define _ID_LEVELEDIT		1002
#define _ID_SSHOTEDIT		1003
#define _ID_WIDTH			1004
#define _ID_HEIGHT			1005
#define _ID_COLORBITS		1006
#define _ID_START			1007
#define _ID_CANCEL			1008
#define _ID_BROWSE_SSHOT	1010
#define _ID_STATUS			1009
#define _ID_FULLSCREEN		1011
#define _ID_DEBUGLOG		1012
#define _ID_EXTRACT_ISO	1013
#define _ID_START_DEV		1014
#define _ID_MSAA			1015
#define _ID_MODS			1016
#define _ID_DISPLAY			1017

// Tab strip and the settings that moved out of the ini.
#define _ID_TAB_FIRST		1020
#define _ID_MOVIESCALING	1030
#define _ID_FRAMECAP		1031
#define _ID_MODROOTEDIT		1032
#define _ID_BROWSE_MODROOT	1033
#define _ID_AUDIO2D			1034
#define _ID_AUDIOMIN		1035
#define _ID_INPUTBACKEND	1036
#define _ID_MOUSESENS		1037
#define _ID_PLAYERDEATH		1039
#define _ID_VIEWBOUNDS		1041
#define _ID_DEBUGAI			1043
#define _ID_DEVMODE			1045
#define _ID_KEYMAP_FIRST	1046
#define _ID_TEMPPROBES		1058
#define _ID_WIRELIGHT		1059
#define _ID_WIRECULL		1060
#define _ID_BROKENSCATTER	1061

static HWND _hwndStatus = NULL;
static BOOL _bStartRequested = FALSE;

static void _SetStatus( const char *pszText )
{
	if( _hwndStatus ) {
		SetWindowText( _hwndStatus, pszText );
	}
}

// ---------------------------------------------------------------------------
// Persistence

// [KEYMAP] key-name parsing (phase 2): a [KEYMAP] value is a single key
// name -- a letter or digit, "0xNN" for a raw virtual-key code, or one of the
// names below. Returns 0 for anything unrecognized.
static u32 _ParseKeyName( const char *pszName )
{
	static const struct { const char *psz; u32 vk; } _aNames[] = {
		{ "Space",     VK_SPACE },   { "Tab",       VK_TAB },
		{ "Return",    VK_RETURN },  { "Enter",     VK_RETURN },
		{ "Escape",    VK_ESCAPE },  { "Esc",       VK_ESCAPE },
		{ "Backspace", VK_BACK },    { "LShift",    VK_LSHIFT },
		{ "RShift",    VK_RSHIFT },  { "LCtrl",     VK_LCONTROL },
		{ "RCtrl",     VK_RCONTROL },{ "LAlt",      VK_LMENU },
		{ "RAlt",      VK_RMENU },   { "Up",        VK_UP },
		{ "Down",      VK_DOWN },    { "Left",      VK_LEFT },
		{ "Right",     VK_RIGHT },   { "LButton",   VK_LBUTTON },
		{ "RButton",   VK_RBUTTON }, { "MButton",   VK_MBUTTON },
		{ "Insert",    VK_INSERT },  { "Delete",    VK_DELETE },
		{ "Home",      VK_HOME },    { "End",       VK_END },
		{ "PageUp",    VK_PRIOR },   { "PageDown",  VK_NEXT },
		{ "CapsLock",  VK_CAPITAL }, { "Comma",     VK_OEM_COMMA },
		{ "Period",    VK_OEM_PERIOD },{ "Slash",    VK_OEM_2 },
		{ "Semicolon", VK_OEM_1 },   { "Quote",     VK_OEM_7 },
		{ "LBracket",  VK_OEM_4 },   { "RBracket",  VK_OEM_6 },
		{ "Minus",     VK_OEM_MINUS },{ "Equals",    VK_OEM_PLUS },
		{ "Grave",     VK_OEM_3 },   { "Backslash", VK_OEM_5 },
		{ "F1",  VK_F1 },  { "F2",  VK_F2 },  { "F3",  VK_F3 },  { "F4",  VK_F4 },
		{ "F5",  VK_F5 },  { "F6",  VK_F6 },  { "F7",  VK_F7 },  { "F8",  VK_F8 },
		{ "F9",  VK_F9 },  { "F10", VK_F10 }, { "F11", VK_F11 }, { "F12", VK_F12 },
	};
	u32 i;

	// Single letter or digit: the character itself (upper-cased).
	if( ( 1 == strlen( pszName ) ) &&
		( ( ( pszName[0] >= 'a' ) && ( pszName[0] <= 'z' ) ) || ( ( pszName[0] >= 'A' ) && ( pszName[0] <= 'Z' ) ) ||
		  ( ( pszName[0] >= '0' ) && ( pszName[0] <= '9' ) ) ) )
	{
		char c = pszName[0];
		if( ( c >= 'a' ) && ( c <= 'z' ) ) { c -= 32; }
		return (u32)(unsigned char)c;
	}

	// Explicit virtual-key code.
	if( ( '0' == pszName[0] ) && ( ( 'x' == pszName[1] ) || ( 'X' == pszName[1] ) ) ) {
		return (u32)strtoul( pszName + 2, NULL, 16 );
	}

	for( i = 0; i < sizeof( _aNames ) / sizeof( _aNames[0] ); ++i ) {
		if( 0 == _stricmp( pszName, _aNames[i].psz ) ) {
			return _aNames[i].vk;
		}
	}
	return 0;
}

// The keyboard actions the launcher edits. The order is the row order of the
// Input page; _aszKeyMap keeps the text the user typed so a blank entry keeps
// the default binding and an unrecognized one is reported by _ApplyKeyMap.
#define _MAX_KEY_ACTIONS 12
static const struct { const char *pszName; const char *pszLabel; int nInputID; } _aKeyActions[_MAX_KEY_ACTIONS] = {
	{ "Jump",            "Jump",             FPADIO_INPUT_CROSS_BOTTOM },
	{ "SelectPrimary",   "Primary",          FPADIO_INPUT_CROSS_RIGHT },
	{ "SelectSecondary", "Secondary",        FPADIO_INPUT_CROSS_LEFT },
	{ "Action",          "Action",           FPADIO_INPUT_CROSS_TOP },
	{ "Start",           "Start",            FPADIO_INPUT_START },
	{ "Back",            "Back",             FPADIO_INPUT_XB_DBUTTON_BACK },
	{ "Fire",            "Fire",             FPADIO_INPUT_TRIGGER_RIGHT },
	{ "Aim",             "Aim",              FPADIO_INPUT_TRIGGER_LEFT },
	{ "Black",           "Black",            FPADIO_INPUT_XB_ABUTTON_BLACK },
	{ "White",           "White",            FPADIO_INPUT_XB_ABUTTON_WHITE },
	{ "Crouch",          "Crouch",           FPADIO_INPUT_XB_DBUTTON_STICK_LEFT },
	{ "Melee",           "Melee",            FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT },
};
static char _aszKeyMap[_MAX_KEY_ACTIONS][64];

static void _ApplyKeyMap( void )
{
	u32 auKeys[ FPADIO_MAX_INPUTS ];
	int i;

	fang_MemZero( auKeys, sizeof( auKeys ) );
	for( i = 0; i < _MAX_KEY_ACTIONS; ++i ) {
		if( _aszKeyMap[i][0] ) {
			u32 uVK = _ParseKeyName( _aszKeyMap[i] );
			if( uVK ) {
				auKeys[ _aKeyActions[i].nInputID - 1 ] = uVK;
			} else {
				DEVPRINTF( "[ma] [KEYMAP] %s=%s: unknown key name; using the default binding.\n",
					_aKeyActions[i].pszName, _aszKeyMap[i] );
			}
		}
	}
	fpadio_SetSynthKeyOverrides( auKeys );
}

// A relative ModRoot is relative to the exe, which is where the packaged
// mods\ folder lives. Store an absolute path so the mod loader and the
// launcher agree no matter what the current directory is.
static void _NormalizeModRoot( void )
{
	if( !_szModRoot[0] ) {
		return;
	}
	char szFull[MAX_PATH];
	const BOOL bAbsolute = ( ( _szModRoot[0] == '\\' ) || ( _szModRoot[0] == '/' ) ||
		( _szModRoot[1] == ':' ) );
	const char *pszPath = _szModRoot;
	if( !bAbsolute && _szExeDir[0] ) {
		snprintf( szFull, sizeof(szFull), "%s%s", _szExeDir, _szModRoot );
		pszPath = szFull;
	}
	if( GetFullPathNameA( pszPath, sizeof(_szModRoot), _szModRoot, NULL ) == 0 ) {
		_szModRoot[0] = '\0';
	}
}
// ---------------------------------------------------------------------------

static void _BuildExeDir( void )
{
	_szExeDir[0] = '\0';
	char szExe[MAX_PATH] = "";
	DWORD nLen = GetModuleFileName( NULL, szExe, MAX_PATH );
	if( nLen == 0 || nLen >= MAX_PATH ) return;
	strncpy( _szExeDir, szExe, sizeof(_szExeDir) - 1 );
	_szExeDir[sizeof(_szExeDir) - 1] = '\0';
	char *pSlash = strrchr( _szExeDir, '\\' );
	char *pFwd   = strrchr( _szExeDir, '/' );
	if( pFwd && ( !pSlash || pFwd > pSlash ) ) pSlash = pFwd;
	if( pSlash ) { *(pSlash + 1) = '\0'; }
	else { _szExeDir[0] = '\0'; }
}

static BOOL _FileExistsA( const char *pszPath )
{
	return( pszPath && pszPath[0] && GetFileAttributesA( pszPath ) != INVALID_FILE_ATTRIBUTES );
}

// Phase 1 portable layout: prefer <exe>\assets\mettlearms_xb.mst. Keep the
// stored/current path and the old flat <exe>\mettlearms_xb.mst as fallbacks,
// so existing installs keep working and a moved folder self-heals.
static void _ResolveAssetPaths( void )
{
	char szMst[MAX_PATH];

	_BuildExeDir();
	snprintf( _szAssetsDir, sizeof(_szAssetsDir), "%sassets\\", _szExeDir );

	snprintf( szMst, sizeof(szMst), "%smettlearms_xb.mst", _szAssetsDir );
	if( _FileExistsA( szMst ) ) {
		strncpy( _szMasterFile, szMst, sizeof(_szMasterFile) - 1 );
		_szMasterFile[sizeof(_szMasterFile) - 1] = '\0';
		return;
	}

	if( _szMasterFile[0] && _FileExistsA( _szMasterFile ) ) {
		return;
	}

	snprintf( szMst, sizeof(szMst), "%smettlearms_xb.mst", _szExeDir );
	if( _FileExistsA( szMst ) ) {
		strncpy( _szMasterFile, szMst, sizeof(_szMasterFile) - 1 );
		_szMasterFile[sizeof(_szMasterFile) - 1] = '\0';
		return;
	}

	// Nothing usable: drop a stale stored path so the dialog asks instead of
	// reporting "Cannot open master file" for a folder that moved.
	_szMasterFile[0] = '\0';
}

static void _LoadConfig( void )
{
	CSettings& oSettings = CSettings::GetCurrent();

	_BuildExeDir();
	oSettings.ReadCustomString( "Paths", "MasterFile", "", _szMasterFile, sizeof(_szMasterFile) );
	oSettings.ReadCustomString( "Paths", "Level", "", _szLevelFile, sizeof(_szLevelFile) );
	if( !_bModRootFromCommandLine ) {
		oSettings.ReadCustomString( "Paths", "ModRoot", "", _szModRoot, sizeof(_szModRoot) );
		char szEnv[MAX_PATH];
		const DWORD nEnv = GetEnvironmentVariableA( "MA_PORT_MOD_ROOT", szEnv, sizeof(szEnv) );
		if( nEnv > 0 && nEnv < sizeof(szEnv) ) {
			strncpy( _szModRoot, szEnv, sizeof(_szModRoot) - 1 );
			_szModRoot[sizeof(_szModRoot) - 1] = '\0';
			_bModRootFromEnvironment = TRUE;
		}
	}
	_NormalizeModRoot();
	_bModsEnabled = oSettings.ReadCustomInt( "Mods", "Enabled", 0 ) ? TRUE : FALSE;
	// A test launch or an automated environment override is explicit; it may
	// turn mod loading on for this run without changing the saved checkbox.
	if( _bModRootFromCommandLine || _bModRootFromEnvironment ) {
		_bModsEnabled = TRUE;
	}
	_ResolveAssetPaths();
	oSettings.ReadCustomString( "Paths", "ScreenshotDir", _szExeDir, _szScreenshotDir, sizeof(_szScreenshotDir) );
	if( _szScreenshotDir[0] == '\0' || strcmp( _szScreenshotDir, "." ) == 0 ) {
		strncpy( _szScreenshotDir, _szExeDir, sizeof(_szScreenshotDir) - 1 );
		_szScreenshotDir[sizeof(_szScreenshotDir) - 1] = '\0';
	}
	{
		char szMovieScale[32] = "fit";
		oSettings.ReadCustomString( "Video", "MovieScaling", "fit", szMovieScale, sizeof(szMovieScale) );
		if( !fclib_stricmp( szMovieScale, "fill" ) ) {
			FMovie2_nScalingMode = 1;
		} else if( !fclib_stricmp( szMovieScale, "stretch" ) ) {
			FMovie2_nScalingMode = 2;
		} else {
			FMovie2_nScalingMode = 0;
		}
	}
	_nScreenWidth  = oSettings.ReadCustomInt( "Video", "Width",  640 );
	_nScreenHeight = oSettings.ReadCustomInt( "Video", "Height", 480 );
	_nColorBits    = oSettings.ReadCustomInt( "Video", "ColorBits", 32 );
	_bFullscreen   = oSettings.ReadCustomInt( "Video", "Fullscreen", 0 ) ? TRUE : FALSE;
#if !defined(__APPLE__)
	_nDisplay      = oSettings.ReadCustomInt( "Video", "Display", 0 );
#endif
	//R139: MSAA is a requested sample count; 1x is not a D3D multisample type,
	//and more than 16 is clamped rather than silently ignored. Default off.
	{
		int nMSAA = oSettings.ReadCustomInt( "Video", "MSAA", 0 );
		if( nMSAA > 16 ) nMSAA = 16;
		if( nMSAA < 2 ) nMSAA = 0;
		_nMSAA = (u32)nMSAA;
		FDX8Vid_nRequestedMSAA = _nMSAA;
	}
	// The game logic was tuned for the 60 fps of the Xbox, so that is the default.
	_nFrameRateCap = oSettings.ReadCustomInt( "Video", "FrameRateCap", 60 );
	if( _nFrameRateCap < 0 ) _nFrameRateCap = 0;
	_bLogFileEnabled = oSettings.ReadCustomInt( "Debug", "LogFile", _LOGFILE_DEFAULT ) ? TRUE : FALSE;
	// Debug option: off makes the player invulnerable/deathless, so retail
	// ignores it and _RunGame forces player death on.
	_bPlayerDeath = oSettings.ReadCustomInt( "Debug", "PlayerDeath", 1 ) ? TRUE : FALSE;
	_bViewBounds = oSettings.ReadCustomInt( "Debug", "ViewBounds", GAMELOOP_DEFAULT_VIEW_BOUNDS ) ? TRUE : FALSE;
	_bDebugAI = oSettings.ReadCustomInt( "Debug", "DebugAI", 0 ) ? TRUE : FALSE;
	_bBrokenScatterBlaster = oSettings.ReadCustomInt( "Debug", "BrokenScatterBlaster", 0 ) ? TRUE : FALSE;
	MA_bBrokenScatterBlaster = ( _bDevMode && _bBrokenScatterBlaster ) ? TRUE : FALSE;
	//R62: the R45-R61 invisibility-hunt probes are opt-in (see ma_winDlg.cpp).
	FWin_bTEMPDebugProbes = oSettings.ReadCustomInt( "Debug", "TempProbes", 0 ) ? TRUE : FALSE;
	//R68: forces only the diffuse (light) pass of the watched meshes to flat white.
	//Independent of TempProbes on purpose: that one also enables the pin force,
	//which paints the very meshes this diagnostic is meant to observe.
	FWin_bTEMPDebugLightForce = oSettings.ReadCustomInt( "Debug", "WireLightForce", 0 ) ? TRUE : FALSE;
	//R70: cull-only variant of the same diagnostic.
	FWin_bTEMPDebugCullNone = oSettings.ReadCustomInt( "Debug", "WireCullNone", 0 ) ? TRUE : FALSE;

	// Retail mode disables debug: the file log stays off regardless of the ini.
	// The stored value survives for dev runs - _SaveConfig only writes it there.
	if( !_bDevMode ) {
		_bLogFileEnabled = FALSE;
	}


	// [Audio] mix tuning. Whether a mix sounds right is judged by ear, not read
	// off the code, so both knobs that decide the 2D-vs-3D balance are editable
	// here rather than baked into fdx8audio -- see faudio.h for what each one
	// means. _SaveConfig writes them back so they show up in the file.
	{
		f32 f2D  = oSettings.ReadCustomFloat( "Audio", "Volume2D", FAUDIO_DEFAULT_2D_VOLUME_SCALE );
		f32 fMin = oSettings.ReadCustomFloat( "Audio", "MinDistanceFraction", FAUDIO_DEFAULT_MIN_DISTANCE_FRACTION );
		// Clamp: 0 silences every 2D sound, a fat-fingered 10 would blast.
		if( f2D  < 0.0f )  { f2D  = 0.0f; }
		if( f2D  > 1.0f )  { f2D  = 1.0f; }
		if( fMin < 0.05f ) { fMin = 0.05f; }
		if( fMin > 1.0f )  { fMin = 1.0f; }
		FAudio_f2DVolumeScale       = f2D;
		FAudio_fMinDistanceFraction = fMin;
	}

	// [Input] Backend. Default SDL3 (the OpenCE-style cross-platform path);
	// XInput and DirectInput remain selectable for A/B testing and for
	// Windows XP machines that prefer the legacy stack.
	{
		char szBackend[32] = "";
		oSettings.ReadCustomString( "Input", "Backend", "SDL", szBackend, sizeof( szBackend ) );
		_eInputBackend = _ParseInputBackend( szBackend );
		fpadio_SetBackend( _eInputBackend );
	}

	// Mouse look sensitivity (phase 1): scales only the mouse-look deltas in
	// CPlayer::Work, not the sticks. Clamp to a sane band so a typo cannot
	// freeze or rocket the view.
	Gamepad_fMouseSensitivity = oSettings.ReadCustomFloat( "Mouse", "Sensitivity", 1.0f );
	if( Gamepad_fMouseSensitivity < 0.1f ) {
		Gamepad_fMouseSensitivity = 0.1f;
	} else if( Gamepad_fMouseSensitivity > 10.0f ) {
		Gamepad_fMouseSensitivity = 10.0f;
	}

	// [KEYMAP] button overrides (phase 2): optional per-action bindings for
	// the keyboard synth. Absent entry = default binding (see fdx8padio.cpp;
	// documented in HANDOFF.md). Buttons only; WASD / IJKL / arrows are fixed.
	for( int i = 0; i < _MAX_KEY_ACTIONS; ++i ) {
		oSettings.ReadCustomString( "KEYMAP", _aKeyActions[i].pszName, "", _aszKeyMap[i], sizeof( _aszKeyMap[i] ) );
	}
	_ApplyKeyMap();
}

static void _SaveConfig( void )
{
	CSettings& oSettings = CSettings::GetCurrent();

	oSettings.WriteCustomString( "Paths", "MasterFile", _szMasterFile );
	oSettings.WriteCustomString( "Paths", "Level", _szLevelFile );
	oSettings.WriteCustomInt( "Mods", "Enabled", _bModsEnabled ? 1 : 0 );
	if( !_bModRootFromCommandLine && !_bModRootFromEnvironment ) {
		oSettings.WriteCustomString( "Paths", "ModRoot", _szModRoot );
	}
	oSettings.WriteCustomString( "Paths", "ScreenshotDir", _szScreenshotDir );
	oSettings.WriteCustomString( "Video", "MovieScaling",
		( FMovie2_nScalingMode == 1 ) ? "fill" : ( ( FMovie2_nScalingMode == 2 ) ? "stretch" : "fit" ) );
	oSettings.WriteCustomInt( "Video", "Width", _nScreenWidth );
	oSettings.WriteCustomInt( "Video", "Height", _nScreenHeight );
	oSettings.WriteCustomInt( "Video", "ColorBits", _nColorBits );
	oSettings.WriteCustomInt( "Video", "Fullscreen", _bFullscreen ? 1 : 0 );
	oSettings.WriteCustomInt( "Video", "Display", (int)_nDisplay );
	oSettings.WriteCustomInt( "Video", "MSAA", (int)_nMSAA );
	oSettings.WriteCustomInt( "Video", "FrameRateCap", (int)_nFrameRateCap );
	if( _bDevMode ) {
		oSettings.WriteCustomInt( "Debug", "LogFile", _bLogFileEnabled ? 1 : 0 );
		oSettings.WriteCustomInt( "Debug", "PlayerDeath", _bPlayerDeath ? 1 : 0 );
		oSettings.WriteCustomInt( "Debug", "TempProbes", FWin_bTEMPDebugProbes ? 1 : 0 );
		oSettings.WriteCustomInt( "Debug", "WireLightForce", FWin_bTEMPDebugLightForce ? 1 : 0 );
		oSettings.WriteCustomInt( "Debug", "WireCullNone", FWin_bTEMPDebugCullNone ? 1 : 0 );
		oSettings.WriteCustomInt( "Debug", "ViewBounds", _bViewBounds ? 1 : 0 );
		oSettings.WriteCustomInt( "Debug", "DebugAI", _bDebugAI ? 1 : 0 );
		oSettings.WriteCustomInt( "Debug", "BrokenScatterBlaster", _bBrokenScatterBlaster ? 1 : 0 );
	}
	oSettings.WriteCustomFloat( "Audio", "Volume2D", FAudio_f2DVolumeScale );
	oSettings.WriteCustomFloat( "Audio", "MinDistanceFraction", FAudio_fMinDistanceFraction );
	oSettings.WriteCustomString( "Input", "Backend", _InputBackendName( _eInputBackend ) );
	oSettings.WriteCustomFloat( "Mouse", "Sensitivity", Gamepad_fMouseSensitivity );
	for( int i = 0; i < _MAX_KEY_ACTIONS; ++i ) {
		oSettings.WriteCustomString( "KEYMAP", _aKeyActions[i].pszName, _aszKeyMap[i] );
	}
}

// The launch dialog is built from Win32 controls. The non-Windows builds have
// no dialog and start the game at once, so they leave out everything from here
// to the end of _ShowStartupDialog.
// The instance handle of the launch dialog. The non-Windows builds have no
// dialog, but WinMain and the window creation still pass it.
static HINSTANCE _hInstance = NULL;

// The launcher dialog runs on every platform with a screen; the mac port
// skips it because its check driver boots straight in.
#if !defined(__APPLE__)

// ---------------------------------------------------------------------------
// Video modes
// ---------------------------------------------------------------------------

// A modest list of modes the engine is known to handle. The retail build
// enumerated the hardware through CVidMode; that is a CDialog and so not
// available here, so offer a fixed list instead. The engine can also run
// windowed, which is what happens when no explicit mode is chosen.
struct _ModeEntry_t {
	u32 nWidth;
	u32 nHeight;
};

static const _ModeEntry_t _aModes[] = {
	// 4:3 / 5:4
	{ 640, 480 }, { 800, 600 }, { 1024, 768 },
	{ 1280, 960 }, { 1280, 1024 }, { 1600, 1200 },
	// 16:9 -- these were missing, so 1280x720 and every other widescreen
	// desktop mode could not be selected at all.
	{ 960, 540 }, { 1280, 720 }, { 1366, 768 },
	{ 1600, 900 }, { 1920, 1080 }
};
static const u32 _cModes = sizeof(_aModes) / sizeof(_aModes[0]);

// The resolution list of the launch dialog: the modes above, the desktop size and the size in ma_win.ini. The ini
// size is in the list so that the dialog keeps a size the list above does not have.
static _ModeEntry_t _aDialogModes[_cModes + 2];
static u32 _cDialogModes;
static _ModeEntry_t _DialogDesktop;

// The desktop size of each display. The index is the D3D adapter number, the value of Display in ma_win.ini.
static _ModeEntry_t _aDisplays[16];
static u32 _cDisplays;

#if defined(MA_LINUX)
// SDL answers the display question before any D3D device exists. The mode
// list stays the fixed table above; only the desktop sizes fill in.
static void _FindDisplays( void )
{
	SDL_DisplayID *apDisplay;
	int nDisplayCount = 0;

	_cDisplays = 0;
	apDisplay = SDL_GetDisplays( &nDisplayCount );
	if( apDisplay && nDisplayCount > 0 ) {
		u32 nMax = (u32)( sizeof(_aDisplays) / sizeof(_aDisplays[0]) );
		if( (u32)nDisplayCount > nMax ) nDisplayCount = (int)nMax;
		for( int d = 0; d < nDisplayCount; d++ ) {
			const SDL_DisplayMode *pMode = SDL_GetDesktopDisplayMode( apDisplay[d] );
			memset( &_aDisplays[_cDisplays], 0, sizeof(_aDisplays[_cDisplays]) );
			if( pMode ) {
				_aDisplays[_cDisplays].nWidth = (u32)pMode->w;
				_aDisplays[_cDisplays].nHeight = (u32)pMode->h;
			}
			_cDisplays++;
		}
		SDL_free( apDisplay );
	}
	if( _cDisplays == 0 ) {
		// No list from SDL: one display, sized 0 until the engine corrects it.
		_cDisplays = 1;
		memset( &_aDisplays[0], 0, sizeof(_aDisplays[0]) );
	}
}
#else
static void _FindDisplays( void )
{
	IDirect3D8 *pD3D = Direct3DCreate8( D3D_SDK_VERSION );
	if( !pD3D ) {
		return;
	}
	_cDisplays = FMATH_MIN( pD3D->GetAdapterCount(), sizeof(_aDisplays) / sizeof(_aDisplays[0]) );
	for( u32 i = 0; i < _cDisplays; i++ ) {
		D3DDISPLAYMODE Mode;
		if( SUCCEEDED( pD3D->GetAdapterDisplayMode( i, &Mode ) ) ) {
			_aDisplays[i].nWidth = Mode.Width;
			_aDisplays[i].nHeight = Mode.Height;
		}
	}
	pD3D->Release();
}
#endif	// MA_LINUX

// Returns the index of the mode in the dialog list, or -1.
static s32 _FindMode( u32 nWidth, u32 nHeight )
{
	for( u32 i = 0; i < _cDialogModes; i++ ) {
		if( _aDialogModes[i].nWidth == nWidth && _aDialogModes[i].nHeight == nHeight ) {
			return (s32)i;
		}
	}
	return -1;
}

static void _AddDialogMode( u32 nWidth, u32 nHeight )
{
	if( nWidth == 0 || nHeight == 0 || _FindMode( nWidth, nHeight ) >= 0 || _cDialogModes >= _cModes + 2 ) {
		return;
	}
	_aDialogModes[_cDialogModes].nWidth = nWidth;
	_aDialogModes[_cDialogModes].nHeight = nHeight;
	_cDialogModes++;
}

// ---------------------------------------------------------------------------
// Dialog
// ---------------------------------------------------------------------------

// The launch dialog is one window with a strip of tab buttons across the top.
// Each page is a group of ordinary child controls; selecting a tab shows one
// page's controls and hides the others. That works with the same Win32 control
// classes on Windows and on the SDL3 launcher shim, which only has STATIC,
// BUTTON, EDIT and COMBOBOX.
#define _TAB_COUNT		6
enum {
	_TAB_VIDEO = 0,
	_TAB_FILES,
	_TAB_GAMEPLAY,
	_TAB_AUDIO,
	_TAB_INPUT,
	_TAB_DEBUG
};
static const char *_apszTabLabels[_TAB_COUNT] = {
	"Video", "Files", "Gameplay", "Audio", "Input", "Debug"
};
static HWND _ahTabButton[_TAB_COUNT];
#define _MAX_PAGE_CONTROLS 64
static HWND _aahPageCtl[_TAB_COUNT][_MAX_PAGE_CONTROLS];
static int _anPageCtlCount[_TAB_COUNT];
static int _nActiveTab = _TAB_VIDEO;
static int _nPageBeingBuilt = -1;	// controls created now belong to this page, -1 = fixed

static HWND _TrackPageControl( HWND hwnd )
{
	if( hwnd && _nPageBeingBuilt >= 0 && _nPageBeingBuilt < _TAB_COUNT ) {
		int n = _anPageCtlCount[_nPageBeingBuilt];
		if( n < _MAX_PAGE_CONTROLS ) {
			_aahPageCtl[_nPageBeingBuilt][n] = hwnd;
			_anPageCtlCount[_nPageBeingBuilt] = n + 1;
		}
	}
	return hwnd;
}

static HWND _AddLabel( HWND hwndParent, int nX, int nY, int nW, int nH, const char *pszText )
{
	HWND hwnd = CreateWindowEx( 0, "STATIC", pszText,
		WS_CHILD | WS_VISIBLE | SS_LEFT,
		nX, nY, nW, nH, hwndParent, NULL, _hInstance, NULL );
	if( hwnd ) {
		SetWindowPos( hwnd, HWND_TOP, nX, nY, nW, nH, SWP_NOZORDER | SWP_NOACTIVATE );
	}
	return _TrackPageControl( hwnd );
}

static void _GetCtrlText( HWND hwndDlg, int nID, char *pszDest, int nDestLen )
{
	HWND hwnd = GetDlgItem( hwndDlg, nID );
	if( hwnd ) {
		GetWindowText( hwnd, pszDest, nDestLen );
	}
}

static void _OnBrowseMasterFile( HWND hwndDlg )
{
	char szFile[512] = "";

	OPENFILENAME ofn;
	memset( &ofn, 0, sizeof(ofn) );
	ofn.lStructSize		= sizeof(ofn);
	ofn.hwndOwner		= hwndDlg;
	ofn.lpstrFilter		= "Master Files (*.mst)\0*.mst\0All Files (*.*)\0*.*\0\0";
	ofn.lpstrFile		= szFile;
	ofn.nMaxFile		= sizeof(szFile);
	ofn.lpstrTitle		= "Select the Metal Arms master file";
	ofn.Flags			= OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;

	if( GetOpenFileName( &ofn ) ) {
		SetDlgItemText( hwndDlg, _ID_MASTEREDIT, szFile );
	}
}

static BOOL _BrowseFolder( HWND hwndDlg, const char *pszTitle, char *pszOut, int nOutLen )
{
	if( !pszOut || nOutLen <= 0 ) return FALSE;
	pszOut[0] = '\0';

#if defined(MA_LINUX)
	if( !ma_dlg_GetOpenFolderNameA( pszOut, nOutLen, pszTitle ) ) {
		return FALSE;
	}
#else
	char szDir[512] = "";
	BROWSEINFOA bi;
	memset( &bi, 0, sizeof(bi) );
	bi.hwndOwner	= hwndDlg;
	bi.pszDisplayName= szDir;
	bi.lpszTitle	= pszTitle;
	bi.ulFlags		= BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

	LPITEMIDLIST pidl = SHBrowseForFolderA( &bi );
	if( pidl ) {
		SHGetPathFromIDListA( pidl, szDir );
		CoTaskMemFree( pidl );
	}
	strncpy( pszOut, szDir, (size_t)nOutLen - 1 );
	pszOut[nOutLen - 1] = '\0';
#endif
	return pszOut[0] != '\0';
}

static void _OnBrowseScreenshotDir( HWND hwndDlg )
{
	char szDir[512];
	if( _BrowseFolder( hwndDlg, "Select the screenshot directory", szDir, sizeof(szDir) ) ) {
		SetDlgItemText( hwndDlg, _ID_SSHOTEDIT, szDir );
	}
}

static void _OnBrowseModRoot( HWND hwndDlg )
{
	char szDir[512];
	if( _BrowseFolder( hwndDlg, "Select the mods folder", szDir, sizeof(szDir) ) ) {
		SetDlgItemText( hwndDlg, _ID_MODROOTEDIT, szDir );
	}
}

static BOOL _IsChecked( HWND hwndDlg, int nID )
{
	HWND hwnd = GetDlgItem( hwndDlg, nID );
	return hwnd && SendMessage( hwnd, BM_GETCHECK, 0, 0 ) == BST_CHECKED;
}

static f32 _GetCtrlFloat( HWND hwndDlg, int nID, f32 fDefault )
{
	char szTmp[64] = "";
	_GetCtrlText( hwndDlg, nID, szTmp, sizeof(szTmp) );
	if( !szTmp[0] ) {
		return fDefault;
	}
	return (f32)atof( szTmp );
}

// Pull the current control state back into the globals.
static void _ReadControls( HWND hwndDlg )
{
	char szTmp[64] = "";

	_bDevMode = _IsChecked( hwndDlg, _ID_DEVMODE );

	_GetCtrlText( hwndDlg, _ID_MASTEREDIT, _szMasterFile, sizeof(_szMasterFile) );
	_GetCtrlText( hwndDlg, _ID_LEVELEDIT, _szLevelFile, sizeof(_szLevelFile) );
	_GetCtrlText( hwndDlg, _ID_SSHOTEDIT, _szScreenshotDir, sizeof(_szScreenshotDir) );
	_GetCtrlText( hwndDlg, _ID_MODROOTEDIT, _szModRoot, sizeof(_szModRoot) );
	_NormalizeModRoot();

	// The main display stands in for a display that is not connected, and the
	// ini then keeps the number of that display.
	const LRESULT nDisplay = SendDlgItemMessage( hwndDlg, _ID_DISPLAY, CB_GETCURSEL, 0, 0 );
	if( nDisplay != CB_ERR && ( nDisplay != 0 || _nDisplay < _cDisplays ) ) {
		_nDisplay = (u32)nDisplay;
	}

	// The resolution and colour depth are combo boxes, so read the selection
	// rather than the text.
	HWND hwndWidth = GetDlgItem( hwndDlg, _ID_WIDTH );
	if( hwndWidth ) {
		const LRESULT nSel = SendMessage( hwndWidth, CB_GETCURSEL, 0, 0 );
		if( nSel != CB_ERR && (u32)nSel < _cDialogModes ) {
			_nScreenWidth  = _aDialogModes[nSel].nWidth;
			_nScreenHeight = _aDialogModes[nSel].nHeight;
		}
	}

	HWND hwndBits = GetDlgItem( hwndDlg, _ID_COLORBITS );
	if( hwndBits ) {
		const LRESULT nSel = SendMessage( hwndBits, CB_GETCURSEL, 0, 0 );
		static const u32 aBits[] = { 32, 24, 16 };
		if( nSel != CB_ERR && nSel >= 0 && nSel < 3 ) {
			_nColorBits = aBits[nSel];
		}
	}

	HWND hwndMSAA = GetDlgItem( hwndDlg, _ID_MSAA );
	if( hwndMSAA ) {
		const LRESULT nSel = SendMessage( hwndMSAA, CB_GETCURSEL, 0, 0 );
		static const u32 aMSAA[] = { 0, 2, 4, 8, 16 };
		if( nSel != CB_ERR && nSel >= 0 && nSel < 5 ) {
			_nMSAA = aMSAA[nSel];
		}
	}

	{
		HWND hwnd = GetDlgItem( hwndDlg, _ID_MOVIESCALING );
		if( hwnd ) {
			const LRESULT nSel = SendMessage( hwnd, CB_GETCURSEL, 0, 0 );
			if( nSel >= 0 && nSel <= 2 ) {
				FMovie2_nScalingMode = (int)nSel;
			}
		}
	}

	_GetCtrlText( hwndDlg, _ID_FRAMECAP, szTmp, sizeof(szTmp) );
	if( szTmp[0] ) {
		_nFrameRateCap = atoi( szTmp );
		if( _nFrameRateCap < 0 ) _nFrameRateCap = 0;
		if( _nFrameRateCap > 1000 ) _nFrameRateCap = 1000;
	}

	_bFullscreen = _IsChecked( hwndDlg, _ID_FULLSCREEN );
	_bModsEnabled = _IsChecked( hwndDlg, _ID_MODS );
	_bLogFileEnabled = _IsChecked( hwndDlg, _ID_DEBUGLOG );

	{
		f32 f2D = _GetCtrlFloat( hwndDlg, _ID_AUDIO2D, FAudio_f2DVolumeScale );
		if( f2D < 0.0f ) f2D = 0.0f;
		if( f2D > 1.0f ) f2D = 1.0f;
		FAudio_f2DVolumeScale = f2D;

		f32 fMin = _GetCtrlFloat( hwndDlg, _ID_AUDIOMIN, FAudio_fMinDistanceFraction );
		if( fMin < 0.05f ) fMin = 0.05f;
		if( fMin > 1.0f ) fMin = 1.0f;
		FAudio_fMinDistanceFraction = fMin;
	}

	{
		HWND hwnd = GetDlgItem( hwndDlg, _ID_INPUTBACKEND );
		if( hwnd ) {
			static const FPadio_Backend_e aeBackends[] = {
				FPADIO_BACKEND_SDL, FPADIO_BACKEND_XINPUT,
				FPADIO_BACKEND_DIRECTINPUT, FPADIO_BACKEND_AUTO
			};
			const LRESULT nSel = SendMessage( hwnd, CB_GETCURSEL, 0, 0 );
			if( nSel >= 0 && nSel < (LRESULT)( sizeof(aeBackends) / sizeof(aeBackends[0]) ) ) {
				_eInputBackend = aeBackends[nSel];
				fpadio_SetBackend( _eInputBackend );
			}
		}
	}

	{
		f32 fSens = _GetCtrlFloat( hwndDlg, _ID_MOUSESENS, Gamepad_fMouseSensitivity );
		if( fSens < 0.1f ) fSens = 0.1f;
		if( fSens > 10.0f ) fSens = 10.0f;
		Gamepad_fMouseSensitivity = fSens;
	}

	_bPlayerDeath = _IsChecked( hwndDlg, _ID_PLAYERDEATH );
	_bViewBounds = _IsChecked( hwndDlg, _ID_VIEWBOUNDS );
	_bDebugAI = _IsChecked( hwndDlg, _ID_DEBUGAI );
	FWin_bTEMPDebugProbes = _IsChecked( hwndDlg, _ID_TEMPPROBES ) ? TRUE : FALSE;
	FWin_bTEMPDebugLightForce = _IsChecked( hwndDlg, _ID_WIRELIGHT ) ? TRUE : FALSE;
	FWin_bTEMPDebugCullNone = _IsChecked( hwndDlg, _ID_WIRECULL ) ? TRUE : FALSE;
	_bBrokenScatterBlaster = _IsChecked( hwndDlg, _ID_BROKENSCATTER ) ? TRUE : FALSE;

	for( int i = 0; i < _MAX_KEY_ACTIONS; ++i ) {
		_GetCtrlText( hwndDlg, _ID_KEYMAP_FIRST + i, _aszKeyMap[i], sizeof(_aszKeyMap[i]) );
	}
	_ApplyKeyMap();
}

// Debug rows are live only while the Developer mode checkbox is ticked. The
// tab stays visible so the controls can be discovered, but their values are
// ignored in retail mode and _SaveConfig does not write them.
static void _UpdateDevControls( HWND hwndDlg )
{
	static const int anDevCtlIDs[] = {
		_ID_LEVELEDIT, _ID_DEBUGLOG, _ID_PLAYERDEATH, _ID_TEMPPROBES, _ID_WIRELIGHT, _ID_WIRECULL,
		_ID_VIEWBOUNDS, _ID_DEBUGAI, _ID_BROKENSCATTER
	};
	const BOOL bDev = _IsChecked( hwndDlg, _ID_DEVMODE );
	for( unsigned i = 0; i < sizeof(anDevCtlIDs) / sizeof(anDevCtlIDs[0]); ++i ) {
		HWND hwnd = GetDlgItem( hwndDlg, anDevCtlIDs[i] );
		if( hwnd ) {
			EnableWindow( hwnd, bDev );
		}
	}
}

static void _SelectTab( HWND hwndDlg, int nTab )
{
	if( nTab < 0 || nTab >= _TAB_COUNT ) {
		return;
	}
#if defined(MA_LINUX)
	// One redraw for the whole page switch. Without this every ShowWindow on
	// the SDL launcher presents a frame, which is ~100 presents per tab click.
	ma_dlg_BeginUpdate();
#endif
	_nActiveTab = nTab;
	for( int i = 0; i < _TAB_COUNT; ++i ) {
		if( _ahTabButton[i] ) {
			char szText[64];
			if( i == nTab ) {
				snprintf( szText, sizeof(szText), "[%s]", _apszTabLabels[i] );
			} else {
				snprintf( szText, sizeof(szText), "%s", _apszTabLabels[i] );
			}
			SetWindowTextA( _ahTabButton[i], szText );
		}
	}
	for( int p = 0; p < _TAB_COUNT; ++p ) {
		for( int c = 0; c < _anPageCtlCount[p]; ++c ) {
			ShowWindow( _aahPageCtl[p][c], p == nTab ? SW_SHOW : SW_HIDE );
		}
	}
	_UpdateDevControls( hwndDlg );
#if defined(MA_LINUX)
	ma_dlg_EndUpdate();
#else
	UpdateWindow( hwndDlg );
#endif
}

static BOOL _OnStart( HWND hwndDlg, BOOL bStartDev )
{
	_ReadControls( hwndDlg );

	if( _szMasterFile[0] == '\0' ) {
		_SetStatus( "Select the master file (.mst) before starting." );
		MessageBox( hwndDlg, "Select the Metal Arms master file (.mst) first.",
			"Metal Arms", MB_OK | MB_ICONWARNING );
		return FALSE;
	}

	// The master file holds the asset container; fang_Startup() reads it.
	if( GetFileAttributesA( _szMasterFile ) == INVALID_FILE_ATTRIBUTES ) {
		char szMsg[640];
		snprintf( szMsg, sizeof(szMsg), "Cannot open master file:\n%s", _szMasterFile );
		_SetStatus( szMsg );
		MessageBox( hwndDlg, szMsg, "Metal Arms", MB_OK | MB_ICONERROR );
		return FALSE;
	}

	//R140: only flip to dev after the master-file validation, so a failed
	//Start Dev leaves the dialog in its original state. Start Dev always
	//starts development mode with the debug log on; plain Start in
	//developer mode respects the Debug log checkbox, and plain Start in
	//retail mode forces the log off no matter what the disabled box shows.
	if( bStartDev ) {
		_bDevMode = TRUE;
		_bLogFileEnabled = TRUE;
	} else if( !_bDevMode ) {
		_bLogFileEnabled = FALSE;
	}

	_SaveConfig();
	_bStartRequested = TRUE;
	PostMessage( hwndDlg, WM_CLOSE, 0, 0 );
	return TRUE;
}

static BOOL _bExtracting = FALSE;

static void _XisoProgress( void *pUser, const char *pszName, unsigned uFiles, unsigned long long uBytes )
{
	HWND hwndDlg = (HWND)pUser;
	static DWORD s_dwLast = 0;
	DWORD dwNow = GetTickCount();
	if( dwNow - s_dwLast < 50 ) return;
	s_dwLast = dwNow;

	char sz[640];
	snprintf( sz, sizeof(sz), "Extracting: %s  (%u files, %.1f MB)",
		pszName, uFiles, (double)uBytes / (1024.0 * 1024.0) );
	_SetStatus( sz );
	UpdateWindow( _hwndStatus );

	// Keep the dialog painting during a multi-GB extraction. Start/Cancel are
	// disabled, so the only messages that matter are paint/timer.
	MSG msg;
	while( PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE ) ) {
		if( msg.message == WM_QUIT ) break;
		TranslateMessage( &msg );
		DispatchMessageA( &msg );
	}
}

static const char *_XbeRegionLabel( u32 nRegion )
{
	if( ( nRegion & 0x1 ) && ( nRegion & 0x2 ) ) return "USA/Japan";
	if( nRegion & 0x1 ) return "USA";
	if( nRegion & 0x2 ) return "Japan";
	if( nRegion & 0x4 ) return "Europe/PAL";
	if( nRegion & 0x80000000u ) return "region-free";
	return "unknown";
}

static void _OnExtractIso( HWND hwndDlg )
{
	char szFile[1024] = "";
	OPENFILENAMEA ofn;
	memset( &ofn, 0, sizeof(ofn) );
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner   = hwndDlg;
	ofn.lpstrFilter = "Xbox disc images (*.iso;*.xiso)\0*.iso;*.xiso\0All files (*.*)\0*.*\0\0";
	ofn.lpstrFile   = szFile;
	ofn.nMaxFile    = sizeof(szFile);
	ofn.lpstrTitle  = "Select the Xbox disc image to extract";
	ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
	if( !GetOpenFileNameA( &ofn ) ) return;

	//R148: probe the disc's root default.xbe before copying anything. The
	// certificate is in the plaintext XBE header, so this is a few KB of reads
	// even for a full-disc image. It catches a wrong-region disc before a
	// multi-GB extraction, not after it.
	unsigned uTitleId = 0, uRegion = 0;
	char szProbeErr[640] = "";
	XisoProbeResult_e eProbe = Xiso_ProbeXbe( szFile, &uTitleId, &uRegion,
		szProbeErr, sizeof(szProbeErr) );
	if( eProbe == XISO_PROBE_BAD_IMAGE ) {
		MessageBoxA( hwndDlg, szProbeErr[0] ? szProbeErr : "This is not an Xbox disc image.",
			"Metal Arms", MB_OK | MB_ICONERROR );
		return;
	}

	char szDest[1024];
	snprintf( szDest, sizeof(szDest), "%sassets", _szExeDir );
	char szMst[1024];
	snprintf( szMst, sizeof(szMst), "%s\\mettlearms_xb.mst", szDest );

	if( _FileExistsA( szMst ) ) {
		if( MessageBoxA( hwndDlg,
			"assets\\ already contains game data.\n\nExtract anyway and replace files with the same names?",
			"Metal Arms", MB_YESNO | MB_ICONQUESTION ) != IDYES ) {
			return;
		}
	}
	if( eProbe == XISO_PROBE_OK && ( uRegion & 0x1 ) ) {
		if( MessageBoxA( hwndDlg,
			"Extract the disc image into the assets folder next to the exe?\n\n"
			"This can take a minute for a full-disc image.",
			"Metal Arms", MB_OKCANCEL | MB_ICONINFORMATION ) != IDOK ) {
			return;
		}
	} else {
		char szWarn[1024];
		if( eProbe == XISO_PROBE_OK ) {
			snprintf( szWarn, sizeof(szWarn),
				"This disc is not the USA Xbox release this port was tested with.\n\n"
				"Detected: title ID %08X, region %08X (%s).\n\n"
				"PAL/European game data is not supported yet; it may extract but fail during startup. "
				"If it does, include the full console output or ma_win_log.txt from a dev run.\n\n"
				"Extract anyway?",
				uTitleId, uRegion, _XbeRegionLabel( uRegion ) );
		} else {
			snprintf( szWarn, sizeof(szWarn),
				"No usable default.xbe was found in this image.\n\n"
				"This is not the tested USA Xbox release. It may be a trimmed or asset-only image, "
				"or data from another region. PAL/European game data is not supported yet and may fail during startup.\n\n"
				"Extract anyway?" );
		}
		if( MessageBoxA( hwndDlg, szWarn, "Metal Arms - untested disc",
			MB_YESNO | MB_ICONWARNING ) != IDYES ) {
			return;
		}
	}

	_bExtracting = TRUE;
	EnableWindow( GetDlgItem( hwndDlg, _ID_START ), FALSE );
	EnableWindow( GetDlgItem( hwndDlg, _ID_START_DEV ), FALSE );
	EnableWindow( GetDlgItem( hwndDlg, _ID_CANCEL ), FALSE );
	EnableWindow( GetDlgItem( hwndDlg, _ID_EXTRACT_ISO ), FALSE );
	_SetStatus( "Locating the Xbox partition and extracting..." );
	UpdateWindow( hwndDlg );

	char szErr[640] = "";
	unsigned uFiles = 0;
	unsigned long long uBytes = 0;
	BOOL bOk = Xiso_Extract( szFile, szDest, _XisoProgress, hwndDlg,
		szErr, sizeof(szErr), &uFiles, &uBytes );

	EnableWindow( GetDlgItem( hwndDlg, _ID_START ), TRUE );
	EnableWindow( GetDlgItem( hwndDlg, _ID_START_DEV ), TRUE );
	EnableWindow( GetDlgItem( hwndDlg, _ID_CANCEL ), TRUE );
	EnableWindow( GetDlgItem( hwndDlg, _ID_EXTRACT_ISO ), TRUE );
	_bExtracting = FALSE;

	if( !bOk ) {
		_SetStatus( "Extraction failed." );
		MessageBoxA( hwndDlg, szErr[0] ? szErr : "Extraction failed.", "Metal Arms", MB_OK | MB_ICONERROR );
		return;
	}

	if( !_FileExistsA( szMst ) ) {
		char sz[640];
		snprintf( sz, sizeof(sz), "Extracted %u files (%.1f MB), but assets\\mettlearms_xb.mst was not found.\n\n"
			"The image may not be a Metal Arms Xbox disc.", uFiles, (double)uBytes / (1024.0 * 1024.0) );
		_SetStatus( "Extracted, but mettlearms_xb.mst was not found." );
		MessageBoxA( hwndDlg, sz, "Metal Arms", MB_OK | MB_ICONWARNING );
		return;
	}

	strncpy( _szMasterFile, szMst, sizeof(_szMasterFile) - 1 );
	_szMasterFile[sizeof(_szMasterFile) - 1] = '\0';
	SetDlgItemTextA( hwndDlg, _ID_MASTEREDIT, _szMasterFile );
	_SaveConfig();

	char sz[640];
	snprintf( sz, sizeof(sz), "Extracted %u files (%.1f MB).\nMaster file set; press Start.",
		uFiles, (double)uBytes / (1024.0 * 1024.0) );
	_SetStatus( sz );
	MessageBoxA( hwndDlg, sz, "Metal Arms", MB_OK | MB_ICONINFORMATION );
}

// Fills the resolution list for a display and selects a size in it.
static void _FillModeList( HWND hwndModes, _ModeEntry_t Desktop, _ModeEntry_t Select )
{
	_DialogDesktop = Desktop;
	_cDialogModes = 0;
	for( u32 i = 0; i < _cModes; i++ ) {
		_AddDialogMode( _aModes[i].nWidth, _aModes[i].nHeight );
	}
	_AddDialogMode( Desktop.nWidth, Desktop.nHeight );
	_AddDialogMode( _nScreenWidth, _nScreenHeight );

	SendMessage( hwndModes, CB_RESETCONTENT, 0, 0 );
	for( u32 i = 0; i < _cDialogModes; i++ ) {
		char szText[48];
		const BOOL bDesktop = ( _aDialogModes[i].nWidth == Desktop.nWidth && _aDialogModes[i].nHeight == Desktop.nHeight );
		snprintf( szText, sizeof(szText), "%u x %u%s", _aDialogModes[i].nWidth, _aDialogModes[i].nHeight,
			bDesktop ? " (desktop)" : "" );
		SendMessage( hwndModes, CB_ADDSTRING, 0, (LPARAM)szText );
	}
	const s32 nMode = _FindMode( Select.nWidth, Select.nHeight );
	SendMessage( hwndModes, CB_SETCURSEL, ( nMode >= 0 ? nMode : 0 ), 0 );
}

static void _OnDisplayChange( HWND hwndDlg )
{
	HWND hwndModes = GetDlgItem( hwndDlg, _ID_WIDTH );
	const LRESULT nDisplay = SendDlgItemMessage( hwndDlg, _ID_DISPLAY, CB_GETCURSEL, 0, 0 );
	const LRESULT nMode = SendMessage( hwndModes, CB_GETCURSEL, 0, 0 );
	if( nDisplay == CB_ERR || nMode == CB_ERR ) {
		return;
	}

	// The desktop size stays the desktop size, on the new display.
	_ModeEntry_t Select = _aDialogModes[nMode];
	if( Select.nWidth == _DialogDesktop.nWidth && Select.nHeight == _DialogDesktop.nHeight ) {
		Select = _aDisplays[nDisplay];
	}
	_FillModeList( hwndModes, _aDisplays[nDisplay], Select );
}

static LRESULT CALLBACK _DlgProc( HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam )
{
	switch( uMsg ) {
	case WM_COMMAND:
		switch( LOWORD( wParam ) ) {
		case _ID_BROWSE:		_OnBrowseMasterFile( hwndDlg ); return 0;
		case _ID_BROWSE_SSHOT:	_OnBrowseScreenshotDir( hwndDlg ); return 0;
		case _ID_BROWSE_MODROOT: _OnBrowseModRoot( hwndDlg ); return 0;
		case _ID_EXTRACT_ISO:	_OnExtractIso( hwndDlg ); return 0;
		case _ID_DISPLAY:		if( HIWORD( wParam ) == CBN_SELCHANGE ) { _OnDisplayChange( hwndDlg ); } return 0;
		case _ID_DEVMODE:		if( HIWORD( wParam ) == BN_CLICKED ) { _UpdateDevControls( hwndDlg ); } return 0;
		case _ID_TAB_FIRST + _TAB_VIDEO:	_SelectTab( hwndDlg, _TAB_VIDEO ); return 0;
		case _ID_TAB_FIRST + _TAB_FILES:	_SelectTab( hwndDlg, _TAB_FILES ); return 0;
		case _ID_TAB_FIRST + _TAB_GAMEPLAY:	_SelectTab( hwndDlg, _TAB_GAMEPLAY ); return 0;
		case _ID_TAB_FIRST + _TAB_AUDIO:	_SelectTab( hwndDlg, _TAB_AUDIO ); return 0;
		case _ID_TAB_FIRST + _TAB_INPUT:	_SelectTab( hwndDlg, _TAB_INPUT ); return 0;
		case _ID_TAB_FIRST + _TAB_DEBUG:	_SelectTab( hwndDlg, _TAB_DEBUG ); return 0;
		case _ID_START:		if( _OnStart( hwndDlg, FALSE ) ) { DestroyWindow( hwndDlg ); } return 0;
		case _ID_START_DEV:	if( _OnStart( hwndDlg, TRUE ) ) { DestroyWindow( hwndDlg ); } return 0;
		case _ID_CANCEL:		DestroyWindow( hwndDlg ); return 0;
		case IDCANCEL:			DestroyWindow( hwndDlg ); return 0;
		case IDOK:				if( _OnStart( hwndDlg, FALSE ) ) { DestroyWindow( hwndDlg ); } return 0;
		}
		return 0;

	case WM_CLOSE:
		if( _bExtracting ) return 0;
		DestroyWindow( hwndDlg );
		return 0;

	case WM_DESTROY:
		PostQuitMessage( 0 );
		return 0;
	}
	return DefWindowProcA( hwndDlg, uMsg, wParam, lParam );
}

static HWND _AddCombo( HWND hwndDlg, int nID, int nX, int nY, int nW )
{
	// The height here is the height of the dropped list; the control's own
	// height is set below. Leaving it at 200 pushed every following control
	// 176px too far down, which put the Start and Cancel buttons outside a
	// window that was not tall enough to contain them.
	HWND hwnd = CreateWindowEx( 0, "COMBOBOX", "",
		WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
		nX, nY, nW, 200, hwndDlg, (HMENU)(INT_PTR)nID, _hInstance, NULL );
	if( hwnd ) {
		SetWindowPos( hwnd, HWND_TOP, nX, nY, nW, 24, SWP_NOZORDER | SWP_NOACTIVATE );
	}
	return _TrackPageControl( hwnd );
}

static HWND _AddButton( HWND hwndDlg, int nID, const char *pszText, int nX, int nY, int nW, int nH )
{
	HWND hwnd = CreateWindowEx( 0, "BUTTON", pszText,
		WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
		nX, nY, nW, nH, hwndDlg, (HMENU)(INT_PTR)nID, _hInstance, NULL );
	if( hwnd ) {
		SetWindowPos( hwnd, HWND_TOP, nX, nY, nW, nH, SWP_NOZORDER | SWP_NOACTIVATE );
	}
	return _TrackPageControl( hwnd );
}

static HWND _AddEdit( HWND hwndDlg, int nID, const char *pszText, int nX, int nY, int nW )
{
	HWND hwnd = CreateWindowEx( 0, "EDIT", pszText,
		WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
		nX, nY, nW, 24, hwndDlg, (HMENU)(INT_PTR)nID, _hInstance, NULL );
	if( hwnd ) {
		SetWindowPos( hwnd, HWND_TOP, nX, nY, nW, 24, SWP_NOZORDER | SWP_NOACTIVATE );
		SendMessage( hwnd, EM_SETSEL, 0, -1 );
	}
	return _TrackPageControl( hwnd );
}

static HWND _AddCheckbox( HWND hwndDlg, int nID, const char *pszText, int nX, int nY, int nW, BOOL bChecked )
{
	HWND hwnd = CreateWindowEx( 0, "BUTTON", pszText,
		WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
		nX, nY, nW, 20, hwndDlg, (HMENU)(INT_PTR)nID, _hInstance, NULL );
	if( hwnd ) {
		SendMessage( hwnd, BM_SETCHECK, bChecked ? BST_CHECKED : BST_UNCHECKED, 0 );
	}
	return _TrackPageControl( hwnd );
}

static void _CreateDialogControls( HWND hwndDlg )
{
	const int nLabelX = 16, nLabelW = 104, nCtrlX = 124;
	const int nWideW = 380, nBrowseX = 510, nBrowseW = 90;
	const u32 nDisplay = ( _nDisplay < _cDisplays ) ? _nDisplay : 0;

#if defined(MA_LINUX)
	// Building ~100 controls would otherwise render the dialog after every
	// checkbox, combo item and SetWindowPos. EndUpdate paints the finished
	// page once.
	ma_dlg_BeginUpdate();
#endif

	// Tab strip. Fixed controls are created with _nPageBeingBuilt at -1 so
	// _SelectTab leaves them visible on every page.
	_nPageBeingBuilt = -1;
	for( int i = 0; i < _TAB_COUNT; ++i ) {
		_ahTabButton[i] = _AddButton( hwndDlg, _ID_TAB_FIRST + i, _apszTabLabels[i],
			12 + i * 104, 12, 100, 28 );
	}

	// --- Video -----------------------------------------------------------
	_nPageBeingBuilt = _TAB_VIDEO;
	_AddLabel( hwndDlg, nLabelX, 58, nLabelW, 20, "Display:" );
	{
		HWND hwnd = _AddCombo( hwndDlg, _ID_DISPLAY, nCtrlX, 54, 220 );
		for( u32 i = 0; i < _cDisplays; i++ ) {
			char szText[48];
			snprintf( szText, sizeof(szText), "%u: %u x %u%s", i, _aDisplays[i].nWidth, _aDisplays[i].nHeight,
				( i == 0 ) ? " (main)" : "" );
			SendMessage( hwnd, CB_ADDSTRING, 0, (LPARAM)szText );
		}
		SendMessage( hwnd, CB_SETCURSEL, nDisplay, 0 );
	}
	_AddCheckbox( hwndDlg, _ID_FULLSCREEN, "Fullscreen", 354, 56, 140, _bFullscreen );

	_AddLabel( hwndDlg, nLabelX, 94, nLabelW, 20, "Resolution:" );
	{
		const _ModeEntry_t Saved = { _nScreenWidth, _nScreenHeight };
		_FillModeList( _AddCombo( hwndDlg, _ID_WIDTH, nCtrlX, 90, 180 ), _aDisplays[nDisplay], Saved );
	}
	_AddLabel( hwndDlg, 314, 94, 50, 20, "MSAA:" );
	{
		HWND hwnd = _AddCombo( hwndDlg, _ID_MSAA, 364, 90, 80 );
		static const u32 aMSAA[] = { 0, 2, 4, 8, 16 };
		static const char *aszMSAA[] = { "Off", "2x", "4x", "8x", "16x" };
		int nSel = 0;
		for( int i = 0; i < 5; ++i ) {
			SendMessage( hwnd, CB_ADDSTRING, 0, (LPARAM)aszMSAA[i] );
			if( aMSAA[i] == _nMSAA ) {
				nSel = i;
			}
		}
		SendMessage( hwnd, CB_SETCURSEL, nSel, 0 );
	}

	_AddLabel( hwndDlg, nLabelX, 130, nLabelW, 20, "Colour depth:" );
	{
		HWND hwnd = _AddCombo( hwndDlg, _ID_COLORBITS, nCtrlX, 126, 100 );
		static const u32 aBits[] = { 32, 24, 16 };
		for( int i = 0; i < 3; ++i ) {
			char szText[16];
			snprintf( szText, sizeof(szText), "%u-bit", aBits[i] );
			SendMessage( hwnd, CB_ADDSTRING, 0, (LPARAM)szText );
			if( aBits[i] == _nColorBits ) {
				SendMessage( hwnd, CB_SETCURSEL, i, 0 );
			}
		}
	}
	_AddLabel( hwndDlg, 240, 130, 80, 20, "Frame cap:" );
	{
		char szText[24];
		snprintf( szText, sizeof(szText), "%d", (int)_nFrameRateCap );
		_AddEdit( hwndDlg, _ID_FRAMECAP, szText, 324, 126, 70 );
	}
	_AddLabel( hwndDlg, 404, 130, 180, 20, "fps (0 = no limit)" );

	_AddLabel( hwndDlg, nLabelX, 166, nLabelW, 20, "Movie scaling:" );
	{
		HWND hwnd = _AddCombo( hwndDlg, _ID_MOVIESCALING, nCtrlX, 162, 160 );
		static const char *aszScale[] = { "Fit (letterbox)", "Fill (crop)", "Stretch" };
		int nSel = 0;
		for( int i = 0; i < 3; ++i ) {
			SendMessage( hwnd, CB_ADDSTRING, 0, (LPARAM)aszScale[i] );
			if( i == FMovie2_nScalingMode ) {
				nSel = i;
			}
		}
		SendMessage( hwnd, CB_SETCURSEL, nSel, 0 );
	}
	_AddLabel( hwndDlg, 20, 202, 620, 20, "Windowed mode uses the selected resolution; fullscreen uses the same mode." );

	// --- Files -----------------------------------------------------------
	_nPageBeingBuilt = _TAB_FILES;
	_AddLabel( hwndDlg, nLabelX, 58, nLabelW, 20, "Master file:" );
	_AddEdit( hwndDlg, _ID_MASTEREDIT, _szMasterFile, nCtrlX, 54, nWideW );
	_AddButton( hwndDlg, _ID_BROWSE, "Browse...", nBrowseX, 54, nBrowseW, 24 );

	_AddLabel( hwndDlg, nLabelX, 94, nLabelW, 20, "Screenshots:" );
	_AddEdit( hwndDlg, _ID_SSHOTEDIT, _szScreenshotDir, nCtrlX, 90, nWideW );
	_AddButton( hwndDlg, _ID_BROWSE_SSHOT, "Browse...", nBrowseX, 90, nBrowseW, 24 );

	_AddLabel( hwndDlg, nLabelX, 130, nLabelW, 20, "Mods folder:" );
	_AddEdit( hwndDlg, _ID_MODROOTEDIT, _szModRoot, nCtrlX, 126, nWideW );
	_AddButton( hwndDlg, _ID_BROWSE_MODROOT, "Browse...", nBrowseX, 126, nBrowseW, 24 );

	_AddCheckbox( hwndDlg, _ID_MODS, "Enable mod loading (scan mods/)", nCtrlX, 162, 300, _bModsEnabled );

	_AddButton( hwndDlg, _ID_EXTRACT_ISO, "Extract from ISO...", nCtrlX, 196, 160, 26 );
	_AddLabel( hwndDlg, 294, 200, 330, 20, "Extracts into assets/ next to the exe." );
	_AddLabel( hwndDlg, 20, 238, 620, 20, "Master file is usually assets/mettlearms_xb.mst." );

	// --- Gameplay --------------------------------------------------------
	_nPageBeingBuilt = _TAB_GAMEPLAY;
	_AddLabel( hwndDlg, nLabelX, 58, nLabelW, 20, "Level / file:" );
	_AddEdit( hwndDlg, _ID_LEVELEDIT, _szLevelFile, nCtrlX, 54, nWideW );
	_AddLabel( hwndDlg, 20, 94, 620, 20, "Level / file is used only in developer mode (Start Dev)." );

	// --- Audio -----------------------------------------------------------
	_nPageBeingBuilt = _TAB_AUDIO;
	_AddLabel( hwndDlg, nLabelX, 58, nLabelW, 20, "2D volume:" );
	{
		char szText[32];
		snprintf( szText, sizeof(szText), "%.3f", FAudio_f2DVolumeScale );
		_AddEdit( hwndDlg, _ID_AUDIO2D, szText, nCtrlX, 54, 100 );
	}
	_AddLabel( hwndDlg, 234, 58, 320, 20, "0.0 to 1.0; default 0.30" );
	_AddLabel( hwndDlg, nLabelX, 94, nLabelW, 20, "Min distance:" );
	{
		char szText[32];
		snprintf( szText, sizeof(szText), "%.3f", FAudio_fMinDistanceFraction );
		_AddEdit( hwndDlg, _ID_AUDIOMIN, szText, nCtrlX, 90, 100 );
	}
	_AddLabel( hwndDlg, 234, 94, 320, 20, "0.05 to 1.0; default 0.20" );
	_AddLabel( hwndDlg, 20, 130, 620, 20, "Xbox audio levels and talk ducking will be added here as opt-in checkboxes." );

	// --- Input -----------------------------------------------------------
	_nPageBeingBuilt = _TAB_INPUT;
	_AddLabel( hwndDlg, nLabelX, 58, nLabelW, 20, "Backend:" );
	{
		HWND hwnd = _AddCombo( hwndDlg, _ID_INPUTBACKEND, nCtrlX, 54, 180 );
		static const FPadio_Backend_e aeBackends[] = {
			FPADIO_BACKEND_SDL, FPADIO_BACKEND_XINPUT,
			FPADIO_BACKEND_DIRECTINPUT, FPADIO_BACKEND_AUTO
		};
		static const char *aszNames[] = { "SDL3", "XInput", "DirectInput", "Auto" };
		int nSel = 0;
		for( int i = 0; i < 4; ++i ) {
			SendMessage( hwnd, CB_ADDSTRING, 0, (LPARAM)aszNames[i] );
			if( aeBackends[i] == _eInputBackend ) {
				nSel = i;
			}
		}
		SendMessage( hwnd, CB_SETCURSEL, nSel, 0 );
	}
	_AddLabel( hwndDlg, 314, 58, 220, 20, "SDL3 is the default" );

	_AddLabel( hwndDlg, nLabelX, 94, nLabelW, 20, "Mouse sens.:" );
	{
		char szText[32];
		snprintf( szText, sizeof(szText), "%.3f", Gamepad_fMouseSensitivity );
		_AddEdit( hwndDlg, _ID_MOUSESENS, szText, nCtrlX, 90, 100 );
	}
	_AddLabel( hwndDlg, 234, 94, 320, 20, "0.1 to 10.0; default 1.0" );

	_AddLabel( hwndDlg, 20, 130, 620, 20, "Keyboard bindings (blank = default):" );
	for( int i = 0; i < _MAX_KEY_ACTIONS; ++i ) {
		const int nCol = i / 6;
		const int nRow = i % 6;
		const int nLX = nCol ? 330 : 20;
		const int nEX = nCol ? 434 : 124;
		const int nY = 158 + nRow * 28;
		_AddLabel( hwndDlg, nLX, nY + 4, 100, 20, _aKeyActions[i].pszLabel );
		_AddEdit( hwndDlg, _ID_KEYMAP_FIRST + i, _aszKeyMap[i], nEX, nY, 100 );
	}
	_AddLabel( hwndDlg, 20, 332, 620, 20, "Names: a letter or digit, Space, Return, LShift, 0xNN, F1..F12." );
	_AddLabel( hwndDlg, 20, 354, 620, 20, "Blank keeps the default binding; WASD / IJKL / arrows are fixed." );

	// --- Debug -----------------------------------------------------------
	_nPageBeingBuilt = _TAB_DEBUG;
	_AddCheckbox( hwndDlg, _ID_DEVMODE, "Developer mode (enable debug options)", 20, 54, 340, _bDevMode );
	_AddLabel( hwndDlg, 20, 82, 620, 20, "Debug options are saved only in developer mode and ignored in retail." );
	_AddCheckbox( hwndDlg, _ID_DEBUGLOG, "Debug log file (ma_win_log.txt)", 40, 108, 320, _bLogFileEnabled );
	_AddCheckbox( hwndDlg, _ID_TEMPPROBES, "Temp probes (wire/orb diagnostics)", 40, 134, 360, FWin_bTEMPDebugProbes ? TRUE : FALSE );
	_AddCheckbox( hwndDlg, _ID_WIRELIGHT, "Wire light force", 40, 160, 240, FWin_bTEMPDebugLightForce ? TRUE : FALSE );
	_AddCheckbox( hwndDlg, _ID_WIRECULL, "Wire cull none", 40, 186, 240, FWin_bTEMPDebugCullNone ? TRUE : FALSE );
	_AddLabel( hwndDlg, 20, 218, 620, 20, "Debug overlays:" );
	_AddCheckbox( hwndDlg, _ID_VIEWBOUNDS, "View bounds", 40, 244, 220, _bViewBounds );
	_AddCheckbox( hwndDlg, _ID_DEBUGAI, "Debug AI", 280, 244, 220, _bDebugAI );
	_AddLabel( hwndDlg, 20, 282, 620, 20, "Gameplay:" );
	_AddCheckbox( hwndDlg, _ID_PLAYERDEATH, "Player death (off = player never dies)", 40, 308, 420, _bPlayerDeath );
	_AddLabel( hwndDlg, 40, 334, 600, 20, "Player death is a debug option; retail always leaves player death on." );
	_AddLabel( hwndDlg, 20, 366, 620, 20, "Weapons:" );
	_AddCheckbox( hwndDlg, _ID_BROKENSCATTER, "Broken OP Scatter Blaster (full damage per pellet)", 40, 392, 420, _bBrokenScatterBlaster );
	_AddLabel( hwndDlg, 40, 418, 600, 20, "Pre-R129 behavior: every pellet applies full damage. Off = retail grouping." );

	// --- Footer (always visible) ----------------------------------------
	_nPageBeingBuilt = -1;
	_hwndStatus = CreateWindowEx( 0, "STATIC", "",
		WS_CHILD | WS_VISIBLE | SS_LEFT,
		16, 590, 628, 20, hwndDlg, (HMENU)(INT_PTR)_ID_STATUS, _hInstance, NULL );
	_AddButton( hwndDlg, _ID_START, "Start", 390, 622, 90, 30 );
	_AddButton( hwndDlg, _ID_START_DEV, "Start Dev", 486, 624, 80, 26 );
	_AddButton( hwndDlg, _ID_CANCEL, "Cancel", 572, 622, 72, 30 );

	_nActiveTab = _szMasterFile[0] ? _TAB_VIDEO : _TAB_FILES;
	_SelectTab( hwndDlg, _nActiveTab );

#if defined(MA_LINUX)
	ma_dlg_EndUpdate();
#endif
}

#if !defined(MA_LINUX)
// Returns the DPI mode that the thread had before, or NULL if this Windows does not know the mode.
static DPI_AWARENESS_CONTEXT _SetThreadDpi( DPI_AWARENESS_CONTEXT hContext )
{
	typedef DPI_AWARENESS_CONTEXT ( WINAPI *_SetThreadDpi_t )( DPI_AWARENESS_CONTEXT );
	const _SetThreadDpi_t pSetThreadDpi =
		(_SetThreadDpi_t)(void *)GetProcAddress( GetModuleHandleA( "user32.dll" ), "SetThreadDpiAwarenessContext" );
	return pSetThreadDpi ? pSetThreadDpi( hContext ) : NULL;
}
#endif

// Returns TRUE if the user asked to start the game.
static BOOL _ShowStartupDialog( void )
{
	WNDCLASSA wc;
	memset( &wc, 0, sizeof(wc) );
	wc.lpfnWndProc		= _DlgProc;
	wc.hInstance		= _hInstance;
	wc.hCursor			= LoadCursorA( NULL, IDC_ARROW );
	wc.hbrBackground	= (HBRUSH)(COLOR_BTNFACE + 1);
	wc.lpszClassName	= "MetalArmsStartup";
	if( !RegisterClassA( &wc ) ) {
		return FALSE;
	}

	HWND hwndDlg = CreateWindowExA(
		WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
		"MetalArmsStartup", "Metal Arms",
		WS_POPUPWINDOW | WS_CAPTION | WS_VISIBLE,
		CW_USEDEFAULT, CW_USEDEFAULT, 660, 700,
		NULL, NULL, _hInstance, NULL );
	if( !hwndDlg ) {
		return FALSE;
	}
	_CreateDialogControls( hwndDlg );

	_bStartRequested = FALSE;
	MSG msg;
	while( GetMessageA( &msg, NULL, 0, 0 ) > 0 ) {
		TranslateMessage( &msg );
		DispatchMessageA( &msg );
		if( msg.message == WM_QUIT ) {
			break;
		}
	}

	//R140: WM_QUIT is posted on destroy for Start, Cancel, Escape and the X
	//button alike. _OnStart sets this flag only after validation, so Cancel
	//with a stored master file no longer starts the game.
	return _bStartRequested;
}

#endif	// !__APPLE__ && !MA_LINUX

// ---------------------------------------------------------------------------
// Game startup
// ---------------------------------------------------------------------------

static void _GameloopExitFunction( void )
{
	gameloop_End();
}

static void _GameloopMinimizeFunction( void )
{
	// Retail passed NULL here; nothing to do.
}

// R165: native Windows rounds WaitForSingleObject/Sleep waits to the system
// timer tick (historically ~15.6ms) unless the process raises the resolution.
// The input sampler asks for 4ms so it can poll pads at 250Hz; without this
// guard it can silently run at ~64Hz, which is a plausible contributor to the
// persistent "controller feels slow/dropped" reports. Retail Xbox did not use
// a Windows timer wait.
class _WinTimerResolutionGuard {
public:
	_WinTimerResolutionGuard()
		: m_bRaised( FALSE )
	{
#if !defined(__APPLE__) && !defined(MA_LINUX)
		MMRESULT nResult = timeBeginPeriod( 1 );
		m_bRaised = ( TIMERR_NOERROR == nResult );
		_Trace( "[ma] timer res   : %s (timeBeginPeriod(1)=%u)\n",
				m_bRaised ? "1ms requested" : "not raised", (u32)nResult );
#endif
	}

	~_WinTimerResolutionGuard()
	{
#if !defined(__APPLE__) && !defined(MA_LINUX)
		if( m_bRaised )
		{
			timeEndPeriod( 1 );
		}
#endif
	}

private:
	BOOL m_bRaised;
};

static BOOL _RunGame( void )
{
	_WinTimerResolutionGuard oTimerResolutionGuard;

	// The wire/temp-probe diagnostics are developer-mode only. _LoadConfig
	// reads saved values so the launcher can show them, but a retail start
	// must not honour stale ones (the diagnostics line below logs the
	// effective state).
	if( !_bDevMode ) {
		FWin_bTEMPDebugProbes = FALSE;
		FWin_bTEMPDebugLightForce = FALSE;
		FWin_bTEMPDebugCullNone = FALSE;
	}

	{
		// Derive the game root (directory of the master file, trailing slash)
		// for loose assets that sit beside the .mst on disc - notably the
		// streaming .wvs files. Xbox set this from the DVD root; the Windows
		// port never assigned it, so CFAudioStream::Create() strcpy'd a NULL
		// source and crashed on the first title-screen music Create.
		strncpy( _szGameRootPath, _szMasterFile, sizeof(_szGameRootPath) - 1 );
		_szGameRootPath[sizeof(_szGameRootPath) - 1] = '\0';
		{
			char *pLast = strrchr( _szGameRootPath, '\\' );
			char *pFwd  = strrchr( _szGameRootPath, '/' );
			if ( pFwd && ( !pLast || pFwd > pLast ) ) pLast = pFwd;
			if ( pLast ) {
				*(pLast+1) = '\0';
			} else {
				_szGameRootPath[0] = '\0';
			}
		}
		_Trace( "[ma] game root   : %s\n", _szGameRootPath );

		//Loose assets are resolved from the game root. Make it the process CWD
		//as well, so any relative open in the engine lands in assets/ rather
		//than wherever the shortcut started. Settings, saves and the log use the
		//exe directory explicitly.
		if( _szGameRootPath[0] ) {
			if( SetCurrentDirectoryA( _szGameRootPath ) ) {
				_Trace( "[ma] cwd         : %s\n", _szGameRootPath );
			} else {
				_Trace( "[ma] cwd         : could not set '%s'\n", _szGameRootPath );
			}
		}

		char szDir[512] = "";
		strncpy( szDir, _szMasterFile, sizeof(szDir) - 1 );
		szDir[sizeof(szDir) - 1] = '\0';
		char *pSlash = strrchr( szDir, '\\' );
		if ( pSlash ) {
			*(pSlash+1) = '\0';
			strncat( szDir, "MOVIES\\", sizeof(szDir) - strlen(szDir) - 1 );
		} else {
			strncpy( szDir, "MOVIES\\", sizeof(szDir) - 1 );
			szDir[sizeof(szDir) - 1] = '\0';
		}
		strncpy( _szMoviePath, szDir, sizeof(_szMoviePath) - 1 );
		_szMoviePath[sizeof(_szMoviePath) - 1] = '\0';
	}

	//R69: the log now identifies the build and the state of the diagnostic switches.
	//Two rides were spent on "is the new exe actually running" and "did the ini key get
	//read"; this answers both in the first three lines.
	_Trace( "[ma] port build  : %s%s\n", MA_PORT_ROUND, MA_PORT_BUILD_TAG );
	_Trace( "[ma] diagnostics : TempProbes=%d WireLightForce=%d WireCullNone=%d\n",
		FWin_bTEMPDebugProbes ? 1 : 0, FWin_bTEMPDebugLightForce ? 1 : 0, FWin_bTEMPDebugCullNone ? 1 : 0 );
	_Trace( "[ma] ---- startup ----\n" );
	_Trace( "[ma] master file : %s\n", _szMasterFile );
	_Trace( "[ma] level       : %s\n", _szLevelFile[0] ? _szLevelFile : "(none)" );
	_Trace( "[ma] video       : %ux%u %u-bit %s\n", _nScreenWidth, _nScreenHeight, _nColorBits,
		_bFullscreen ? "fullscreen" : "windowed" );
	_Trace( "[ma] video MSAA  : %u (0=off)\n", _nMSAA );
	_Trace( "[ma] frame cap   : %d fps (0=off)\n", (int)_nFrameRateCap );

	fang_Init();
	_Trace( "[ma] fang_Init done\n" );

	// Same configuration the retail PC dialog used
	// (App/ma/win/ma_winDlg.cpp, CMa_winDlg::OnInitDialog / OnButtonRun).
	Fang_ConfigDefs.nRes_HeapBytes			= (64) * 1024 * 1024;
	Fang_ConfigDefs.pszFile_MasterFilePathName	= _szMasterFile;
	// Must be after fang_Init(): it NULLs every config pointer on entry.
	Fang_ConfigDefs.pszFile_GameRootPathName	= _szGameRootPath;
	Fang_ConfigDefs.pszMovie_BasePathName		= _szMoviePath;
	Fang_ConfigDefs.pFang_FcnPrintf			= _FangPrintf;
	Fang_ConfigDefs.nAudio_MaxSoundBytes		= (1024 * (36 * 1024));
	Fang_ConfigDefs.nAMem_FastAuxiliaryMemoryBytes	= 4048000;
	Fang_ConfigDefs.bCheckPoint_StartupSystem	= TRUE;
	Fang_ConfigDefs.nText_MaxCharsPerFrame		= 550;
	Fang_ConfigDefs.nText_MaxCharsPerPrintf	= 190;
	Fang_ConfigDefs.nMaxParticleEmitters		= 500;
	Fang_ConfigDefs.nMaxParticles				= 3000;
	Fang_ConfigDefs.nMaxParticleEmitterSprites	= 1000;

	// Runtime profiles are read by ffile during fang_Startup(), so configure
	// them after fang_Init() has reset the config pointers but before startup.
	if( _bModsEnabled ) {
		pcmods_Configure( _szModRoot[0] ? _szModRoot : NULL );
		_Trace( "[ma] mod profile(s): %s\n", pcmods_IsActive() ? pcmods_GetRoot() : "(none)" );
	} else {
		pcmods_Disable();
		_Trace( "[ma] mod loading : disabled (launcher checkbox off)\n" );
	}

	if( !fang_Startup() ) {
		_Trace( "[ma] fang_Startup FAILED\n" );
		MessageBoxA( NULL, "The Fang engine failed to start.\n\n"
						   "See ma_win_log.txt next to the executable for details.",
						"Metal Arms", MB_OK | MB_ICONERROR );
		return FALSE;
	}
	_Trace( "[ma] fang_Startup ok\n" );

	// Name the asset log once the file module is up. ffile_LogStart() only sets
	// _bLogSystemOK if it can open this file, and ffile_LogStop() asserts on that
	// flag -- gameloop.cpp:641 calls LogStart and :826/:839 call LogStop. With no
	// filename set the open fails and the flag stays false.
	//
	// This has to happen after fang_Startup(), not before it: ffile_OSDir_Open()
	// uses the file module's cookie table and its _bModuleInitialized flag, and
	// neither exists until the module has started. The retail dialog did the same thing (ma_winDlg.cpp:431), appending
	// "_asset_log.txt" to the executable's own path.
	{
		char szLogPath[MAX_PATH] = "";
		if( GetModuleFileNameA( NULL, szLogPath, MAX_PATH ) ) {
			char *pDot = strrchr( szLogPath, '.' );
			// A dot in a folder name is not the start of a file extension.
			if( pDot && !strchr( pDot, '\\' ) && !strchr( pDot, '/' ) ) *pDot = '\0';
			strncat( szLogPath, "_asset_log.txt", MAX_PATH - strlen(szLogPath) - 1 );
			_Trace( "[ma] asset log    : %s\n", szLogPath );
			if( !ffile_LogSetFilename( szLogPath ) ) {
				_Trace( "[ma] could not open the asset log; logging will be disabled\n" );
			}
		}
	}



	// Re-read the master file in case it was rebuilt since launch.
	Fang_ConfigDefs.pszFile_MasterFilePathName	= _szMasterFile;
	Fang_ConfigDefs.nAMem_FastAuxiliaryMemoryBytes	= 4048000;
	ffile_SetupFileMode();

	GameloopInitParm_t GameloopParms;
	memset( &GameloopParms, 0, sizeof(GameloopParms) );

	GameloopParms.fTargetFPS				= GAMELOOP_DEFAULT_TARGET_FPS;
	// The Windows dialog boots straight into the Level box's world with its
	// "Skip Level Select" checkbox. On the non-Windows builds there is no
	// dialog, so a development start with a Level= in the ini does the same.
	GameloopParms.bSkipLevelSelect		= ( _bDevMode && _szLevelFile[0] ) ? TRUE : FALSE;
	// Debug overlays are developer-mode only even if a stale ini keeps them on.
	GameloopParms.bViewBounds			= ( _bDevMode && _bViewBounds ) ? TRUE : FALSE;
	GameloopParms.nMaxSoundMgrSounds		= GAMELOOP_DEFAULT_MAX_SOUNDS;
	GameloopParms.bPlayerDeath			= ( _bDevMode && _bPlayerDeath ) ? TRUE : FALSE;
	GameloopParms.bDebugAI				= ( _bDevMode && _bDebugAI ) ? TRUE : FALSE;
	GameloopParms.nPlatform				= GAMELOOP_PLATFORM_GC;
	GameloopParms.pszInputFilename		= _szLevelFile;
	GameloopParms.pszScreenShotDir		= _szScreenshotDir;
	GameloopParms.BGColorRGB				= NULL;
	GameloopParms.pExitFunc				= _GameloopExitFunction;
	GameloopParms.pMinFunc				= _GameloopMinimizeFunction;
	GameloopParms.nMemCardUsageFlags		= GAMELOOP_MEMCARD_NONE;
	GameloopParms.pszMemCardDir			= "";
	GameloopParms.pauInputEmulationMap	= NULL;
	GameloopParms.pszInputEmulationDevName	= NULL;
	GameloopParms.bInstallAudio			= TRUE;
	GameloopParms.nLegServoLevel			= 0;
	GameloopParms.nArmServoLevel			= 0;
	GameloopParms.bDemoLaunched			= FALSE;
	GameloopParms.uTimeoutInterval		= 0;

	// The broken scatter blaster is a developer-mode option; retail always uses
	// the retail one-representative-pellet grouping.
	MA_bBrokenScatterBlaster = ( _bDevMode && _bBrokenScatterBlaster ) ? TRUE : FALSE;

	//R139: _LoadConfig() runs before fang_Init(); re-apply the request here so
	//module startup cannot have cleared it.
	FDX8Vid_nRequestedMSAA = _nMSAA;

	// Video window: the engine creates the window itself from this description.
	FVidWin_t* pVidWin = &GameloopParms.VidWin;
	memset( pVidWin, 0, sizeof(*pVidWin) );
	pVidWin->VidDev.nFlags		= FVID_DEVFLAG_NONE;
	pVidWin->VidDev.nOrdinal		= (u8)FMATH_MIN( _nDisplay, 255 );
	pVidWin->VidDev.nRenderer	= FVID_RENDERER_HARDWARE;
	strcpy( pVidWin->VidDev.szName, "Default" );

	// Windowed unless the launch dialog's Fullscreen box is ticked (Video/Fullscreen
	// in ma_win.ini). Fullscreen = FVID_MODEFLAG_NONE, which is what the retail
	// mode list uses for exclusive modes (fdx8vid.cpp tags only windowed entries
	// with FVID_MODEFLAG_WINDOWED). This was hardwired windowed while the port
	// still had no visible output and was never retested.
	pVidWin->VidMode.nFlags		= _bFullscreen ? FVID_MODEFLAG_NONE : FVID_MODEFLAG_WINDOWED;
	pVidWin->VidMode.nColorBits	= (u8)_nColorBits;
	pVidWin->VidMode.nDepthBits	= 24;
	pVidWin->VidMode.nStencilBits	= 8;
	pVidWin->VidMode.nPixelsAcross	= (u16)_nScreenWidth;
	pVidWin->VidMode.nPixelsDown	= (u16)_nScreenHeight;

	pVidWin->nSwapInterval		= 1;
	pVidWin->fUnitFSAA			= 0.0f;	//R139: the request lives in FDX8Vid_nRequestedMSAA
	pVidWin->hInstance			= _hInstance;
	pVidWin->hWnd				= NULL;
	pVidWin->nIconIDI			= 0;
	pVidWin->bAllowPowerSuspend	= TRUE;
	pVidWin->pFcnSuspend		= NULL;
	strcpy( pVidWin->szWindowTitle, "Metal Arms: Glitch in the System" );

	// PC port: retail mode unless -dev/autorun asked for the development shell.
	// Sets Gameloop_bRetailMode + Fang_bDevOverlays before the game thread
	// starts: no dev cheats, no debug overlays, no debug pad holds.
	gameloop_EnterRetailMode( _bDevMode ? FALSE : TRUE );
	_Trace( "[ma] mode       : %s\n", _bDevMode ? "development (-dev)" : "retail" );


	floop_SetFrameRateCap( (f32)_nFrameRateCap );
	_Trace( "[ma] calling gameloop_Start...\n" );
	const BOOL bStarted = gameloop_Start( &GameloopParms );
	_Trace( "[ma] gameloop_Start returned %d\n", bStarted );

	if( bStarted ) {
		// On Windows the gameloop does not run here. The Windows build of
		// floop_InstallGameloop only installs it -- it spawns a CGameThread and
		// returns TRUE immediately (the while(TRUE) version at fdx8loop.cpp:825
		// is the #else, the console path). The main thread's job is to pump
		// messages for the render window, which is what MFC's CWinApp::Run used
		// to do. Returning from WinMain without doing so tore the process down,
		// and the game thread with it, which is why the game appeared to do
		// nothing at all.
		//
		// Do NOT pump messages here.
		//
		// The Windows floop runs the gameloop on CGameThread, and that thread has
		// its own message loop (fdx8loop.cpp:577):
		//
		//     while( TRUE ) {
		//         if( PeekMessage( &Msg, NULL, 0, 0, PM_NOREMOVE ) ) {
		//             if( !PumpMessage() ) break;      // WM_QUIT
		//         } else {
		//             bCallGameloop = _ExecOneLoop();   // <-- the actual frame
		//         }
		//     }
		//
		// The gameloop only advances when the queue is *empty*. Draining it from
		// the main thread means it is never empty when the game thread looks, so
		// _ExecOneLoop() is never called and not a single frame is drawn -- which
		// is exactly the symptom: the window is created and shown, then nothing
		// renders and the process winds down.
		//
		// The main thread's only job is to stay alive until the gameloop stops.
	#if !defined(__APPLE__) && !defined(MA_LINUX)
		_Trace( "[ma] waiting for the gameloop thread\n" );
		while( floop_IsGameloopRunning() ) {
			Sleep( 10 );
		}
	#endif
		_Trace( "[ma] gameloop no longer running, returning from WinMain\n" );
		return TRUE;
	}

	if( !bStarted ) {
		MessageBoxA( NULL, "The game loop failed to start.\n\n"
						   "See ma_win_log.txt next to the executable for details.",
						"Metal Arms", MB_OK | MB_ICONERROR );
	}
	return bStarted;
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

// -mod <folder>, -mod=<folder>, or the same with a leading slash. This is the
// command-line equivalent of MA_PORT_MOD_ROOT and the [Paths] ModRoot setting.
static BOOL _ParseModRootArgument( const char *pszCmdLine ) {
	const char *p = pszCmdLine;
	while( p && *p ) {
		while( *p == ' ' || *p == '\t' ) p++;
		if( !*p ) break;
		const char *pTok = p;
		while( *p && *p != ' ' && *p != '\t' ) p++;
		int nTok = (int)( p - pTok );
		while( nTok > 0 && ( *pTok == '-' || *pTok == '/' ) ) { pTok++; nTok--; }

		const char *pValue = NULL;
		int nValue = 0;
		if( nTok == 3 && ( pTok[0] | 0x20 ) == 'm' && ( pTok[1] | 0x20 ) == 'o' && ( pTok[2] | 0x20 ) == 'd' ) {
			const char *q = p;
			while( *q == ' ' || *q == '\t' ) q++;
			if( *q == '"' ) {
				q++;
				pValue = q;
				while( *q && *q != '"' ) q++;
				nValue = (int)( q - pValue );
				if( *q == '"' ) q++;
			} else {
				pValue = q;
				while( *q && *q != ' ' && *q != '\t' ) q++;
				nValue = (int)( q - pValue );
			}
			p = q;
		} else if( nTok > 4 && ( pTok[0] | 0x20 ) == 'm' && ( pTok[1] | 0x20 ) == 'o' &&
			( pTok[2] | 0x20 ) == 'd' && pTok[3] == '=' ) {
			pValue = pTok + 4;
			nValue = nTok - 4;
		}

		if( pValue && nValue > 0 ) {
			if( nValue >= (int)sizeof(_szModRoot) ) nValue = sizeof(_szModRoot) - 1;
			memcpy( _szModRoot, pValue, nValue );
			_szModRoot[nValue] = '\0';
			_bModRootFromCommandLine = TRUE;
			return TRUE;
		}
	}
	return FALSE;
}

int WINAPI WinMain( HINSTANCE hInstance, HINSTANCE hPrevInstance,
					PSTR pszCmdLine, int nCmdShow )
{
	(void)hPrevInstance;
	(void)nCmdShow;

	_hInstance = hInstance;

#if defined(__APPLE__) || defined(MA_LINUX)
	_InstallCrashSignals();
#else
	AddVectoredExceptionHandler( 1, _CrashLogger );

#if !defined(MA_LINUX)
	// Windows gives real pixel sizes only to a process that says it handles
	// high-DPI screens. Without this, a desktop scaled to 150 percent reports
	// a smaller size, and Windows stretches the window of the game.
	// SetProcessDpiAwarenessContext, for a newer Windows, covers every display
	// with its own scaling; SetProcessDPIAware covers only the main one.
	{
		typedef BOOL ( WINAPI *_SetProcessDpi_t )( DPI_AWARENESS_CONTEXT );
		const _SetProcessDpi_t pSetProcessDpi =
			(_SetProcessDpi_t)(void *)GetProcAddress( GetModuleHandleA( "user32.dll" ), "SetProcessDpiAwarenessContext" );
		if( !pSetProcessDpi || !pSetProcessDpi( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ) ) {
			SetProcessDPIAware();
		}
	}
#endif
#endif

	CoInitialize( NULL );

	CSettings::SetSettingsFilename( "ma_win.ini" );
	CSettings::SetApplicationName( "ma_win" );

	// Command line, case-insensitive tokens; a leading '-' or '/' is ignored:
	//   autorun  boot straight in, development mode (what it always did)
	//   dev      through the launch dialog in development mode (Developer mode
	//            pre-ticked): dev menu, dev cheats, level jump, debug options
	//   play     boot straight in, retail mode
	//   (none)   retail-mode launch dialog (developer mode off, debug log off)
	BOOL bAutoRun = FALSE;
	_ParseModRootArgument( pszCmdLine );
	if( pszCmdLine ) {
		for( const char* p = pszCmdLine; *p; p++ ) {
			if( *p == 'a' || *p == 'A' ) {
				const char* q = p;
				while( *q == 'a' || *q == 'A' ) { q++; }
				if( strncmp( q, "utorun", 6 ) == 0 ) {
					bAutoRun = TRUE;
					_bDevMode = TRUE;
				}
			}
		}
		for( const char* p = pszCmdLine; *p; ) {
			while( *p == ' ' || *p == '\t' ) { p++; }
			const char* pTok = p;
			while( *p && *p != ' ' && *p != '\t' ) { p++; }
			int nTok = (int)( p - pTok );
			while( nTok > 0 && ( *pTok == '-' || *pTok == '/' ) ) { pTok++; nTok--; }
			if( nTok == 3
				&& ( pTok[0] | 0x20 ) == 'd' && ( pTok[1] | 0x20 ) == 'e' && ( pTok[2] | 0x20 ) == 'v' ) {
				_bDevMode = TRUE;
			} else if( nTok == 4
				&& ( pTok[0] | 0x20 ) == 'p' && ( pTok[1] | 0x20 ) == 'l'
				&& ( pTok[2] | 0x20 ) == 'a' && ( pTok[3] | 0x20 ) == 'y' ) {
				bAutoRun = TRUE;
				_bDevMode = FALSE;
			}
		}
	}

	// The mac port has no launcher window; its check driver boots straight
	// in. Linux and Windows share the same launch dialog (XISO extract,
	// resolution, mods, debug options). -play and -autorun boot straight in;
	// -dev still shows the dialog, with Developer mode pre-ticked.
#if defined(__APPLE__)
	bAutoRun = TRUE;
#endif

	// Reads Debug/LogFile; retail forces it off inside (_bDevMode already set).
	_LoadConfig();

	// After _LoadConfig: gated on the Debug/LogFile flag. Also emits the first
	// trace lines, so the crash handler must already be installed above.
	_OpenLog();

	if( bAutoRun && _szMasterFile[0] != '\0' ) {
		if( !_RunGame() ) {
			CoUninitialize();
			return 1;
		}
		CoUninitialize();
		return 0;
	}

#if defined(__APPLE__)
	_Trace( "[ma] FAILED: assets/metallarms_xb.mst was not found beside the program. Extract your own disc into assets/.\n" );
	CoUninitialize();
	return 1;
#elif defined(MA_LINUX)
	// The launcher dialog on SDL3: it can extract a disc image into assets,
	// change the resolution and start the game in retail or development mode.
	_FindDisplays();
	if( !_ShowStartupDialog() ) {
		CoUninitialize();
		return 0;
	}

	// The launch dialog can change Debug/LogFile; _OpenLog above ran before it.
	_ApplyLogFileState();

	if( !_RunGame() ) {
		CoUninitialize();
		return 1;
	}

	CoUninitialize();
	return 0;
#else

	// The displays come first, as the dialog then runs in a mode where Windows
	// reports scaled sizes. The dialog has fixed pixel sizes, so Windows scales
	// it to a size that can be read on each display.
	_FindDisplays();
	if( !_ShowStartupDialog() ) {
		CoUninitialize();
		return 0;
	}

	// The launch dialog can change Debug/LogFile; _OpenLog above ran before it.
	_ApplyLogFileState();

	if( !_RunGame() ) {
		CoUninitialize();
		return 1;
	}

	CoUninitialize();
	return 0;
#endif	// !__APPLE__ && !MA_LINUX
}

#if defined(__APPLE__) || defined(MA_LINUX)

static int _MainOnWindowStack( void *pArg )
{
	if( !ma_window_SelfCheck() ) {
		return 1;
	}
	return WinMain( NULL, NULL, (PSTR)pArg, 0 );
}

// The entry point joins the arguments into one command line, as Windows passes
// it, and runs WinMain on a stack inside the 4 GB window that the 32-bit values
// of the game can address.
int main( int nArgCount, char **apszArg )
{
	static char szCmdLine[2048];
	int i;

	for( i = 1; i < nArgCount; i++ ) {
		if( i > 1 ) {
			strncat( szCmdLine, " ", sizeof(szCmdLine) - strlen( szCmdLine ) - 1 );
		}
		// An argument with a space gets quotes, which the command line parsers of the game read.
		const char *pszQuote = strchr( apszArg[i], ' ' ) ? "\"" : "";
		strncat( szCmdLine, pszQuote, sizeof(szCmdLine) - strlen( szCmdLine ) - 1 );
		strncat( szCmdLine, apszArg[i], sizeof(szCmdLine) - strlen( szCmdLine ) - 1 );
		strncat( szCmdLine, pszQuote, sizeof(szCmdLine) - strlen( szCmdLine) - 1 );
	}

	// DXVK reads these when the Direct3D object is created. It must draw into the
	// SDL window of the compat layer, and its log and shader cache stay next to
	// the program unless the user sets a path.
	setenv( "DXVK_WSI_DRIVER", "SDL3", 0 );
	setenv( "DXVK_LOG_PATH", "none", 0 );
	{
		char szCache[MAX_PATH] = "";
		if( GetModuleFileNameA( NULL, szCache, MAX_PATH ) ) {
			char *pSlash = strrchr( szCache, '/' );
			if( pSlash ) {
				*(pSlash + 1) = '\0';
				strncat( szCache, "dxvk-cache", sizeof(szCache) - strlen( szCache ) - 1 );
				setenv( "DXVK_SHADER_CACHE_PATH", szCache, 0 );
			}
		}
	}

	return ma_window_RunOnWindowStack( _MainOnWindowStack, szCmdLine );
}

#endif	// __APPLE__ || MA_LINUX
