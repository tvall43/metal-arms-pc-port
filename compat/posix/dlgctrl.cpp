// The launcher window: a small Win32 common-control subset on SDL3.
//
// The launch dialog of main_win.cpp builds itself from CreateWindowExA child
// controls (STATIC, BUTTON, EDIT, COMBOBOX), routes BN_CLICKED and
// CBN_SELCHANGE through WM_COMMAND, and runs a GetMessage loop of its own.
// This module implements that whole surface on SDL3: the controls, their
// rendering, the mouse and keyboard translation and the message queue.
//
// The game window of user32_sdl.cpp does not exist while the launcher runs,
// so the launcher owns its own SDL window. Its HWNDs are encoded tokens: the
// top level window is _DLG_HWND, a control is _CTL_HWND | its index.
#include <windows.h>
#include "winuser.h"
#include "dlgctrl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

//////////////////////////////////////////////////////////////////////////////////////
// Constants:
//////////////////////////////////////////////////////////////////////////////////////

// Control messages and notification codes.
#define _WM_SETTEXT			0x000C
#define _WM_GETTEXT			0x000D
#define _WM_GETTEXTLENGTH	0x000E
#define _BM_GETCHECK		0x00F0
#define _BM_SETCHECK		0x00F1
#define _CB_GETCURSEL		0x0147
#define _CB_ADDSTRING		0x0143
#define _CB_RESETCONTENT	0x014B
#define _CB_SETCURSEL		0x014E
#define _BST_UNCHECKED		0
#define _BST_CHECKED		1
#define _BN_CLICKED			0
#define _CBN_SELCHANGE		1

// Window handles of this layer: the top level window and one token per control.
#define _DLG_HWND			((HWND)0x0D1F0001)
#define _CTL_HWND			((HWND)0x0D200000)
#define _CTL_OF( hwnd )		((int)((ULONG_PTR)(hwnd) & 0xFFFF))

#define _MAX_CONTROLS		48
#define _MAX_TEXT			512
#define _MAX_COMBO_ITEMS	64

// The launcher text renders at 1.5x the fixed debug font. SDL 3.2 knows no
// size query, so the width of a string is its character count times the cell.
#define _TEXT_SCALE			1.5f
#define _CHAR_WIDTH			SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE
#define _CHAR_HEIGHT		SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE + 7

//////////////////////////////////////////////////////////////////////////////////////
// Types:
//////////////////////////////////////////////////////////////////////////////////////

typedef struct _Ctl_t {
	int nID;
	char szClass[12];			// "STATIC", "BUTTON", "EDIT", "COMBOBOX"
	DWORD nStyle;
	int nX, nY, nW, nH;
	char szText[_MAX_TEXT];
	BOOL bEnabled, bChecked;
	BOOL bVisible;
	BOOL bPressed;				// push button pressed while the mouse is down on it
	// Combobox state:
	char *aszItems[_MAX_COMBO_ITEMS];
	int nItemCount;
	int nSel;
	// Edit state:
	int nCaret;
} _Ctl_t;

typedef struct {
	SDL_Window *pWindow;
	SDL_Renderer *pRenderer;
	WNDPROC pFcnProc;
	char szTitle[128];
	int nW, nH;
	BOOL bUp;
	BOOL bTextInput;
	_Ctl_t aCtl[_MAX_CONTROLS];
	int nCtlCount;
	int nFocus;					// index of the focused control, -1 none
	int nCapture;				// index of the pressed control, -1 none
	int nPopupCtl;				// index of the open combobox, -1 none
	int nPopupItem;				// hovered item of the open popup
} _Launcher_t;

static _Launcher_t _Launcher;

//////////////////////////////////////////////////////////////////////////////////////
// Control helpers:
//////////////////////////////////////////////////////////////////////////////////////

static _Ctl_t *_CtlOf( HWND hwnd ) {
	int nIndex = _CTL_OF( hwnd );
	if( hwnd == _DLG_HWND || nIndex < 0 || nIndex >= _MAX_CONTROLS || !_Launcher.bUp ) {
		return NULL;
	}
	return &_Launcher.aCtl[nIndex];
}

static HWND _CtlHwnd( int nIndex ) {
	return (HWND)( (ULONG_PTR)_CTL_HWND | (ULONG_PTR)nIndex );
}

static _Ctl_t *_CtlById( int nID ) {
	int i;
	for( i=0; i<_Launcher.nCtlCount; i++ ) {
		if( _Launcher.aCtl[i].nID == nID ) {
			return &_Launcher.aCtl[i];
		}
	}
	return NULL;
}

static _Ctl_t *_CtlAt( int nX, int nY ) {
	int i;
	for( i=_Launcher.nCtlCount-1; i>=0; i-- ) {
		_Ctl_t *pCtl = &_Launcher.aCtl[i];
		if( !pCtl->bVisible ) {
			continue;
		}
		if( nX >= pCtl->nX && nX < pCtl->nX + pCtl->nW && nY >= pCtl->nY && nY < pCtl->nY + pCtl->nH ) {
			return pCtl;
		}
	}
	return NULL;
}

//////////////////////////////////////////////////////////////////////////////////////
// Rendering:
//////////////////////////////////////////////////////////////////////////////////////

