//////////////////////////////////////////////////////////////////////////////////////
// user32_sdl.cpp - The user32 and gdi32 functions of the macOS build, on SDL3.
//
// The video module (Lib/Fang2/dx/fdx8vid.cpp) creates its window and receives its window
// messages through these functions. An HWND is the SDL_Window pointer, because DXVK native
// casts the HWND of a Direct3D device back to an SDL_Window. The declarations are in
// compat/macos/winuser.h and compat/macos/windows.h.
//////////////////////////////////////////////////////////////////////////////////////

#include <SDL3/SDL.h>

#include "fang.h"
#include <windows.h>
#include "dlgctrl.h"


//////////////////////////////////////////////////////////////////////////////////////
// Local Defines:
//////////////////////////////////////////////////////////////////////////////////////

#define _MAX_CLASSES			8
#define _MAX_CLASS_NAME_LEN		63
#define _MAX_TITLE_BYTES		512
#define _DEFAULT_WINDOW_WIDTH	640
#define _DEFAULT_WINDOW_HEIGHT	480
#define _EVENTS_PER_READ		32
#define _LANGID_ENGLISH_US		0x0409


//////////////////////////////////////////////////////////////////////////////////////
// Local Structures:
//////////////////////////////////////////////////////////////////////////////////////

struct _Class_t
{
	char szName[_MAX_CLASS_NAME_LEN+1];
	WNDPROC pFcnWndProc;
	HCURSOR hCursor;
};

// The game has one window, so this layer keeps the state of one window.
struct _Window_t
{
	SDL_Window *pWindow;		// NULL=no window exists
	WNDPROC pFcnWndProc;
	HCURSOR hClassCursor;
	DWORD nStyle;
	DWORD nExStyle;
	LONG_PTR nUserData;
	BOOL bFullscreen;
};

struct _LangMap_t
{
	const char *pszLanguage;	// ISO 639 code of SDL_Locale
	WORD nLangID;
};


//////////////////////////////////////////////////////////////////////////////////////
// Local Variables:
//////////////////////////////////////////////////////////////////////////////////////

static _Class_t _aClasses[_MAX_CLASSES];
static u32 _nClassCount;
static _Window_t _Win;

static HCURSOR _hCurCursor = (HCURSOR)IDC_ARROW;
static int _nShowCursorCount;
static HWND _hCaptureWnd;

// These are the language codes that fsysinfo_ModuleStartup() looks for.
static const _LangMap_t _aLangMap[] = {
	{ "fr", 0x040c },
	{ "de", 0x0407 },
	{ "es", 0x0c0a },
	{ "it", 0x0410 },
	{ "nl", 0x0413 },
	{ "ja", 0x0411 },
	{ "ko", 0x0412 },
	{ "zh", 0x0804 },
};


//////////////////////////////////////////////////////////////////////////////////////
// Static Functions:
//////////////////////////////////////////////////////////////////////////////////////

static _Window_t *_FindWindow( HWND hWnd );
static _Class_t *_FindClass( const char *pszName );
static void _NarrowString( char *pszDest, u32 nDestBytes, LPCWSTR pwszSrc );
static void _AnsiToUtf8( char *pszDest, u32 nDestBytes, LPCSTR pszSrc );
static BOOL _GetDisplaySize( SDL_Window *pWindow, int *pnWidth, int *pnHeight );
static BOOL _IsFullscreenRequest( SDL_Window *pWindow, DWORD nStyle, int nWidth, int nHeight );
static HWND _CreateWindow( DWORD nExStyle, const char *pszClassName, const char *pszUtf8Title, DWORD nStyle, int nX, int nY, int nWidth, int nHeight );
static LRESULT _SendToWindow( UINT nMsg, WPARAM wParam, LPARAM lParam );
static void _ApplyCursor( void );
static WPARAM _MouseKeyFlags( void );
static void _HandleEvent( const SDL_Event *pEvent );
static BOOL _IsScancodeDown( SDL_Scancode nScancode );
static SDL_Scancode _VirtualKeyToScancode( int nVirtualKey );
static BOOL _IsVirtualKeyDown( int nVirtualKey );


//////////////////////////////////////////////////////////////////////////////////////
// Public Functions:
//////////////////////////////////////////////////////////////////////////////////////

//
// The other modules must read the keyboard, the mouse and the pads through the SDL state
// functions, because this function removes every event from the SDL queue.
//
void ma_user32_PumpEvents( void )
{
	SDL_Event aEvents[_EVENTS_PER_READ];
	int i, nCount;

	SDL_PumpEvents();

	while( (nCount = SDL_PeepEvents( aEvents, _EVENTS_PER_READ, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST )) > 0 )
	{
		for( i=0; i<nCount; i++ )
		{
			_HandleEvent( &aEvents[i] );
		}
	}
}


//
//
//
ATOM RegisterClassA( const WNDCLASSA *pClass )
{
	_Class_t *pEntry;

	if( pClass==NULL || pClass->lpszClassName==NULL || pClass->lpfnWndProc==NULL )
	{
		return 0;
	}

	// The launcher window registers its procedure here.
	ma_dlg_RegisterProc( pClass->lpszClassName, pClass->lpfnWndProc );

	pEntry = _FindClass( pClass->lpszClassName );
	if( pEntry == NULL )
	{
		if( _nClassCount >= _MAX_CLASSES )
		{
			DEVPRINTF( "user32: RegisterClass() has no room for class '%s'.\n", pClass->lpszClassName );
			return 0;
		}
		pEntry = &_aClasses[_nClassCount++];
		SDL_strlcpy( pEntry->szName, pClass->lpszClassName, sizeof(pEntry->szName) );
	}

	pEntry->pFcnWndProc = pClass->lpfnWndProc;
	pEntry->hCursor = pClass->hCursor;

	return (ATOM)( (pEntry - _aClasses) + 1 );
}


//
//
//
ATOM RegisterClassW( const WNDCLASSW *pClass )
{
	WNDCLASSA ClassA;
	char szName[_MAX_CLASS_NAME_LEN+1];

	if( pClass==NULL || pClass->lpszClassName==NULL )
	{
		return 0;
	}

	_NarrowString( szName, sizeof(szName), pClass->lpszClassName );

	FANG_ZEROSTRUCT( ClassA );
	ClassA.lpfnWndProc = pClass->lpfnWndProc;
	ClassA.hCursor = pClass->hCursor;
	ClassA.lpszClassName = szName;

	return RegisterClassA( &ClassA );
}


//
//
//
BOOL UnregisterClassA( LPCSTR pszClassName, HINSTANCE hInstance )
{
	_Class_t *pEntry;

	pEntry = pszClassName ? _FindClass( pszClassName ) : NULL;
	if( pEntry == NULL )
	{
		return FALSE;
	}

	*pEntry = _aClasses[--_nClassCount];
	return TRUE;
}