// The debug font is 8 pixels wide, which is small for a settings dialog, so
// the text renders at a scale. The scale wraps the one call: the geometry of
// the controls stays in the 1:1 space of the window, or the content would
// outgrow the window and the hit test would miss every visible control.
static void _PaintText( SDL_Renderer *pRenderer, const char *pszText, float fX, float fY, BOOL bEnabled ) {
	if( bEnabled ) {
		SDL_SetRenderDrawColor( pRenderer, 0, 0, 0, 255 );
	} else {
		SDL_SetRenderDrawColor( pRenderer, 0x9A, 0x9A, 0x9A, 255 );
	}
	SDL_SetRenderScale( pRenderer, _TEXT_SCALE, _TEXT_SCALE );
	SDL_RenderDebugText( pRenderer, fX / _TEXT_SCALE, fY / _TEXT_SCALE, pszText );
	SDL_SetRenderScale( pRenderer, 1.0f, 1.0f );
}

static void _PaintFrame( SDL_Renderer *pRenderer, const SDL_FRect *pRect, BOOL bRaised ) {
	// A classic two pixel edge: light top-left, dark bottom-right for raised.
	if( bRaised ) {
		SDL_SetRenderDrawColor( pRenderer, 255, 255, 255, 255 );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y, pRect->w, 1 } );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y, 1, pRect->h } );
		SDL_SetRenderDrawColor( pRenderer, 0x7A, 0x7A, 0x7A, 255 );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y + pRect->h - 1, pRect->w, 1 } );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x + pRect->w - 1, pRect->y, 1, pRect->h } );
	} else {
		SDL_SetRenderDrawColor( pRenderer, 0x7A, 0x7A, 0x7A, 255 );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y, pRect->w, 1 } );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y, 1, pRect->h } );
		SDL_SetRenderDrawColor( pRenderer, 255, 255, 255, 255 );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y + pRect->h - 1, pRect->w, 1 } );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x + pRect->w - 1, pRect->y, 1, pRect->h } );
	}
}

static void _PaintCtl( _Ctl_t *pCtl, int nIndex ) {
	SDL_Renderer *pRenderer = _Launcher.pRenderer;
	SDL_FRect Rect = { (float)pCtl->nX, (float)pCtl->nY, (float)pCtl->nW, (float)pCtl->nH };

	if( strcmp( pCtl->szClass, "STATIC" ) == 0 ) {
		_PaintText( pRenderer, pCtl->szText, Rect.x, Rect.y + 4, pCtl->bEnabled );
		return;
	}

	if( strcmp( pCtl->szClass, "BUTTON" ) == 0 && ( pCtl->nStyle & BS_AUTOCHECKBOX ) ) {
		SDL_SetRenderDrawColor( pRenderer, 255, 255, 255, 255 );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ Rect.x, Rect.y + 3, 14, 14 } );
		_PaintFrame( pRenderer, &(SDL_FRect){ Rect.x, Rect.y + 3, 15, 15 }, FALSE );
		if( pCtl->bChecked ) {
			SDL_SetRenderDrawColor( pRenderer, 0, 0, 0, 255 );
			SDL_RenderLine( pRenderer, Rect.x + 3, Rect.y + 9, Rect.x + 6, Rect.y + 13 );
			SDL_RenderLine( pRenderer, Rect.x + 6, Rect.y + 13, Rect.x + 12, Rect.y + 4 );
		}
		_PaintText( pRenderer, pCtl->szText, Rect.x + 22, Rect.y + 6, pCtl->bEnabled );
		return;
	}

	if( strcmp( pCtl->szClass, "BUTTON" ) == 0 ) {
		Uint8 nFace = pCtl->bEnabled ? 0xE9 : 0xF5;
		SDL_SetRenderDrawColor( pRenderer, nFace, nFace, nFace, 255 );
		SDL_RenderFillRect( pRenderer, &Rect );
		_PaintFrame( pRenderer, &Rect, !pCtl->bPressed );
		if( pCtl->bPressed ) {
			Rect.x += 1;
		}
		_PaintText( pRenderer, pCtl->szText,
			Rect.x + ( Rect.w - strlen( pCtl->szText ) * _CHAR_WIDTH * _TEXT_SCALE ) * 0.5f,
			Rect.y + ( Rect.h - _CHAR_HEIGHT ) * 0.5f + 4, pCtl->bEnabled );
		return;
	}

	if( strcmp( pCtl->szClass, "EDIT" ) == 0 ) {
		SDL_SetRenderDrawColor( pRenderer, 255, 255, 255, 255 );
		SDL_RenderFillRect( pRenderer, &Rect );
		_PaintFrame( pRenderer, &Rect, FALSE );
		_PaintText( pRenderer, pCtl->szText, Rect.x + 4, Rect.y + 6, pCtl->bEnabled );
		if( _Launcher.nFocus == nIndex && _Launcher.bTextInput ) {
			SDL_SetRenderDrawColor( pRenderer, 0, 0, 0, 255 );
			SDL_RenderFillRect( pRenderer, &(SDL_FRect){
				Rect.x + 4 + pCtl->nCaret * _CHAR_WIDTH * _TEXT_SCALE, Rect.y + 4, 1.5f, 15 } );
		}
		return;
	}

	if( strcmp( pCtl->szClass, "COMBOBOX" ) == 0 ) {
		SDL_SetRenderDrawColor( pRenderer, 255, 255, 255, 255 );
		SDL_RenderFillRect( pRenderer, &Rect );
		_PaintFrame( pRenderer, &Rect, FALSE );
		const char *pszSel = ( pCtl->nSel >= 0 && pCtl->nSel < pCtl->nItemCount ) ? pCtl->aszItems[pCtl->nSel] : "";
		_PaintText( pRenderer, pszSel, Rect.x + 4, Rect.y + 6, TRUE );
		SDL_SetRenderDrawColor( pRenderer, 0, 0, 0, 255 );
		float fX = Rect.x + Rect.w - 14;
		float fY = Rect.y + Rect.h * 0.5f;
		SDL_RenderLine( pRenderer, fX, fY - 2, fX + 4, fY - 2 );
		SDL_RenderLine( pRenderer, fX + 4, fY - 2, fX + 8, fY - 2 );
		SDL_RenderLine( pRenderer, fX, fY - 2, fX + 4, fY + 3 );
		SDL_RenderLine( pRenderer, fX + 8, fY - 2, fX + 4, fY + 3 );
	}
}

static void _Paint( void ) {
	SDL_Renderer *pRenderer = _Launcher.pRenderer;
	int i;

	if( !pRenderer ) {
		return;
	}
	SDL_SetRenderDrawColor( pRenderer, 0xF0, 0xF0, 0xF0, 255 );
	SDL_RenderClear( pRenderer );

	for( i=0; i<_Launcher.nCtlCount; i++ ) {
		if( _Launcher.aCtl[i].bVisible ) {
			_PaintCtl( &_Launcher.aCtl[i], i );
		}
	}

	// The open popup of a combobox draws over the controls below it.
	if( _Launcher.nPopupCtl >= 0 ) {
		_Ctl_t *pCtl = &_Launcher.aCtl[_Launcher.nPopupCtl];
		SDL_FRect Popup = { (float)pCtl->nX, (float)pCtl->nY + pCtl->nH, (float)pCtl->nW, (float)pCtl->nItemCount * 18 + 4 };
		SDL_SetRenderDrawColor( pRenderer, 255, 255, 255, 255 );
		SDL_RenderFillRect( pRenderer, &Popup );
		_PaintFrame( pRenderer, &Popup, FALSE );
		for( i=0; i<pCtl->nItemCount; i++ ) {
			BOOL bHover = ( i == _Launcher.nPopupItem );
			if( bHover ) {
				SDL_SetRenderDrawColor( pRenderer, 0x00, 0x50, 0xA0, 255 );
				SDL_RenderFillRect( pRenderer, &(SDL_FRect){ Popup.x + 2, Popup.y + 2 + i * 18, Popup.w - 4, 17 } );
			}
			_PaintText( pRenderer, pCtl->aszItems[i], Popup.x + 6, Popup.y + 6 + i * 18, !bHover );
		}
	}
	SDL_RenderPresent( pRenderer );
}

//////////////////////////////////////////////////////////////////////////////////////
// Notifications:
//////////////////////////////////////////////////////////////////////////////////////

static void _LauncherProc( UINT nMsg, WPARAM wParam, LPARAM lParam ) {
	if( _Launcher.pFcnProc ) {
		_Launcher.pFcnProc( _DLG_HWND, nMsg, wParam, lParam );
	}
	_Paint();
}

static void _Notify( _Ctl_t *pCtl, int nNotify ) {
	_LauncherProc( WM_COMMAND, MAKELPARAM( pCtl->nID, nNotify ), (LPARAM)_CtlHwnd( (int)( pCtl - _Launcher.aCtl ) ) );
}

//////////////////////////////////////////////////////////////////////////////////////
// Mouse and keyboard:
//////////////////////////////////////////////////////////////////////////////////////

static void _CtlMouse( int nX, int nY, BOOL bDown ) {
	if( bDown ) {
		// A click anywhere closes an open popup. A click on the popup selects.
		if( _Launcher.nPopupCtl >= 0 ) {
			_Ctl_t *pPopup = &_Launcher.aCtl[_Launcher.nPopupCtl];
			SDL_FRect Popup = { (float)pPopup->nX, (float)pPopup->nY + pPopup->nH, (float)pPopup->nW, (float)pPopup->nItemCount * 18 + 4 };
			int nItem = -1;
			if( nX >= Popup.x && nX < Popup.x + Popup.w && nY >= Popup.y && nY < Popup.y + Popup.h ) {
				nItem = (int)( ( nY - Popup.y - 2 ) / 18 );
				if( nItem < 0 || nItem >= pPopup->nItemCount ) {
					nItem = -1;
				}
			}
			_Launcher.nPopupCtl = -1;
			_Paint();
			if( nItem >= 0 && nItem != pPopup->nSel ) {
				pPopup->nSel = nItem;
				_Notify( pPopup, _CBN_SELCHANGE );
			}
			return;
		}

		_Ctl_t *pCtl = _CtlAt( nX, nY );
		_Launcher.nFocus = pCtl ? (int)( pCtl - _Launcher.aCtl ) : -1;
		if( pCtl && pCtl->bEnabled && strcmp( pCtl->szClass, "EDIT" ) == 0 ) {
			pCtl->nCaret = (int)strlen( pCtl->szText );
			if( !_Launcher.bTextInput ) {
				SDL_StartTextInput( _Launcher.pWindow );
				_Launcher.bTextInput = TRUE;
			}
		}
		if( pCtl && pCtl->bEnabled && strcmp( pCtl->szClass, "BUTTON" ) == 0 && !( pCtl->nStyle & BS_AUTOCHECKBOX ) ) {
			pCtl->bPressed = TRUE;
			_Launcher.nCapture = (int)( pCtl - _Launcher.aCtl );
			_Paint();
		}
		return;
	}

	int nCapture = _Launcher.nCapture;
	_Launcher.nCapture = -1;
	if( nCapture >= 0 ) {
		_Ctl_t *pPressed = &_Launcher.aCtl[nCapture];
		pPressed->bPressed = FALSE;
		_Ctl_t *pCtl = _CtlAt( nX, nY );
		if( pCtl == pPressed && pCtl->bEnabled ) {
			if( pCtl->nStyle & BS_AUTOCHECKBOX ) {
				pCtl->bChecked = !pCtl->bChecked;
			}
			_Notify( pCtl, _BN_CLICKED );
		}
		_Paint();
	}
}