//
//
//
HWND CreateWindowExA( DWORD nExStyle, LPCSTR pszClassName, LPCSTR pszTitle, DWORD nStyle, int nX, int nY, int nWidth, int nHeight, HWND hParent, HMENU hMenu, HINSTANCE hInstance, LPVOID pParam )
{
	char szUtf8Title[_MAX_TITLE_BYTES];

	if( pszClassName == NULL )
	{
		return NULL;
	}

	// The launcher layer builds its controls through this call while up.
	if( ma_dlg_IsUp() || ( pszClassName && strcmp( pszClassName, "MetalArmsStartup" ) == 0 ) ) {
		_AnsiToUtf8( szUtf8Title, sizeof(szUtf8Title), pszTitle );
		return ma_dlg_CreateWindow( nExStyle, pszClassName, szUtf8Title, nStyle, nX, nY, nWidth, nHeight, hMenu );
	}

	_AnsiToUtf8( szUtf8Title, sizeof(szUtf8Title), pszTitle );

	return _CreateWindow( nExStyle, pszClassName, szUtf8Title, nStyle, nX, nY, nWidth, nHeight );
}


//
//
//
HWND CreateWindowExW( DWORD nExStyle, LPCWSTR pwszClassName, LPCWSTR pwszTitle, DWORD nStyle, int nX, int nY, int nWidth, int nHeight, HWND hParent, HMENU hMenu, HINSTANCE hInstance, LPVOID pParam )
{
	char szClassName[_MAX_CLASS_NAME_LEN+1];
	char *pszUtf8Title;
	u32 nTitleLen;
	HWND hWnd;

	if( pwszClassName == NULL )
	{
		return NULL;
	}

	_NarrowString( szClassName, sizeof(szClassName), pwszClassName );

	pszUtf8Title = NULL;
	if( pwszTitle )
	{
		for( nTitleLen=0; pwszTitle[nTitleLen]; nTitleLen++ ) {}
		pszUtf8Title = SDL_iconv_string( "UTF-8", "UTF-16LE", (const char *)pwszTitle, (nTitleLen + 1) * sizeof(WCHAR) );
	}

	hWnd = _CreateWindow( nExStyle, szClassName, pszUtf8Title ? pszUtf8Title : "", nStyle, nX, nY, nWidth, nHeight );

	SDL_free( pszUtf8Title );
	return hWnd;
}


//
//
//
BOOL DestroyWindow( HWND hWnd )
{
	_Window_t *pWin;

	if( ma_dlg_IsWindow( hWnd ) )
	{
		return ma_dlg_DestroyWindow( hWnd );
	}
	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return FALSE;
	}

	_SendToWindow( WM_DESTROY, 0, 0 );

	if( _hCaptureWnd == hWnd )
	{
		ReleaseCapture();
	}

	SDL_DestroyWindow( pWin->pWindow );
	FANG_ZEROSTRUCT( *pWin );

	return TRUE;
}


//
//
//
BOOL IsWindow( HWND hWnd )
{
	if( ma_dlg_IsWindow( hWnd ) )
	{
		return TRUE;
	}
	return _FindWindow( hWnd ) != NULL;
}


//
//
//
BOOL ShowWindow( HWND hWnd, int nCmdShow )
{
	_Window_t *pWin;
	BOOL bWasVisible;

	if( ma_dlg_IsWindow( hWnd ) )
	{
		return ma_dlg_ShowWindow( hWnd, nCmdShow );
	}

	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return FALSE;
	}

	bWasVisible = IsWindowVisible( hWnd );

	switch( nCmdShow )
	{
	case SW_HIDE:
		SDL_HideWindow( pWin->pWindow );
		break;

	case SW_MINIMIZE:
	case SW_SHOWMINIMIZED:
	case SW_SHOWMINNOACTIVE:
		SDL_MinimizeWindow( pWin->pWindow );
		break;

	case SW_SHOWMAXIMIZED:
		SDL_ShowWindow( pWin->pWindow );
		SDL_MaximizeWindow( pWin->pWindow );
		break;

	case SW_RESTORE:
	case SW_SHOWNORMAL:
		SDL_ShowWindow( pWin->pWindow );
		SDL_RestoreWindow( pWin->pWindow );
		break;

	default:
		SDL_ShowWindow( pWin->pWindow );
		break;
	}

	SDL_SyncWindow( pWin->pWindow );
	return bWasVisible;
}


//
//
//
BOOL UpdateWindow( HWND hWnd )
{
	if( ma_dlg_IsWindow( hWnd ) )
	{
		return ma_dlg_UpdateWindow( hWnd );
	}

	return _FindWindow( hWnd ) != NULL;
}


//
//
//
BOOL IsIconic( HWND hWnd )
{
	_Window_t *pWin;

	pWin = _FindWindow( hWnd );
	return pWin && (SDL_GetWindowFlags( pWin->pWindow ) & SDL_WINDOW_MINIMIZED);
}


//
//
//
BOOL IsWindowVisible( HWND hWnd )
{
	_Window_t *pWin;

	if( ma_dlg_IsWindow( hWnd ) )
	{
		return ma_dlg_IsWindowVisible( hWnd );
	}

	pWin = _FindWindow( hWnd );
	return pWin && !(SDL_GetWindowFlags( pWin->pWindow ) & SDL_WINDOW_HIDDEN);
}


//
//
//
HWND GetParent( HWND hWnd )
{
	return NULL;
}


//
//
//
HWND GetDesktopWindow( void )
{
	return NULL;
}

HWND FindWindowA( LPCSTR pszClass, LPCSTR pszName ) {
	(void)pszName;
	if( !_Win.pWindow ) {
		return NULL;
	}
	// The engine registers exactly one window class, "Fang D3D Window".
	if( pszClass && strcmp( pszClass, "Fang D3D Window" ) != 0 ) {
		return NULL;
	}
	return (HWND)_Win.pWindow;
}


//
//
//
HWND GetFocus( void )
{
	if( _Win.pWindow && SDL_GetKeyboardFocus()==_Win.pWindow )
	{
		return (HWND)_Win.pWindow;
	}

	return NULL;
}


//
//
//
HWND SetFocus( HWND hWnd )
{
	HWND hOldFocus;

	hOldFocus = GetFocus();
	SetForegroundWindow( hWnd );

	return hOldFocus;
}


//
//
//
HWND GetActiveWindow( void )
{
	return GetFocus();
}


//
//
//
HWND GetForegroundWindow( void )
{
	return GetFocus();
}


//
//
//
BOOL SetForegroundWindow( HWND hWnd )
{
	_Window_t *pWin;

	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return FALSE;
	}

	return SDL_RaiseWindow( pWin->pWindow ) ? TRUE : FALSE;
}


//
//
//
BOOL SetWindowTextA( HWND hWnd, LPCSTR pszTitle )
{
	if( ma_dlg_IsWindow( hWnd ) )
	{
		return ma_dlg_SetWindowTextA( hWnd, pszTitle );
	}

	_Window_t *pWin;
	char szUtf8Title[_MAX_TITLE_BYTES];

	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return FALSE;
	}

	_AnsiToUtf8( szUtf8Title, sizeof(szUtf8Title), pszTitle );

	return SDL_SetWindowTitle( pWin->pWindow, szUtf8Title ) ? TRUE : FALSE;
}


//
//
//
BOOL GetClientRect( HWND hWnd, LPRECT pRect )
{
	_Window_t *pWin;
	int nWidth, nHeight;

	pWin = _FindWindow( hWnd );
	if( pWin==NULL || pRect==NULL || !SDL_GetWindowSize( pWin->pWindow, &nWidth, &nHeight ) )
	{
		return FALSE;
	}

	pRect->left = 0;
	pRect->top = 0;
	pRect->right = nWidth;
	pRect->bottom = nHeight;

	return TRUE;
}


//
//
//
BOOL GetWindowRect( HWND hWnd, LPRECT pRect )
{
	_Window_t *pWin;
	int nX, nY, nWidth, nHeight;

	pWin = _FindWindow( hWnd );
	if( pWin==NULL || pRect==NULL )
	{
		return FALSE;
	}

	if( !SDL_GetWindowPosition( pWin->pWindow, &nX, &nY ) || !SDL_GetWindowSize( pWin->pWindow, &nWidth, &nHeight ) )
	{
		return FALSE;
	}

	pRect->left = nX;
	pRect->top = nY;
	pRect->right = nX + nWidth;
	pRect->bottom = nY + nHeight;

	return TRUE;
}


//
// The rectangle stays as it is, because a size that CreateWindow or SetWindowPos receives
// is the client size in this layer.
//
BOOL AdjustWindowRect( LPRECT pRect, DWORD nStyle, BOOL bMenu )
{
	return pRect != NULL;
}


//
//
//
BOOL AdjustWindowRectEx( LPRECT pRect, DWORD nStyle, BOOL bMenu, DWORD nExStyle )
{
	return pRect != NULL;
}


//
//
//
BOOL MoveWindow( HWND hWnd, int nX, int nY, int nWidth, int nHeight, BOOL bRepaint )
{
	return SetWindowPos( hWnd, NULL, nX, nY, nWidth, nHeight, SWP_NOZORDER );
}


//
// The engine makes a fullscreen window by giving a WS_POPUP window the size of the screen.
// That request becomes an SDL fullscreen window here.
//
BOOL SetWindowPos( HWND hWnd, HWND hWndInsertAfter, int nX, int nY, int nWidth, int nHeight, UINT nFlags )
{
	if( ma_dlg_IsWindow( hWnd ) )
	{
		return ma_dlg_SetWindowPos( hWnd, hWndInsertAfter, nX, nY, nWidth, nHeight, nFlags );
	}

	_Window_t *pWin;

	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return FALSE;
	}

	if( !(nFlags & SWP_NOSIZE) )
	{
		BOOL bFullscreen = _IsFullscreenRequest( pWin->pWindow, pWin->nStyle, nWidth, nHeight );

		if( bFullscreen != pWin->bFullscreen )
		{
			SDL_SetWindowFullscreen( pWin->pWindow, bFullscreen ? true : false );
			pWin->bFullscreen = bFullscreen;
		}

		if( !bFullscreen && nWidth>0 && nHeight>0 )
		{
			SDL_SetWindowSize( pWin->pWindow, nWidth, nHeight );
		}
	}

	if( !(nFlags & SWP_NOMOVE) && !pWin->bFullscreen )
	{
		SDL_SetWindowPosition( pWin->pWindow, nX, nY );
	}

	if( !(nFlags & SWP_NOZORDER) )
	{
		if( hWndInsertAfter == HWND_TOPMOST )
		{
			SDL_SetWindowAlwaysOnTop( pWin->pWindow, true );
		}
		else if( hWndInsertAfter == HWND_NOTOPMOST )
		{
			SDL_SetWindowAlwaysOnTop( pWin->pWindow, false );
		}
	}

	if( nFlags & SWP_SHOWWINDOW )
	{
		SDL_ShowWindow( pWin->pWindow );
	}
	else if( nFlags & SWP_HIDEWINDOW )
	{
		SDL_HideWindow( pWin->pWindow );
	}

	// The engine reads the window size right after this call, so the change must be complete.
	SDL_SyncWindow( pWin->pWindow );

	return TRUE;
}


//
//
//
BOOL GetWindowPlacement( HWND hWnd, WINDOWPLACEMENT *pPlacement )
{
	_Window_t *pWin;
	SDL_WindowFlags nFlags;

	pWin = _FindWindow( hWnd );
	if( pWin==NULL || pPlacement==NULL )
	{
		return FALSE;
	}

	nFlags = SDL_GetWindowFlags( pWin->pWindow );

	FANG_ZEROSTRUCT( *pPlacement );
	pPlacement->length = sizeof(WINDOWPLACEMENT);
	if( nFlags & SDL_WINDOW_MINIMIZED )
	{
		pPlacement->showCmd = SW_SHOWMINIMIZED;
	}
	else if( nFlags & SDL_WINDOW_MAXIMIZED )
	{
		pPlacement->showCmd = SW_SHOWMAXIMIZED;
	}
	else
	{
		pPlacement->showCmd = SW_SHOWNORMAL;
	}
	GetWindowRect( hWnd, &pPlacement->rcNormalPosition );

	return TRUE;
}


//
// Only the show command is applied. The engine uses this function to minimize and to
// restore its window, and it passes back the rectangle that GetWindowPlacement gave.
//
BOOL SetWindowPlacement( HWND hWnd, const WINDOWPLACEMENT *pPlacement )
{
	if( _FindWindow( hWnd )==NULL || pPlacement==NULL )
	{
		return FALSE;
	}

	ShowWindow( hWnd, pPlacement->showCmd );
	return TRUE;
}


//
//
//
BOOL ClientToScreen( HWND hWnd, LPPOINT pPoint )
{
	_Window_t *pWin;
	int nX, nY;

	pWin = _FindWindow( hWnd );
	if( pWin==NULL || pPoint==NULL || !SDL_GetWindowPosition( pWin->pWindow, &nX, &nY ) )
	{
		return FALSE;
	}

	pPoint->x += nX;
	pPoint->y += nY;

	return TRUE;
}


//
// As on Windows, a NULL window is the desktop, and the point stays as it is.
//
BOOL ScreenToClient( HWND hWnd, LPPOINT pPoint )
{
	_Window_t *pWin;
	int nX, nY;

	if( pPoint == NULL )
	{
		return FALSE;
	}

	if( hWnd == NULL )
	{
		return TRUE;
	}

	pWin = _FindWindow( hWnd );
	if( pWin==NULL || !SDL_GetWindowPosition( pWin->pWindow, &nX, &nY ) )
	{
		return FALSE;
	}

	pPoint->x -= nX;
	pPoint->y -= nY;

	return TRUE;
}


//
//
//
BOOL SetRect( LPRECT pRect, int nLeft, int nTop, int nRight, int nBottom )
{
	if( pRect == NULL )
	{
		return FALSE;
	}

	pRect->left = nLeft;
	pRect->top = nTop;
	pRect->right = nRight;
	pRect->bottom = nBottom;

	return TRUE;
}


//
//
//
LONG_PTR GetWindowLongPtrA( HWND hWnd, int nIndex )
{
	_Window_t *pWin;
	SDL_WindowFlags nFlags;
	DWORD nStyle;

	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return 0;
	}

	switch( nIndex )
	{
	case GWL_STYLE:
		nFlags = SDL_GetWindowFlags( pWin->pWindow );
		nStyle = pWin->nStyle & ~(WS_VISIBLE | WS_MINIMIZE);
		if( !(nFlags & SDL_WINDOW_HIDDEN) )
		{
			nStyle |= WS_VISIBLE;
		}
		if( nFlags & SDL_WINDOW_MINIMIZED )
		{
			nStyle |= WS_MINIMIZE;
		}
		return (LONG_PTR)nStyle;

	case GWL_EXSTYLE:
		return (LONG_PTR)pWin->nExStyle;

	case GWLP_WNDPROC:
		return (LONG_PTR)pWin->pFcnWndProc;

	case GWLP_USERDATA:
		return pWin->nUserData;
	}

	return 0;
}