static void _CtlKey( int nKey ) {
	if( _Launcher.nFocus < 0 ) {
		return;
	}
	_Ctl_t *pCtl = &_Launcher.aCtl[_Launcher.nFocus];
	if( strcmp( pCtl->szClass, "EDIT" ) != 0 || !pCtl->bEnabled ) {
		return;
	}
	if( nKey == SDLK_BACKSPACE && pCtl->nCaret > 0 ) {
		memmove( pCtl->szText + pCtl->nCaret - 1, pCtl->szText + pCtl->nCaret, strlen( pCtl->szText ) - pCtl->nCaret + 1 );
		pCtl->nCaret--;
	} else if( nKey == SDLK_LEFT && pCtl->nCaret > 0 ) {
		pCtl->nCaret--;
	} else if( nKey == SDLK_RIGHT && pCtl->nCaret < (int)strlen( pCtl->szText ) ) {
		pCtl->nCaret++;
	} else if( nKey == SDLK_DELETE && pCtl->nCaret < (int)strlen( pCtl->szText ) ) {
		memmove( pCtl->szText + pCtl->nCaret, pCtl->szText + pCtl->nCaret + 1, strlen( pCtl->szText ) - pCtl->nCaret );
	} else if( nKey == SDLK_END ) {
		pCtl->nCaret = (int)strlen( pCtl->szText );
	} else if( nKey == SDLK_HOME ) {
		pCtl->nCaret = 0;
	}
}

//////////////////////////////////////////////////////////////////////////////////////
// The message queue between SDL and GetMessage:
//////////////////////////////////////////////////////////////////////////////////////

typedef struct _QueuedMsg_t {
	HWND hwnd;
	UINT message;
	WPARAM wParam;
	LPARAM lParam;
} _QueuedMsg_t;

#define _MSG_QUEUE_MAX 64
static _QueuedMsg_t _aMsgQueue[_MSG_QUEUE_MAX];
static int _nMsgQueueCount;

static void _QueueMsg( HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam ) {
	if( _nMsgQueueCount < _MSG_QUEUE_MAX ) {
		_aMsgQueue[_nMsgQueueCount].hwnd = hwnd;
		_aMsgQueue[_nMsgQueueCount].message = message;
		_aMsgQueue[_nMsgQueueCount].wParam = wParam;
		_aMsgQueue[_nMsgQueueCount].lParam = lParam;
		_nMsgQueueCount++;
	}
}