//
//
//
LONG_PTR SetWindowLongPtrA( HWND hWnd, int nIndex, LONG_PTR nValue )
{
	_Window_t *pWin;
	LONG_PTR nOldValue;

	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return 0;
	}

	nOldValue = GetWindowLongPtrA( hWnd, nIndex );

	switch( nIndex )
	{
	case GWL_STYLE:
		pWin->nStyle = (DWORD)nValue;
		SDL_SetWindowBordered( pWin->pWindow, ((pWin->nStyle & WS_CAPTION) == WS_CAPTION) ? true : false );
		break;

	case GWL_EXSTYLE:
		pWin->nExStyle = (DWORD)nValue;
		break;

	case GWLP_WNDPROC:
		pWin->pFcnWndProc = (WNDPROC)nValue;
		break;

	case GWLP_USERDATA:
		pWin->nUserData = nValue;
		break;
	}

	return nOldValue;
}


//
//
//
LONG GetWindowLongA( HWND hWnd, int nIndex )
{
	return (LONG)GetWindowLongPtrA( hWnd, nIndex );
}


//
// A LONG is 32 bits wide and cannot hold a pointer on arm64. A window procedure that
// arrives through this function is not installed, because a call to it would crash.
//
LONG SetWindowLongA( HWND hWnd, int nIndex, LONG nValue )
{
	if( nIndex == GWL_WNDPROC )
	{
		DEVPRINTF( "user32: SetWindowLong( GWL_WNDPROC ) ignored. Use SetWindowLongPtr().\n" );
		return 0;
	}

	return (LONG)SetWindowLongPtrA( hWnd, nIndex, nValue );
}


//
//
//
ULONG_PTR SetClassLongPtrA( HWND hWnd, int nIndex, LONG_PTR nValue )
{
	_Window_t *pWin;
	ULONG_PTR nOldValue;

	pWin = _FindWindow( hWnd );
	if( pWin==NULL || nIndex!=GCL_HCURSOR )
	{
		return 0;
	}

	nOldValue = (ULONG_PTR)pWin->hClassCursor;
	pWin->hClassCursor = (HCURSOR)nValue;

	return nOldValue;
}


//
// A window has no frame and no caption in this layer, so the frame sizes are 0.
//
int GetSystemMetrics( int nIndex )
{
	int nWidth, nHeight;
	SDL_Rect Usable;

	switch( nIndex )
	{
	case SM_CXSCREEN:
		return _GetDisplaySize( _Win.pWindow, &nWidth, &nHeight ) ? nWidth : 0;

	case SM_CYSCREEN:
		return _GetDisplaySize( _Win.pWindow, &nWidth, &nHeight ) ? nHeight : 0;

	case SM_CXFULLSCREEN:
		return SDL_GetDisplayUsableBounds( SDL_GetPrimaryDisplay(), &Usable ) ? Usable.w : 0;

	case SM_CYFULLSCREEN:
		return SDL_GetDisplayUsableBounds( SDL_GetPrimaryDisplay(), &Usable ) ? Usable.h : 0;

	case SM_CMONITORS:
		{
			int nDisplayCount = 0;
			SDL_free( SDL_GetDisplays( &nDisplayCount ) );
			return nDisplayCount;
		}
	}

	return 0;
}


//
//
//
BOOL SystemParametersInfoA( UINT nAction, UINT nParam, PVOID pParam, UINT nWinIni )
{
	switch( nAction )
	{
	case SPI_SETSCREENSAVEACTIVE:
		if( nParam )
		{
			SDL_EnableScreenSaver();
		}
		else
		{
			SDL_DisableScreenSaver();
		}
		break;

	case SPI_GETSCREENSAVEACTIVE:
		if( pParam )
		{
			*(BOOL *)pParam = SDL_ScreenSaverEnabled() ? TRUE : FALSE;
		}
		break;
	}

	return TRUE;
}


//
// The engine picks the game language from the low word of this value. macOS has no
// language per keyboard layout that matches Windows, so the first preferred language of
// the user decides.
//
HKL GetKeyboardLayout( DWORD nThread )
{
	SDL_Locale **ppLocales;
	WORD nLangID;
	u32 i;

	nLangID = _LANGID_ENGLISH_US;

	ppLocales = SDL_GetPreferredLocales( NULL );
	if( ppLocales && ppLocales[0] && ppLocales[0]->language )
	{
		for( i=0; i<sizeof(_aLangMap)/sizeof(_aLangMap[0]); i++ )
		{
			if( !SDL_strcasecmp( ppLocales[0]->language, _aLangMap[i].pszLanguage ) )
			{
				nLangID = _aLangMap[i].nLangID;
				break;
			}
		}
	}
	SDL_free( ppLocales );

	return (HKL)(ULONG_PTR)nLangID;
}


//
// Every cursor is the arrow of the system. The handle only tells SetCursor() to show a cursor.
//
HCURSOR LoadCursorA( HINSTANCE hInstance, LPCSTR pszName )
{
	return pszName ? (HCURSOR)pszName : (HCURSOR)IDC_ARROW;
}


//
//
//
HICON LoadIconA( HINSTANCE hInstance, LPCSTR pszName )
{
	return NULL;
}


//
//
//
HCURSOR SetCursor( HCURSOR hCursor )
{
	HCURSOR hOldCursor;

	hOldCursor = _hCurCursor;
	_hCurCursor = hCursor;
	_ApplyCursor();

	return hOldCursor;
}


//
//
//
HCURSOR GetCursor( void )
{
	return _hCurCursor;
}


//
//
//
int ShowCursor( BOOL bShow )
{
	_nShowCursorCount += bShow ? 1 : -1;
	_ApplyCursor();

	return _nShowCursorCount;
}


//
//
//
BOOL GetCursorPos( LPPOINT pPoint )
{
	float fX, fY;

	if( pPoint == NULL )
	{
		return FALSE;
	}

	SDL_GetGlobalMouseState( &fX, &fY );
	pPoint->x = (LONG)SDL_floorf( fX );
	pPoint->y = (LONG)SDL_floorf( fY );

	return TRUE;
}


//
// SDL sends a mouse motion event for a warp. The video module answers a mouse motion with
// a warp to the window centre, so a warp to the current position must not happen, or the
// two would repeat without end.
//
BOOL SetCursorPos( int nX, int nY )
{
	POINT CurPoint;

	GetCursorPos( &CurPoint );
	if( CurPoint.x==nX && CurPoint.y==nY )
	{
		return TRUE;
	}

	return SDL_WarpMouseGlobal( (float)nX, (float)nY ) ? TRUE : FALSE;
}


//
//
//
HWND SetCapture( HWND hWnd )
{
	HWND hOldCapture;

	hOldCapture = _hCaptureWnd;
	if( _FindWindow( hWnd ) )
	{
		_hCaptureWnd = hWnd;
		SDL_CaptureMouse( true );
	}

	return hOldCapture;
}