// The event hook: user32_sdl.cpp forwards every SDL event here while the
// launcher is up, before its own game window would handle them.
void ma_dlg_HandleEvent( const SDL_Event *pEvent ) {
	switch( pEvent->type ) {
	case SDL_EVENT_QUIT:
		_QueueMsg( _DLG_HWND, WM_CLOSE, 0, 0 );
		return;

	case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
		if( _Launcher.pWindow && pEvent->window.windowID == SDL_GetWindowID( _Launcher.pWindow ) ) {
			_QueueMsg( _DLG_HWND, WM_CLOSE, 0, 0 );
		}
		return;

	case SDL_EVENT_WINDOW_RESIZED:
		if( _Launcher.pWindow && pEvent->window.windowID == SDL_GetWindowID( _Launcher.pWindow ) ) {
			SDL_GetWindowSize( _Launcher.pWindow, &_Launcher.nW, &_Launcher.nH );
			_Paint();
		}
		return;

	case SDL_EVENT_MOUSE_BUTTON_DOWN:
		if( _Launcher.pWindow && pEvent->button.windowID == SDL_GetWindowID( _Launcher.pWindow ) && pEvent->button.button == SDL_BUTTON_LEFT ) {
			_CtlMouse( (int)pEvent->button.x, (int)pEvent->button.y, TRUE );
		}
		return;

	case SDL_EVENT_MOUSE_BUTTON_UP:
		if( _Launcher.pWindow && pEvent->button.windowID == SDL_GetWindowID( _Launcher.pWindow ) && pEvent->button.button == SDL_BUTTON_LEFT ) {
			_CtlMouse( (int)pEvent->button.x, (int)pEvent->button.y, FALSE );
		}
		return;

	case SDL_EVENT_MOUSE_MOTION:
		if( _Launcher.pWindow && pEvent->motion.windowID == SDL_GetWindowID( _Launcher.pWindow ) && _Launcher.nPopupCtl >= 0 ) {
			// The hover of the open popup list.
			_Ctl_t *pPopup = &_Launcher.aCtl[_Launcher.nPopupCtl];
			float fY = (float)pEvent->motion.y - ( pPopup->nY + pPopup->nH + 2 );
			int nItem = (int)( fY / 18 );
			if( nItem != _Launcher.nPopupItem && nItem >= 0 && nItem < pPopup->nItemCount ) {
				_Launcher.nPopupItem = nItem;
				_Paint();
			}
		}
		return;

	case SDL_EVENT_KEY_DOWN:
		if( pEvent->key.repeat ) {
			return;
		}
		switch( pEvent->key.key ) {
		case SDLK_ESCAPE:
			_QueueMsg( _DLG_HWND, WM_COMMAND, MAKEWPARAM( IDCANCEL, 0 ), 0 );
			return;
		case SDLK_RETURN:
		case SDLK_KP_ENTER:
			_QueueMsg( _DLG_HWND, WM_COMMAND, MAKEWPARAM( IDOK, 0 ), 0 );
			return;
		case SDLK_BACKSPACE:
		case SDLK_LEFT:
		case SDLK_RIGHT:
		case SDLK_DELETE:
		case SDLK_HOME:
		case SDLK_END:
			_CtlKey( (int)pEvent->key.key );
			return;
		}
		return;

	case SDL_EVENT_TEXT_INPUT:
		if( _Launcher.nFocus >= 0 && strcmp( _Launcher.aCtl[_Launcher.nFocus].szClass, "EDIT" ) == 0 ) {
			_Ctl_t *pCtl = &_Launcher.aCtl[_Launcher.nFocus];
			size_t nLen = strlen( pCtl->szText );
			size_t nInsert = strlen( pEvent->text.text );
			if( nLen + nInsert < _MAX_TEXT - 1 ) {
				memmove( pCtl->szText + pCtl->nCaret + nInsert, pCtl->szText + pCtl->nCaret, nLen - pCtl->nCaret + 1 );
				memcpy( pCtl->szText + pCtl->nCaret, pEvent->text.text, nInsert );
				pCtl->nCaret += (int)nInsert;
			}
		}
		return;
	}
}

//////////////////////////////////////////////////////////////////////////////////////
// The message pump the dialog code drives:
//////////////////////////////////////////////////////////////////////////////////////

static BOOL _PumpOne( MSG *pMsg, BOOL bWait ) {
	if( _nMsgQueueCount == 0 ) {
		_Paint();
		SDL_Event aEvents[16];
		int nCount;
		SDL_PumpEvents();
		while( ( nCount = SDL_PeepEvents( aEvents, 16, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST ) ) > 0 ) {
			for( int i=0; i<nCount; i++ ) {
				ma_dlg_HandleEvent( &aEvents[i] );
			}
		}
		if( bWait && _nMsgQueueCount == 0 ) {
			SDL_Event Event;
			if( SDL_WaitEventTimeout( &Event, 250 ) ) {
				ma_dlg_HandleEvent( &Event );
				SDL_PumpEvents();
				while( ( nCount = SDL_PeepEvents( aEvents, 16, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST ) ) > 0 ) {
					for( int i=0; i<nCount; i++ ) {
						ma_dlg_HandleEvent( &aEvents[i] );
					}
				}
			}
			_Paint();
		}
	}
	if( _nMsgQueueCount == 0 ) {
		return FALSE;
	}
	*pMsg = (MSG){ _aMsgQueue[0].hwnd, _aMsgQueue[0].message, _aMsgQueue[0].wParam, _aMsgQueue[0].lParam, 0, { 0, 0 } };
	_nMsgQueueCount--;
	memmove( _aMsgQueue, _aMsgQueue + 1, sizeof(_QueuedMsg_t) * (size_t)_nMsgQueueCount );
	return TRUE;
}

BOOL ma_dlg_GetMessage( MSG *pMsg, HWND hWnd, int nMin, int nMax ) {
	(void)hWnd; (void)nMin; (void)nMax;

	// The Windows GetMessage blocks until a message arrives. An empty queue
	// is not WM_QUIT: the launcher would close right after it painted.
	for( ;; ) {
		if( _PumpOne( pMsg, TRUE ) ) {
			return ( pMsg->message == WM_QUIT ) ? 0 : 1;
		}
		if( !_Launcher.bUp ) {
			// The window is gone; WM_QUIT follows from DestroyWindow anyway.
			return 0;
		}
		SDL_Event Event;
		if( SDL_WaitEventTimeout( &Event, 100 ) ) {
			ma_dlg_HandleEvent( &Event );
		}
	}
}

BOOL ma_dlg_PeekMessage( MSG *pMsg, HWND hWnd, int nMin, int nMax, UINT nRemove ) {
	(void)hWnd; (void)nMin; (void)nMax; (void)nRemove;
	return _PumpOne( pMsg, FALSE );
}

void ma_dlg_DispatchMessage( const MSG *pMsg ) {
	if( pMsg->message == WM_QUIT ) {
		_QueueMsg( NULL, WM_QUIT, pMsg->wParam, 0 );
		return;
	}
	if( pMsg->hwnd == _DLG_HWND && _Launcher.pFcnProc ) {
		_Launcher.pFcnProc( _DLG_HWND, pMsg->message, pMsg->wParam, pMsg->lParam );
	}
	_Paint();
}