//
//
//
BOOL ReleaseCapture( void )
{
	_hCaptureWnd = NULL;
	SDL_CaptureMouse( false );

	return TRUE;
}


//
//
//
HWND GetCapture( void )
{
	return _hCaptureWnd;
}


//
//
//
BOOL RegisterRawInputDevices( PCRAWINPUTDEVICE pDevices, UINT nCount, UINT nSize )
{
	return FALSE;
}


//
//
//
UINT GetRawInputData( HRAWINPUT hRawInput, UINT nCommand, LPVOID pData, UINT *pnSize, UINT nHeaderSize )
{
	return (UINT)-1;
}


//
//
//
LRESULT DefWindowProcA( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam )
{
	_Window_t *pWin;

	pWin = _FindWindow( hWnd );
	if( pWin == NULL )
	{
		return 0;
	}

	switch( nMsg )
	{
	case WM_SETCURSOR:
		if( LOWORD(lParam) == HTCLIENT )
		{
			SetCursor( pWin->hClassCursor );
			return TRUE;
		}
		break;

	case WM_CLOSE:
		DestroyWindow( hWnd );
		break;
	}

	return 0;
}


//
//
//
LRESULT CallWindowProcA( WNDPROC pProc, HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam )
{
	if( pProc == NULL )
	{
		return 0;
	}

	return pProc( hWnd, nMsg, wParam, lParam );
}


//
//
//
LRESULT SendMessageA( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam )
{
	if( ma_dlg_IsWindow( hWnd ) )
	{
		return ma_dlg_SendMessage( hWnd, nMsg, wParam, lParam );
	}

	_Window_t *pWin;

	pWin = _FindWindow( hWnd );
	if( pWin==NULL || pWin->pFcnWndProc==NULL )
	{
		return 0;
	}

	return pWin->pFcnWndProc( hWnd, nMsg, wParam, lParam );
}


//
//
//
BOOL GetIconInfo( HICON hIcon, ICONINFO *pIconInfo )
{
	return FALSE;
}


//
//
//
int GetObjectA( HANDLE hObject, int nBytes, LPVOID pObject )
{
	return 0;
}


//
//
//
HDC GetDC( HWND hWnd )
{
	return NULL;
}


//
//
//
int ReleaseDC( HWND hWnd, HDC hDC )
{
	return 1;
}


//
//
//
HDC CreateCompatibleDC( HDC hDC )
{
	return NULL;
}


//
//
//
BOOL DeleteDC( HDC hDC )
{
	return TRUE;
}


//
//
//
HGDIOBJ SelectObject( HDC hDC, HGDIOBJ hObject )
{
	return NULL;
}


//
//
//
BOOL DeleteObject( HGDIOBJ hObject )
{
	return TRUE;
}


//
//
//
HGDIOBJ GetStockObject( int nObject )
{
	return NULL;
}


//
//
//
int GetDIBits( HDC hDC, HBITMAP hBitmap, UINT nStart, UINT nLines, LPVOID pBits, BITMAPINFO *pInfo, UINT nUsage )
{
	return 0;
}


//
// The message pump of the launcher: while its window is up, the dialog code
// of main_win.cpp drives it through this pump. Without the launcher these
// answer as if there were no messages, because nothing else in the process
// posts window messages.
//
BOOL GetMessageA( MSG *pMsg, HWND hWnd, int nMin, int nMax )
{
	return ma_dlg_GetMessage( pMsg, hWnd, nMin, nMax );
}

BOOL PeekMessageA( MSG *pMsg, HWND hWnd, int nMin, int nMax, UINT nRemove )
{
	return ma_dlg_PeekMessage( pMsg, hWnd, nMin, nMax, nRemove );
}

BOOL TranslateMessage( const MSG *pMsg )
{
	ma_dlg_TranslateMessage( pMsg );
	return TRUE;
}

LRESULT DispatchMessageA( const MSG *pMsg )
{
	ma_dlg_DispatchMessage( pMsg );
	return 0;
}

void PostQuitMessage( int nResult )
{
	ma_dlg_PostQuitMessage( nResult );
}

BOOL PostMessageA( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam )
{
	(void)hWnd;
	// The launcher only posts WM_CLOSE to itself.
	return ma_dlg_SendMessage( hWnd, nMsg, wParam, lParam ) != -1;
}

BOOL EnableWindow( HWND hWnd, BOOL bEnable )
{
	return ma_dlg_EnableWindow( hWnd, bEnable );
}

HWND GetDlgItem( HWND hDlg, int nID )
{
	return ma_dlg_GetDlgItem( hDlg, nID );
}

BOOL SetDlgItemTextA( HWND hDlg, int nID, LPCSTR pszText )
{
	return ma_dlg_SetDlgItemTextA( hDlg, nID, pszText );
}

int GetDlgItemTextA( HWND hDlg, int nID, LPSTR pszOut, int nOutLen )
{
	return ma_dlg_GetDlgItemTextA( hDlg, nID, pszOut, nOutLen );
}

LRESULT SendDlgItemMessageA( HWND hDlg, int nID, UINT nMsg, WPARAM wParam, LPARAM lParam )
{
	return ma_dlg_SendDlgItemMessageA( hDlg, nID, nMsg, wParam, lParam );
}

int GetWindowTextA( HWND hWnd, LPSTR pszOut, int nOutLen )
{
	return ma_dlg_GetWindowTextA( hWnd, pszOut, nOutLen );
}

int GetWindowTextLengthA( HWND hWnd )
{
	MSG msg = { 0 };
	return (int)ma_dlg_SendMessage( hWnd, WM_GETTEXTLENGTH, 0, 0 );
}

BOOL InvalidateRect( HWND hWnd, const RECT *pRect, BOOL bErase )
{
	(void)hWnd; (void)pRect; (void)bErase;
	return TRUE;
}

BOOL GetOpenFileNameA( LPOPENFILENAMEA pOfn )
{
	if( !ma_dlg_IsUp() )
	{
		return FALSE;
	}
	return ma_dlg_GetOpenFileNameA( pOfn );
}

//
// The result has the "key is down" bit only. The "pressed since the last call" bit of
// Windows is always 0.
//
SHORT GetAsyncKeyState( int nVirtualKey )
{
	return _IsVirtualKeyDown( nVirtualKey ) ? (SHORT)0x8000 : 0;
}


//
//
//
SHORT GetKeyState( int nVirtualKey )
{
	SHORT nState;
	SDL_Keymod nMod;

	nState = _IsVirtualKeyDown( nVirtualKey ) ? (SHORT)0x8000 : 0;

	if( GetFocus() )
	{
		nMod = SDL_GetModState();
		if( (nVirtualKey==VK_CAPITAL && (nMod & SDL_KMOD_CAPS)) ||
			(nVirtualKey==VK_NUMLOCK && (nMod & SDL_KMOD_NUM)) ||
			(nVirtualKey==VK_SCROLL && (nMod & SDL_KMOD_SCROLL)) )
		{
			nState |= 1;
		}
	}

	return nState;
}


//
// The checks run with nobody at the machine, so this function must never open a dialog.
//
int MessageBoxA( HWND hWnd, LPCSTR pszText, LPCSTR pszCaption, UINT nType )
{
	if( ma_dlg_IsUp() )
	{
		// The launcher shows a real modal message box.
		const SDL_MessageBoxButtonData aButtons[3] = {
			{ SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, ( nType & MB_YESNO ) ? IDYES : IDOK, ( nType & MB_YESNO ) ? "Yes" : "OK" },
			{ SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, ( nType & MB_YESNO ) ? IDNO : IDCANCEL, ( nType & MB_YESNO ) ? "No" : "Cancel" },
			{ 0, 0, NULL }
		};
		const SDL_MessageBoxData Data = {
			SDL_MESSAGEBOX_INFORMATION, NULL, pszCaption ? pszCaption : "Metal Arms",
			pszText ? pszText : "", ( nType & MB_YESNO ) ? 2 : 1, aButtons, NULL
		};
		int nButton = 0;
		SDL_ShowMessageBox( &Data, &nButton );
		return nButton ? nButton : IDOK;
	}
	fprintf( stderr, "[MessageBox] %s: %s\n", pszCaption ? pszCaption : "Error", pszText ? pszText : "" );
	fflush( stderr );

	return IDOK;
}


//////////////////////////////////////////////////////////////////////////////////////
// Static Functions:
//////////////////////////////////////////////////////////////////////////////////////

//
//
//
static _Window_t *_FindWindow( HWND hWnd )
{
	if( hWnd && _Win.pWindow && hWnd==(HWND)_Win.pWindow )
	{
		return &_Win;
	}

	return NULL;
}


//
//
//
static _Class_t *_FindClass( const char *pszName )
{
	u32 i;

	for( i=0; i<_nClassCount; i++ )
	{
		if( !SDL_strcmp( _aClasses[i].szName, pszName ) )
		{
			return &_aClasses[i];
		}
	}

	return NULL;
}


//
//
//
static void _NarrowString( char *pszDest, u32 nDestBytes, LPCWSTR pwszSrc )
{
	u32 i;

	for( i=0; i<(nDestBytes-1) && pwszSrc[i]; i++ )
	{
		pszDest[i] = (pwszSrc[i] < 0x80) ? (char)pwszSrc[i] : '?';
	}
	pszDest[i] = 0;
}


//
// A title of the game is in the Windows code page, and SDL takes UTF-8. A byte above 0x7f is
// read as a Latin-1 character, because Cocoa stops the program on a title that is not UTF-8.
//
static void _AnsiToUtf8( char *pszDest, u32 nDestBytes, LPCSTR pszSrc )
{
	u32 nLen;
	u8 nChar;

	nLen = 0;
	if( pszSrc )
	{
		for( ; *pszSrc && nLen<(nDestBytes-2); pszSrc++ )
		{
			nChar = (u8)*pszSrc;

			if( nChar < 0x80 )
			{
				pszDest[nLen++] = (char)nChar;
			}
			else
			{
				pszDest[nLen++] = (char)(0xc0 | (nChar >> 6));
				pszDest[nLen++] = (char)(0x80 | (nChar & 0x3f));
			}
		}
	}
	pszDest[nLen] = 0;
}


//
// Gives the size of the display that holds the window, or of the primary display when
// pWindow is NULL.
//
static BOOL _GetDisplaySize( SDL_Window *pWindow, int *pnWidth, int *pnHeight )
{
	SDL_DisplayID nDisplay;
	SDL_Rect Bounds;

	nDisplay = pWindow ? SDL_GetDisplayForWindow( pWindow ) : 0;
	if( nDisplay == 0 )
	{
		nDisplay = SDL_GetPrimaryDisplay();
	}

	if( !SDL_GetDisplayBounds( nDisplay, &Bounds ) )
	{
		return FALSE;
	}

	*pnWidth = Bounds.w;
	*pnHeight = Bounds.h;

	return TRUE;
}


//
//
//
static BOOL _IsFullscreenRequest( SDL_Window *pWindow, DWORD nStyle, int nWidth, int nHeight )
{
	int nDisplayWidth, nDisplayHeight;

	if( !(nStyle & WS_POPUP) || (nStyle & WS_CAPTION) )
	{
		return FALSE;
	}

	if( !_GetDisplaySize( pWindow, &nDisplayWidth, &nDisplayHeight ) )
	{
		return FALSE;
	}

	return nWidth==nDisplayWidth && nHeight==nDisplayHeight;
}


//
// The window has no SDL_WINDOW_HIGH_PIXEL_DENSITY flag, so that one unit of the window size
// is one pixel of the Direct3D back buffer.
//
static HWND _CreateWindow( DWORD nExStyle, const char *pszClassName, const char *pszUtf8Title, DWORD nStyle, int nX, int nY, int nWidth, int nHeight )
{
	_Class_t *pClass;
	SDL_PropertiesID nProps;
	SDL_Window *pWindow;
	BOOL bFullscreen;

	pClass = _FindClass( pszClassName );
	if( pClass == NULL )
	{
		DEVPRINTF( "user32: CreateWindow() does not know the class '%s'.\n", pszClassName );
		return NULL;
	}

	if( _Win.pWindow )
	{
		DEVPRINTF( "user32: CreateWindow() failed, because this layer supports one window and one exists.\n" );
		return NULL;
	}

	if( nWidth==CW_USEDEFAULT || nWidth<=0 || nHeight==CW_USEDEFAULT || nHeight<=0 )
	{
		nWidth = _DEFAULT_WINDOW_WIDTH;
		nHeight = _DEFAULT_WINDOW_HEIGHT;
	}

	bFullscreen = _IsFullscreenRequest( NULL, nStyle, nWidth, nHeight );

	nProps = SDL_CreateProperties();
	SDL_SetStringProperty( nProps, SDL_PROP_WINDOW_CREATE_TITLE_STRING, pszUtf8Title );
	SDL_SetNumberProperty( nProps, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, nWidth );
	SDL_SetNumberProperty( nProps, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, nHeight );
	if( nX!=CW_USEDEFAULT && nY!=CW_USEDEFAULT )
	{
		SDL_SetNumberProperty( nProps, SDL_PROP_WINDOW_CREATE_X_NUMBER, nX );
		SDL_SetNumberProperty( nProps, SDL_PROP_WINDOW_CREATE_Y_NUMBER, nY );
	}
	SDL_SetBooleanProperty( nProps, SDL_PROP_WINDOW_CREATE_VULKAN_BOOLEAN, true );
	SDL_SetBooleanProperty( nProps, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, !(nStyle & WS_VISIBLE) );
	SDL_SetBooleanProperty( nProps, SDL_PROP_WINDOW_CREATE_BORDERLESS_BOOLEAN, (nStyle & WS_CAPTION) != WS_CAPTION );
	SDL_SetBooleanProperty( nProps, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, (nStyle & WS_THICKFRAME) != 0 );
	SDL_SetBooleanProperty( nProps, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, bFullscreen ? true : false );
	SDL_SetBooleanProperty( nProps, SDL_PROP_WINDOW_CREATE_ALWAYS_ON_TOP_BOOLEAN, (nExStyle & WS_EX_TOPMOST) != 0 );

	pWindow = SDL_CreateWindowWithProperties( nProps );
	SDL_DestroyProperties( nProps );

	if( pWindow == NULL )
	{
		DEVPRINTF( "user32: SDL_CreateWindowWithProperties() failed: %s\n", SDL_GetError() );
		return NULL;
	}

	SDL_SyncWindow( pWindow );

	FANG_ZEROSTRUCT( _Win );
	_Win.pWindow = pWindow;
	_Win.pFcnWndProc = pClass->pFcnWndProc;
	_Win.hClassCursor = pClass->hCursor;
	_Win.nStyle = nStyle;
	_Win.nExStyle = nExStyle;
	_Win.bFullscreen = bFullscreen;

	return (HWND)pWindow;
}