void ma_dlg_TranslateMessage( const MSG *pMsg ) {
	(void)pMsg;
}

void ma_dlg_PostQuitMessage( int nResult ) {
	_QueueMsg( NULL, WM_QUIT, (WPARAM)nResult, 0 );
}

//////////////////////////////////////////////////////////////////////////////////////
// Control messages (SendMessageA on a control):
//////////////////////////////////////////////////////////////////////////////////////

static LRESULT _SendMessageCtl( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam ) {
	_Ctl_t *pCtl = _CtlOf( hWnd );
	if( !pCtl ) {
		return 0;
	}

	switch( nMsg ) {
	case _WM_GETTEXTLENGTH:
		return (LRESULT)strlen( pCtl->szText );
	case _WM_GETTEXT: {
		size_t nLen = strlen( pCtl->szText );
		if( wParam > 0 ) {
			strncpy( (char *)lParam, pCtl->szText, (size_t)wParam - 1 );
			((char *)lParam)[wParam - 1] = 0;
		}
		return (LRESULT)nLen;
	}
	case _WM_SETTEXT:
		SDL_strlcpy( pCtl->szText, (const char *)lParam, sizeof(pCtl->szText) );
		if( strcmp( pCtl->szClass, "EDIT" ) == 0 ) {
			pCtl->nCaret = (int)strlen( pCtl->szText );
		}
		_Paint();
		return 1;

	case _BM_GETCHECK:
		return pCtl->bChecked ? _BST_CHECKED : _BST_UNCHECKED;
	case _BM_SETCHECK:
		pCtl->bChecked = ( wParam != 0 );
		_Paint();
		return 0;

	case _CB_RESETCONTENT:
		for( int i=0; i<pCtl->nItemCount; i++ ) {
			free( pCtl->aszItems[i] );
		}
		pCtl->nItemCount = 0;
		pCtl->nSel = -1;
		_Paint();
		return 0;
	case _CB_ADDSTRING:
		if( pCtl->nItemCount < _MAX_COMBO_ITEMS ) {
			pCtl->aszItems[pCtl->nItemCount++] = strdup( (const char *)lParam );
		}
		return (LRESULT)( pCtl->nItemCount - 1 );
	case _CB_SETCURSEL:
		pCtl->nSel = (int)wParam;
		_Paint();
		return (LRESULT)pCtl->nSel;
	case _CB_GETCURSEL:
		return (LRESULT)pCtl->nSel;
	}
	return 0;
}

LRESULT ma_dlg_SendMessage( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam ) {
	if( hWnd == _DLG_HWND ) {
		// The dialog code does not SendMessage its own window; a message to
		// the top level window goes through the procedure directly.
		if( _Launcher.pFcnProc ) {
			return _Launcher.pFcnProc( _DLG_HWND, nMsg, wParam, lParam );
		}
		return 0;
	}
	return _SendMessageCtl( hWnd, nMsg, wParam, lParam );
}

//////////////////////////////////////////////////////////////////////////////////////
// Creation and destruction:
//////////////////////////////////////////////////////////////////////////////////////

// Called from RegisterClassA when a class registers, so the launcher knows
// the window procedure of its top level window.
void ma_dlg_RegisterProc( LPCSTR pszClassName, WNDPROC pFcnProc ) {
	if( pszClassName && strcmp( pszClassName, "MetalArmsStartup" ) == 0 ) {
		_Launcher.pFcnProc = pFcnProc;
	}
}

HWND ma_dlg_CreateWindow( DWORD nExStyle, LPCSTR pszClassName, LPCSTR pszTitle,
	DWORD nStyle, int nX, int nY, int nWidth, int nHeight, HMENU hMenu )
{
	(void)nExStyle;

	if( strcmp( pszClassName, "STATIC" ) == 0 || strcmp( pszClassName, "BUTTON" ) == 0 ||
		strcmp( pszClassName, "EDIT" ) == 0 || strcmp( pszClassName, "COMBOBOX" ) == 0 ) {
		if( _Launcher.nCtlCount >= _MAX_CONTROLS ) {
			return NULL;
		}
		_Ctl_t *pCtl = &_Launcher.aCtl[_Launcher.nCtlCount];
		memset( pCtl, 0, sizeof(*pCtl) );
		pCtl->nID = (int)(INT_PTR)hMenu;
		pCtl->nStyle = nStyle;
		pCtl->nX = nX; pCtl->nY = nY; pCtl->nW = nWidth; pCtl->nH = nHeight;
		SDL_strlcpy( pCtl->szClass, pszClassName, sizeof(pCtl->szClass) );
		SDL_strlcpy( pCtl->szText, pszTitle ? pszTitle : "", sizeof(pCtl->szText) );
		pCtl->bEnabled = !( nStyle & WS_DISABLED );
		pCtl->bVisible = ( ( nStyle & WS_VISIBLE ) != 0 );
		pCtl->nSel = -1;
		return _CtlHwnd( _Launcher.nCtlCount++ );
	}

	if( strcmp( pszClassName, "MetalArmsStartup" ) != 0 ) {
		return NULL;
	}

	SDL_Window *pWindow = SDL_CreateWindow( pszTitle, nWidth, nHeight, SDL_WINDOW_RESIZABLE );
	if( !pWindow ) {
		return NULL;
	}
	SDL_Renderer *pRenderer = SDL_CreateRenderer( pWindow, NULL );
	if( !pRenderer ) {
		SDL_DestroyWindow( pWindow );
		return NULL;
	}
	SDL_SetRenderDrawBlendMode( pRenderer, SDL_BLENDMODE_NONE );
	_Launcher.pWindow = pWindow;
	_Launcher.pRenderer = pRenderer;
	_Launcher.nW = nWidth;
	_Launcher.nH = nHeight;
	_Launcher.bUp = TRUE;
	_Launcher.nFocus = -1;
	_Launcher.nCapture = -1;
	_Launcher.nPopupCtl = -1;
	SDL_strlcpy( _Launcher.szTitle, pszTitle ? pszTitle : "", sizeof(_Launcher.szTitle) );
	SDL_SetRenderDrawColor( pRenderer, 0xF0, 0xF0, 0xF0, 255 );
	SDL_RenderClear( pRenderer );
	SDL_RenderPresent( pRenderer );
	return _DLG_HWND;
}