//
//
//
static LRESULT _SendToWindow( UINT nMsg, WPARAM wParam, LPARAM lParam )
{
	if( _Win.pWindow==NULL || _Win.pFcnWndProc==NULL )
	{
		return 0;
	}

	return _Win.pFcnWndProc( (HWND)_Win.pWindow, nMsg, wParam, lParam );
}


//
//
//
static void _ApplyCursor( void )
{
	if( _hCurCursor && _nShowCursorCount>=0 )
	{
		SDL_ShowCursor();
	}
	else
	{
		SDL_HideCursor();
	}
}


//
//
//
static WPARAM _MouseKeyFlags( void )
{
	SDL_MouseButtonFlags nButtons;
	SDL_Keymod nMod;
	WPARAM nFlags;

	nButtons = SDL_GetMouseState( NULL, NULL );
	nMod = SDL_GetModState();
	nFlags = 0;

	if( nButtons & SDL_BUTTON_LMASK )
	{
		nFlags |= MK_LBUTTON;
	}
	if( nButtons & SDL_BUTTON_RMASK )
	{
		nFlags |= MK_RBUTTON;
	}
	if( nButtons & SDL_BUTTON_MMASK )
	{
		nFlags |= MK_MBUTTON;
	}
	if( nMod & SDL_KMOD_SHIFT )
	{
		nFlags |= MK_SHIFT;
	}
	if( nMod & SDL_KMOD_CTRL )
	{
		nFlags |= MK_CONTROL;
	}

	return nFlags;
}


//
// Calls the window procedure with the Windows messages that match one SDL event.
//
// WM_NCACTIVATE is not sent for a focus change. _WndProc() of fdx8vid.cpp would mark the
// window as minimized on it, and the game would then stop drawing while another window
// has the focus.
//
static void _HandleEvent( const SDL_Event *pEvent )
{
	HWND hWnd;
	UINT nMsg;
	int nWidth, nHeight;
	POINT Point;

	if( _Win.pWindow == NULL )
	{
		return;
	}

	hWnd = (HWND)_Win.pWindow;

	if( pEvent->type == SDL_EVENT_QUIT )
	{
		_SendToWindow( WM_CLOSE, 0, 0 );
		return;
	}

	if( pEvent->type>=SDL_EVENT_WINDOW_FIRST && pEvent->type<=SDL_EVENT_WINDOW_LAST )
	{
		if( pEvent->window.windowID != SDL_GetWindowID( _Win.pWindow ) )
		{
			return;
		}

		switch( pEvent->type )
		{
		case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
			_SendToWindow( WM_CLOSE, 0, 0 );
			break;

		case SDL_EVENT_WINDOW_FOCUS_GAINED:
			_SendToWindow( WM_SETFOCUS, 0, 0 );
			break;

		case SDL_EVENT_WINDOW_FOCUS_LOST:
			_SendToWindow( WM_KILLFOCUS, 0, 0 );
			break;

		case SDL_EVENT_WINDOW_MINIMIZED:
			_SendToWindow( WM_SIZE, SIZE_MINIMIZED, 0 );
			break;

		case SDL_EVENT_WINDOW_MAXIMIZED:
		case SDL_EVENT_WINDOW_RESTORED:
		case SDL_EVENT_WINDOW_RESIZED:
			if( SDL_GetWindowFlags( _Win.pWindow ) & SDL_WINDOW_MINIMIZED )
			{
				break;
			}
			SDL_GetWindowSize( _Win.pWindow, &nWidth, &nHeight );
			_SendToWindow( WM_SIZE, (pEvent->type==SDL_EVENT_WINDOW_MAXIMIZED) ? SIZE_MAXIMIZED : SIZE_RESTORED, MAKELPARAM( nWidth, nHeight ) );
			break;

		case SDL_EVENT_WINDOW_SHOWN:
			_SendToWindow( WM_SHOWWINDOW, TRUE, 0 );
			break;

		case SDL_EVENT_WINDOW_HIDDEN:
			_SendToWindow( WM_SHOWWINDOW, FALSE, 0 );
			break;
		}

		return;
	}

	switch( pEvent->type )
	{
	case SDL_EVENT_MOUSE_MOTION:
		if( pEvent->motion.windowID != SDL_GetWindowID( _Win.pWindow ) )
		{
			break;
		}
		// Windows asks the window for its cursor before each mouse message. The video module hides the cursor in its answer.
		_SendToWindow( WM_SETCURSOR, (WPARAM)hWnd, MAKELPARAM( HTCLIENT, WM_MOUSEMOVE ) );
		_SendToWindow( WM_MOUSEMOVE, _MouseKeyFlags(), MAKELPARAM( (int)pEvent->motion.x, (int)pEvent->motion.y ) );
		break;

	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP:
		if( pEvent->button.windowID != SDL_GetWindowID( _Win.pWindow ) )
		{
			break;
		}

		switch( pEvent->button.button )
		{
		case SDL_BUTTON_LEFT:
			nMsg = pEvent->button.down ? WM_LBUTTONDOWN : WM_LBUTTONUP;
			break;

		case SDL_BUTTON_RIGHT:
			nMsg = pEvent->button.down ? WM_RBUTTONDOWN : WM_RBUTTONUP;
			break;

		case SDL_BUTTON_MIDDLE:
			nMsg = pEvent->button.down ? WM_MBUTTONDOWN : WM_MBUTTONUP;
			break;

		default:
			return;
		}

		_SendToWindow( WM_SETCURSOR, (WPARAM)hWnd, MAKELPARAM( HTCLIENT, nMsg ) );
		_SendToWindow( nMsg, _MouseKeyFlags(), MAKELPARAM( (int)pEvent->button.x, (int)pEvent->button.y ) );
		break;

	case SDL_EVENT_MOUSE_WHEEL:
		// SDL 3.4 reports the wheel in whole clicks (integer_y); older SDL gives
		// only the float y, whose sign and rounding are good enough here.
#if SDL_VERSION_ATLEAST(3,4,0)
		if( pEvent->wheel.windowID!=SDL_GetWindowID( _Win.pWindow ) || pEvent->wheel.integer_y==0 )
#else
		if( pEvent->wheel.windowID!=SDL_GetWindowID( _Win.pWindow ) || (LONG)pEvent->wheel.y==0 )
#endif
		{
			break;
		}

		// As on Windows, the wheel message holds screen coordinates, and a positive value is a turn away from the user.
		Point.x = (LONG)pEvent->wheel.mouse_x;
		Point.y = (LONG)pEvent->wheel.mouse_y;
		ClientToScreen( hWnd, &Point );
#if SDL_VERSION_ATLEAST(3,4,0)
		nHeight = pEvent->wheel.integer_y * WHEEL_DELTA;
#else
		nHeight = (LONG)pEvent->wheel.y * WHEEL_DELTA;
#endif
		if( pEvent->wheel.direction == SDL_MOUSEWHEEL_FLIPPED )
		{
			nHeight = -nHeight;
		}
		_SendToWindow( WM_MOUSEWHEEL, MAKEWPARAM( _MouseKeyFlags(), nHeight ), MAKELPARAM( Point.x, Point.y ) );
		break;
	}
}