BOOL ma_dlg_DestroyWindow( HWND hWnd ) {
	if( hWnd != _DLG_HWND || !_Launcher.bUp ) {
		return FALSE;
	}
	if( _Launcher.bTextInput ) {
		SDL_StopTextInput( _Launcher.pWindow );
		_Launcher.bTextInput = FALSE;
	}
	_LauncherProc( WM_DESTROY, 0, 0 );
	_QueueMsg( NULL, WM_QUIT, 0, 0 );
	for( int i=0; i<_Launcher.nCtlCount; i++ ) {
		for( int j=0; j<_Launcher.aCtl[i].nItemCount; j++ ) {
			free( _Launcher.aCtl[i].aszItems[j] );
		}
	}
	SDL_DestroyRenderer( _Launcher.pRenderer );
	SDL_DestroyWindow( _Launcher.pWindow );
	_Launcher.pRenderer = NULL;
	_Launcher.pWindow = NULL;
	_Launcher.nCtlCount = 0;
	_Launcher.nFocus = -1;
	_Launcher.nCapture = -1;
	_Launcher.nPopupCtl = -1;
	_Launcher.bUp = FALSE;
	return TRUE;
}

BOOL ma_dlg_IsUp( void ) {
	return _Launcher.bUp;
}

//////////////////////////////////////////////////////////////////////////////////////
// The surface main_win.cpp calls while the launcher is up:
//////////////////////////////////////////////////////////////////////////////////////

HWND ma_dlg_GetDlgItem( HWND hwndDlg, int nID ) {
	if( hwndDlg != _DLG_HWND ) {
		return NULL;
	}
	for( int i=0; i<_Launcher.nCtlCount; i++ ) {
		if( _Launcher.aCtl[i].nID == nID ) {
			return _CtlHwnd( i );
		}
	}
	return NULL;
}

BOOL ma_dlg_SetDlgItemTextA( HWND hwndDlg, int nID, LPCSTR pszText ) {
	HWND hwndCtl = ma_dlg_GetDlgItem( hwndDlg, nID );
	if( !hwndCtl ) {
		return FALSE;
	}
	_SendMessageCtl( hwndCtl, _WM_SETTEXT, 0, (LPARAM)( pszText ? pszText : "" ) );
	return TRUE;
}

int ma_dlg_GetDlgItemTextA( HWND hwndDlg, int nID, LPSTR pszOut, int nOutLen ) {
	HWND hwndCtl = ma_dlg_GetDlgItem( hwndDlg, nID );
	if( !hwndCtl || !pszOut || nOutLen <= 0 ) {
		if( pszOut && nOutLen > 0 ) pszOut[0] = 0;
		return 0;
	}
	return (int)_SendMessageCtl( hwndCtl, _WM_GETTEXT, (WPARAM)nOutLen, (LPARAM)pszOut );
}

LRESULT ma_dlg_SendDlgItemMessageA( HWND hwndDlg, int nID, UINT nMsg, WPARAM wParam, LPARAM lParam ) {
	HWND hwndCtl = ma_dlg_GetDlgItem( hwndDlg, nID );
	if( !hwndCtl ) {
		return 0;
	}
	return _SendMessageCtl( hwndCtl, nMsg, wParam, lParam );
}

BOOL ma_dlg_EnableWindow( HWND hWnd, BOOL bEnable ) {
	_Ctl_t *pCtl = _CtlOf( hWnd );
	if( !pCtl ) {
		return FALSE;
	}
	BOOL bWas = pCtl->bEnabled;
	pCtl->bEnabled = bEnable ? TRUE : FALSE;
	_Paint();
	return bWas;
}

BOOL ma_dlg_SetWindowPos( HWND hWnd, HWND hWndInsertAfter, int nX, int nY, int nW, int nH, UINT nFlags ) {
	(void)hWndInsertAfter;
	_Ctl_t *pCtl = _CtlOf( hWnd );
	if( !pCtl ) {
		return FALSE;
	}
	if( !( nFlags & SWP_NOMOVE ) ) {
		pCtl->nX = nX;
		pCtl->nY = nY;
	}
	if( !( nFlags & SWP_NOSIZE ) ) {
		pCtl->nW = nW;
		pCtl->nH = nH;
	}
	_Paint();
	return TRUE;
}

int ma_dlg_GetWindowTextA( HWND hWnd, LPSTR pszOut, int nOutLen ) {
	if( !pszOut || nOutLen <= 0 ) {
		if( pszOut && nOutLen > 0 ) pszOut[0] = 0;
		return 0;
	}
	pszOut[0] = 0;
	_Ctl_t *pCtl = _CtlOf( hWnd );
	if( !pCtl ) {
		return 0;
	}
	int nLen = (int)strlen( pCtl->szText );
	if( nLen > nOutLen - 1 ) nLen = nOutLen - 1;
	memcpy( pszOut, pCtl->szText, (size_t)nLen );
	pszOut[nLen] = 0;
	return nLen;
}

BOOL ma_dlg_SetWindowTextA( HWND hWnd, LPCSTR pszText ) {
	_Ctl_t *pCtl = _CtlOf( hWnd );
	if( !pCtl ) {
		return FALSE;
	}
	_SendMessageCtl( hWnd, _WM_SETTEXT, 0, (LPARAM)( pszText ? pszText : "" ) );
	return TRUE;
}

BOOL ma_dlg_UpdateWindow( HWND hWnd ) {
	(void)hWnd;
	_Paint();
	return TRUE;
}

BOOL ma_dlg_IsWindow( HWND hWnd ) {
	return ( hWnd == _DLG_HWND ) || ( _CtlOf( hWnd ) != NULL );
}

// The open file dialog runs on the SDL file dialog and pumps the launcher
// until the answer arrives, like the modal Windows dialog does.
typedef struct _FileDlgState_t {
	char szChosen[1024];
	BOOL bDone;
} _FileDlgState_t;

static void _FileDlgCallback( void *pUser, const char *const *apzFiles, int nFilter ) {
	_FileDlgState_t *pState = (_FileDlgState_t *)pUser;
	(void)nFilter;
	pState->bDone = TRUE;
	if( apzFiles && apzFiles[0] ) {
		SDL_strlcpy( pState->szChosen, apzFiles[0], sizeof(pState->szChosen) );
	}
}

BOOL ma_dlg_GetOpenFolderNameA( char *pszOut, int nOutLen, LPCSTR pszTitle ) {
	if( !pszOut || nOutLen <= 0 || !_Launcher.pWindow ) {
		return FALSE;
	}
	_FileDlgState_t State;
	memset( &State, 0, sizeof(State) );
	SDL_ShowOpenFolderDialog( _FileDlgCallback, &State, _Launcher.pWindow, NULL, FALSE );

	while( !State.bDone ) {
		SDL_Event Event;
		if( SDL_WaitEventTimeout( &Event, 250 ) ) {
			ma_dlg_HandleEvent( &Event );
		}
		SDL_PumpEvents();
		SDL_Event aEvents[16];
		int nCount;
		while( ( nCount = SDL_PeepEvents( aEvents, 16, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST ) ) > 0 ) {
			for( int i=0; i<nCount; i++ ) {
				ma_dlg_HandleEvent( &aEvents[i] );
			}
		}
		_Paint();
	}
	if( !State.szChosen[0] || strlen( State.szChosen ) >= (size_t)nOutLen ) {
		return FALSE;
	}
	SDL_strlcpy( pszOut, State.szChosen, (size_t)nOutLen );
	return TRUE;
}

BOOL ma_dlg_GetOpenFileNameA( LPOPENFILENAMEA pOfn ) {
	if( !pOfn || !pOfn->lpstrFile || !pOfn->nMaxFile || !_Launcher.pWindow ) {
		return FALSE;
	}
	// The filter string of Windows is "description\0mask\0description\0mask\0\0";
	// the SDL dialog takes one mask per filter entry.
	SDL_DialogFileFilter aFilters[16];
	int nFilterCount = 0;
	if( pOfn->lpstrFilter ) {
		const char *pszCursor = pOfn->lpstrFilter;
		while( *pszCursor && nFilterCount < 16 ) {
			const char *pszMask = pszCursor + strlen( pszCursor ) + 1;
			if( !*pszMask ) {
				break;
			}
			aFilters[nFilterCount].name = pszCursor;
			aFilters[nFilterCount].pattern = pszMask;
			nFilterCount++;
			pszCursor = pszMask + strlen( pszMask ) + 1;
		}
	}

	_FileDlgState_t State;
	memset( &State, 0, sizeof(State) );
	SDL_ShowOpenFileDialog( _FileDlgCallback, &State, _Launcher.pWindow,
		nFilterCount ? aFilters : NULL, nFilterCount, NULL, FALSE );

	while( !State.bDone ) {
		SDL_Event Event;
		if( SDL_WaitEventTimeout( &Event, 250 ) ) {
			ma_dlg_HandleEvent( &Event );
		}
		SDL_PumpEvents();
		SDL_Event aEvents[16];
		int nCount;
		while( ( nCount = SDL_PeepEvents( aEvents, 16, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST ) ) > 0 ) {
			for( int i=0; i<nCount; i++ ) {
				ma_dlg_HandleEvent( &aEvents[i] );
			}
		}
		_Paint();
	}
	if( !State.szChosen[0] ) {
		return FALSE;
	}
	if( strlen( State.szChosen ) >= pOfn->nMaxFile ) {
		return FALSE;
	}
	SDL_strlcpy( pOfn->lpstrFile, State.szChosen, pOfn->nMaxFile );
	return TRUE;
}