//
//
//
static BOOL _IsScancodeDown( SDL_Scancode nScancode )
{
	const bool *pabKeys;
	int nKeyCount;

	pabKeys = SDL_GetKeyboardState( &nKeyCount );

	return nScancode!=SDL_SCANCODE_UNKNOWN && (int)nScancode<nKeyCount && pabKeys[nScancode];
}


//
// A letter or a digit is the key that makes this character in the keyboard layout of the
// user, as on Windows. The other keys are keys at a fixed place on the keyboard.
//
static SDL_Scancode _VirtualKeyToScancode( int nVirtualKey )
{
	SDL_Scancode nScancode;

	if( nVirtualKey>='A' && nVirtualKey<='Z' )
	{
		nScancode = SDL_GetScancodeFromKey( (SDL_Keycode)(nVirtualKey - 'A' + 'a'), NULL );
		return (nScancode != SDL_SCANCODE_UNKNOWN) ? nScancode : (SDL_Scancode)(SDL_SCANCODE_A + (nVirtualKey - 'A'));
	}

	if( nVirtualKey>='0' && nVirtualKey<='9' )
	{
		nScancode = SDL_GetScancodeFromKey( (SDL_Keycode)nVirtualKey, NULL );
		if( nScancode != SDL_SCANCODE_UNKNOWN )
		{
			return nScancode;
		}
		return (nVirtualKey == '0') ? SDL_SCANCODE_0 : (SDL_Scancode)(SDL_SCANCODE_1 + (nVirtualKey - '1'));
	}

	if( nVirtualKey>=VK_F1 && nVirtualKey<=VK_F12 )
	{
		return (SDL_Scancode)(SDL_SCANCODE_F1 + (nVirtualKey - VK_F1));
	}

	if( nVirtualKey>=VK_NUMPAD1 && nVirtualKey<=VK_NUMPAD9 )
	{
		return (SDL_Scancode)(SDL_SCANCODE_KP_1 + (nVirtualKey - VK_NUMPAD1));
	}

	switch( nVirtualKey )
	{
	case VK_BACK:		return SDL_SCANCODE_BACKSPACE;
	case VK_TAB:		return SDL_SCANCODE_TAB;
	case VK_RETURN:		return SDL_SCANCODE_RETURN;
	case VK_PAUSE:		return SDL_SCANCODE_PAUSE;
	case VK_CAPITAL:	return SDL_SCANCODE_CAPSLOCK;
	case VK_ESCAPE:		return SDL_SCANCODE_ESCAPE;
	case VK_SPACE:		return SDL_SCANCODE_SPACE;
	case VK_PRIOR:		return SDL_SCANCODE_PAGEUP;
	case VK_NEXT:		return SDL_SCANCODE_PAGEDOWN;
	case VK_END:		return SDL_SCANCODE_END;
	case VK_HOME:		return SDL_SCANCODE_HOME;
	case VK_LEFT:		return SDL_SCANCODE_LEFT;
	case VK_UP:			return SDL_SCANCODE_UP;
	case VK_RIGHT:		return SDL_SCANCODE_RIGHT;
	case VK_DOWN:		return SDL_SCANCODE_DOWN;
	case VK_SNAPSHOT:	return SDL_SCANCODE_PRINTSCREEN;
	case VK_INSERT:		return SDL_SCANCODE_INSERT;
	case VK_DELETE:		return SDL_SCANCODE_DELETE;
	case VK_NUMPAD0:	return SDL_SCANCODE_KP_0;
	case VK_MULTIPLY:	return SDL_SCANCODE_KP_MULTIPLY;
	case VK_ADD:		return SDL_SCANCODE_KP_PLUS;
	case VK_SUBTRACT:	return SDL_SCANCODE_KP_MINUS;
	case VK_DECIMAL:	return SDL_SCANCODE_KP_PERIOD;
	case VK_DIVIDE:		return SDL_SCANCODE_KP_DIVIDE;
	case VK_NUMLOCK:	return SDL_SCANCODE_NUMLOCKCLEAR;
	case VK_SCROLL:		return SDL_SCANCODE_SCROLLLOCK;
	case VK_LSHIFT:		return SDL_SCANCODE_LSHIFT;
	case VK_RSHIFT:		return SDL_SCANCODE_RSHIFT;
	case VK_LCONTROL:	return SDL_SCANCODE_LCTRL;
	case VK_RCONTROL:	return SDL_SCANCODE_RCTRL;
	case VK_LMENU:		return SDL_SCANCODE_LALT;
	case VK_RMENU:		return SDL_SCANCODE_RALT;
	case VK_OEM_1:		return SDL_SCANCODE_SEMICOLON;
	case VK_OEM_PLUS:	return SDL_SCANCODE_EQUALS;
	case VK_OEM_COMMA:	return SDL_SCANCODE_COMMA;
	case VK_OEM_MINUS:	return SDL_SCANCODE_MINUS;
	case VK_OEM_PERIOD:	return SDL_SCANCODE_PERIOD;
	case VK_OEM_2:		return SDL_SCANCODE_SLASH;
	case VK_OEM_3:		return SDL_SCANCODE_GRAVE;
	case VK_OEM_4:		return SDL_SCANCODE_LEFTBRACKET;
	case VK_OEM_5:		return SDL_SCANCODE_BACKSLASH;
	case VK_OEM_6:		return SDL_SCANCODE_RIGHTBRACKET;
	case VK_OEM_7:		return SDL_SCANCODE_APOSTROPHE;
	}

	return SDL_SCANCODE_UNKNOWN;
}


//
// Windows reads the keys of the whole system. This function answers only while the game
// window has the keyboard focus, so that a key typed in another program does not reach the game.
//
static BOOL _IsVirtualKeyDown( int nVirtualKey )
{
	if( GetFocus() == NULL )
	{
		return FALSE;
	}

	switch( nVirtualKey )
	{
	case VK_LBUTTON:
		return (SDL_GetMouseState( NULL, NULL ) & SDL_BUTTON_LMASK) != 0;

	case VK_RBUTTON:
		return (SDL_GetMouseState( NULL, NULL ) & SDL_BUTTON_RMASK) != 0;

	case VK_MBUTTON:
		return (SDL_GetMouseState( NULL, NULL ) & SDL_BUTTON_MMASK) != 0;

	case VK_SHIFT:
		return _IsScancodeDown( SDL_SCANCODE_LSHIFT ) || _IsScancodeDown( SDL_SCANCODE_RSHIFT );

	case VK_CONTROL:
		return _IsScancodeDown( SDL_SCANCODE_LCTRL ) || _IsScancodeDown( SDL_SCANCODE_RCTRL );

	case VK_MENU:
		return _IsScancodeDown( SDL_SCANCODE_LALT ) || _IsScancodeDown( SDL_SCANCODE_RALT );
	}

	return _IsScancodeDown( _VirtualKeyToScancode( nVirtualKey ) );
}
