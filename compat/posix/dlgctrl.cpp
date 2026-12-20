// The launcher window: a small Win32 common-control subset on SDL3.
//
// The launch dialog of main_win.cpp builds itself from CreateWindowExA child
// controls (STATIC, BUTTON, EDIT, COMBOBOX), routes BN_CLICKED and
// CBN_SELCHANGE through WM_COMMAND, and runs a GetMessage loop of its own.
// This module implements that whole surface on SDL3: the controls, their
// rendering, the mouse and keyboard translation and the message queue.
//
// The controls draw with SDL_ttf when the library and a system font are
// available (both are looked up at run time, nothing is linked or shipped),
// and with the SDL debug font otherwise.
//
// The game window of user32_sdl.cpp does not exist while the launcher runs,
// so the launcher owns its own SDL window. Its HWNDs are encoded tokens: the
// top level window is _DLG_HWND, a control is _CTL_HWND | its index.
#include <windows.h>
#include "winuser.h"
#include "dlgctrl.h"

#include <dlfcn.h>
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

#define _MAX_CONTROLS		160
#define _MAX_TEXT			512
#define _MAX_COMBO_ITEMS	64

// Text height in pixels, and the font it renders with.
#define _FONT_SIZE			13.0f
// The fallback debug font is 8 pixels wide per character at 1:1, which is the
// size the Windows dialog was laid out for, so 1:1 fits the label and button
// boxes.
#define _TEXT_SCALE			1.0f

// The palette of the launcher. Face and border tones follow the neutral
// scheme of a settings dialog; the accent marks focus and selection.
#define _COL_BG				0xF3F3F3
#define _COL_TEXT			0x1A1A1A
#define _COL_TEXT_OFF		0x9AA0A6
#define _COL_FACE			0xFCFCFC
#define _COL_FACE_HOVER		0xE8F0FE
#define _COL_FACE_PRESSED	0xD2E3FC
#define _COL_BORDER			0xC8C8C8
#define _COL_BORDER_HOVER	0x9E9E9E
#define _COL_ACCENT			0x1A66C2
#define _COL_EDIT_BG		0xFFFFFF
#define _COL_EDIT_BG_OFF	0xE9E9E9
#define _COL_ITEM_HOVER		0xE2ECFB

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
	int nHover;					// index under the mouse, -1 none
	int nPopupCtl;				// index of the open combobox, -1 none
	int nPopupItem;				// hovered item of the open popup
	int nPopupScroll;			// first visible item of the open popup
	int nMouseX, nMouseY;
} _Launcher_t;

#define _ITEM_HEIGHT		22

static _Launcher_t _Launcher;
// Non-zero while the dialog is changing many controls at once (building the
// pages, switching tabs). Mutators defer the redraw until the batch ends.
static int _nPaintBatch = 0;

//////////////////////////////////////////////////////////////////////////////////////
// The font of the launcher:
//////////////////////////////////////////////////////////////////////////////////////

// SDL_ttf types, for the run time loaded library only.
typedef struct TTF_Font TTF_Font;

// SDL_ttf is loaded at run time: the port ships without the library, and the
// launcher falls back to the debug font where the distribution has none.
static void *_pTtfLib;
static struct {
	int (*Init)( void );
	TTF_Font *(*OpenFont)( const char *pszFile, float fPtSize );
	void (*CloseFont)( TTF_Font * );
	SDL_Surface *(*RenderText_Blended)( TTF_Font *, const char *, size_t, SDL_Color );
	bool (*GetStringSize)( TTF_Font *, const char *, size_t, int *, int * );
	void (*SetFontSize)( TTF_Font *, float );
} _Ttf;
static TTF_Font *_pFont;
static int _nFontHeight;

// The font file of a desktop that has one, in order of taste.
static const char *_apszFonts[] = {
	"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
	"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
	"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
	"/usr/share/fonts/truetype/droid/DroidSans.ttf",
	"/usr/share/fonts/truetype/freefont/FreeSans.ttf",
	"/usr/share/fonts/TTF/DejaVuSans.ttf",
	"/usr/share/fonts/dejavu/DejaVuSans.ttf",
};

static void _LoadFont( void ) {
	if( _pFont ) {
		return;
	}
	_pTtfLib = dlopen( "libSDL3_ttf.so.0", RTLD_NOW | RTLD_LOCAL );
	if( !_pTtfLib ) {
		_pTtfLib = dlopen( "libSDL3_ttf.so", RTLD_NOW | RTLD_LOCAL );
	}
	if( !_pTtfLib ) {
		return;
	}
	_Ttf.Init = (int (*)( void ))(void *)dlsym( _pTtfLib, "TTF_Init" );
	_Ttf.OpenFont = (TTF_Font *(*)( const char *, float ))(void *)dlsym( _pTtfLib, "TTF_OpenFont" );
	_Ttf.CloseFont = (void (*)( TTF_Font * ))(void *)dlsym( _pTtfLib, "TTF_CloseFont" );
	_Ttf.RenderText_Blended = (SDL_Surface *(*)( TTF_Font *, const char *, size_t, SDL_Color ))(void *)dlsym( _pTtfLib, "TTF_RenderText_Blended" );
	_Ttf.GetStringSize = (bool (*)( TTF_Font *, const char *, size_t, int *, int * ))(void *)dlsym( _pTtfLib, "TTF_GetStringSize" );
	if( !_Ttf.Init || !_Ttf.OpenFont || !_Ttf.CloseFont || !_Ttf.RenderText_Blended || !_Ttf.GetStringSize ) {
		memset( &_Ttf, 0, sizeof(_Ttf) );
		return;
	}
	// SDL_ttf 3 answers the bool convention: true is success.
	if( !_Ttf.Init() ) {
		return;
	}
	for( size_t i = 0; i < sizeof(_apszFonts) / sizeof(_apszFonts[0]); i++ ) {
		_pFont = _Ttf.OpenFont( _apszFonts[i], _FONT_SIZE );
		if( _pFont ) {
			int nW = 0, nH = 0;
			if( _Ttf.GetStringSize( _pFont, "Mgdp", 4, &nW, &nH ) ) {
				_nFontHeight = nH;
			}
			return;
		}
	}
}

static void _MeasureText( const char *pszText, int *pnW, int *pnH ) {
	*pnW = 0;
	*pnH = 0;
	if( !pszText || !pszText[0] ) {
		return;
	}
	if( _pFont && _Ttf.GetStringSize( _pFont, pszText, strlen( pszText ), pnW, pnH ) ) {
		return;
	}
	*pnW = (int)( strlen( pszText ) * SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE * _TEXT_SCALE );
	*pnH = (int)( ( SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE + 7 ) * _TEXT_SCALE );
}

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
		if( !pCtl->bVisible || !pCtl->bEnabled ) {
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

static void _SetCol( SDL_Renderer *pRenderer, Uint32 nRGB, Uint8 nA ) {
	SDL_SetRenderDrawColor( pRenderer, (Uint8)( nRGB >> 16 ), (Uint8)( nRGB >> 8 ), (Uint8)nRGB, nA );
}

// Text draws at (fX, fY) with its own ascent: the caller centers the whole
// line box, not the baseline, which is what a settings row wants.
static void _PaintText( SDL_Renderer *pRenderer, const char *pszText, float fX, float fY, BOOL bEnabled ) {
	if( !pszText || !pszText[0] ) {
		return;
	}
	if( bEnabled ) {
		_SetCol( pRenderer, _COL_TEXT, 255 );
	} else {
		_SetCol( pRenderer, _COL_TEXT_OFF, 255 );
	}
	if( _pFont && _Ttf.RenderText_Blended ) {
		Uint32 nCol = bEnabled ? _COL_TEXT : _COL_TEXT_OFF;
		SDL_Surface *pSurface = _Ttf.RenderText_Blended( _pFont, pszText, strlen( pszText ),
			(SDL_Color){ (Uint8)( nCol >> 16 ), (Uint8)( nCol >> 8 ), (Uint8)nCol, 255 } );
		if( pSurface ) {
			SDL_Texture *pTexture = SDL_CreateTextureFromSurface( pRenderer, pSurface );
			if( pTexture ) {
				SDL_SetTextureBlendMode( pTexture, SDL_BLENDMODE_BLEND );
				SDL_FRect Dst = { fX, fY, (float)pSurface->w, (float)pSurface->h };
				SDL_RenderTexture( pRenderer, pTexture, NULL, &Dst );
				SDL_DestroyTexture( pTexture );
			}
			SDL_DestroySurface( pSurface );
			return;
		}
	}
	// The debug font has no color of its own; draw the glyphs scaled.
	SDL_SetRenderScale( pRenderer, _TEXT_SCALE, _TEXT_SCALE );
	SDL_RenderDebugText( pRenderer, fX / _TEXT_SCALE, fY / _TEXT_SCALE, pszText );
	SDL_SetRenderScale( pRenderer, 1.0f, 1.0f );
}

static void _PaintTextCentered( SDL_Renderer *pRenderer, const char *pszText, SDL_FRect Rect, BOOL bEnabled ) {
	int nW = 0, nH = 0;
	_MeasureText( pszText, &nW, &nH );
	_PaintText( pRenderer, pszText,
		Rect.x + ( Rect.w - (float)nW ) * 0.5f,
		Rect.y + ( Rect.h - (float)nH ) * 0.5f, bEnabled );
}

static void _PaintRect( SDL_Renderer *pRenderer, float fX, float fY, float fW, float fH, Uint32 nRGB ) {
	_SetCol( pRenderer, nRGB, 255 );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX, fY, fW, fH } );
}

static void _PaintBorder( SDL_Renderer *pRenderer, const SDL_FRect *pRect, Uint32 nRGB ) {
	_SetCol( pRenderer, nRGB, 255 );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y, pRect->w, 1 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y, 1, pRect->h } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x, pRect->y + pRect->h - 1, pRect->w, 1 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ pRect->x + pRect->w - 1, pRect->y, 1, pRect->h } );
}

static void _PaintArrowDown( SDL_Renderer *pRenderer, float fX, float fY, float fW, float fH, Uint32 nRGB ) {
	// A filled triangle, in three shrinking rows.
	_SetCol( pRenderer, nRGB, 255 );
	for( int nRow = 0; nRow < (int)fH; nRow++ ) {
		float fRowW = fW * ( (float)( nRow + 1 ) / ( fH + 1.0f ) );
		SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + ( fW - fRowW ) * 0.5f, fY + nRow, fRowW, 1 } );
	}
}

static void _PaintCheck( SDL_Renderer *pRenderer, float fX, float fY, Uint32 nRGB ) {
	// A thick check mark of two strokes.
	_SetCol( pRenderer, nRGB, 255 );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 2, fY + 7, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 3, fY + 8, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 4, fY + 9, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 5, fY + 8, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 6, fY + 7, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 7, fY + 6, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 8, fY + 5, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 9, fY + 4, 2, 2 } );
	SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fX + 10, fY + 3, 2, 2 } );
}

// The popup of a combobox opens below the control; when the list would leave
// the window it moves up (and when even that would not fit, it covers the
// window and scrolls). Returns the visible rectangle and the visible rows.
static void _PopupRect( _Ctl_t *pCtl, SDL_FRect *pRect, int *pnFirst, int *pnVisible ) {
	int nTotal = pCtl->nItemCount * _ITEM_HEIGHT + 2;
	int nWinH = _Launcher.nH;
	int nH = ( nTotal > nWinH ) ? nWinH : nTotal;
	int nY = pCtl->nY + pCtl->nH;
	if( nY + nH > nWinH ) {
		nY = nWinH - nH;
	}
	if( nY < 0 ) {
		nY = 0;
	}
	*pRect = (SDL_FRect){ (float)pCtl->nX, (float)nY, (float)pCtl->nW, (float)nH };
	int nVis = ( nH - 2 ) / _ITEM_HEIGHT;
	if( nVis < 1 ) nVis = 1;
	int nFirst = _Launcher.nPopupScroll;
	if( nFirst > pCtl->nItemCount - nVis ) nFirst = pCtl->nItemCount - nVis;
	if( nFirst < 0 ) nFirst = 0;
	_Launcher.nPopupScroll = nFirst;
	*pnFirst = nFirst;
	*pnVisible = nVis;
}

static void _PaintCtl( _Ctl_t *pCtl, int nIndex ) {
	SDL_Renderer *pRenderer = _Launcher.pRenderer;
	SDL_FRect Rect = { (float)pCtl->nX, (float)pCtl->nY, (float)pCtl->nW, (float)pCtl->nH };
	BOOL bHover = ( _Launcher.nHover == nIndex );

	if( strcmp( pCtl->szClass, "STATIC" ) == 0 ) {
		_PaintText( pRenderer, pCtl->szText, Rect.x, Rect.y + ( Rect.h - (float)_nFontHeight ) * 0.5f, pCtl->bEnabled );
		return;
	}

	if( strcmp( pCtl->szClass, "BUTTON" ) == 0 && ( pCtl->nStyle & BS_AUTOCHECKBOX ) ) {
		// The box on the left, the label vertically centered with it.
		float fBox = 14.0f;
		float fBoxY = Rect.y + ( Rect.h - fBox ) * 0.5f;
		SDL_FRect Box = { Rect.x, fBoxY, fBox, fBox };
		_PaintRect( pRenderer, Box.x, Box.y, Box.w, Box.h, pCtl->bEnabled ? _COL_EDIT_BG : _COL_EDIT_BG_OFF );
		_PaintBorder( pRenderer, &Box, ( bHover && pCtl->bEnabled ) ? _COL_ACCENT : _COL_BORDER );
		if( pCtl->bChecked ) {
			_PaintCheck( pRenderer, Box.x, Box.y, pCtl->bEnabled ? _COL_ACCENT : _COL_TEXT_OFF );
		}
		int nH = _nFontHeight ? _nFontHeight : 13;
		_PaintText( pRenderer, pCtl->szText, Rect.x + 22, Rect.y + ( Rect.h - (float)nH ) * 0.5f, pCtl->bEnabled );
		return;
	}

	if( strcmp( pCtl->szClass, "BUTTON" ) == 0 ) {
		Uint32 nFace = _COL_FACE;
		Uint32 nBorder = _COL_BORDER;
		if( pCtl->bPressed ) {
			nFace = _COL_FACE_PRESSED;
		} else if( bHover && pCtl->bEnabled ) {
			nFace = _COL_FACE_HOVER;
			nBorder = _COL_BORDER_HOVER;
		}
		_PaintRect( pRenderer, Rect.x, Rect.y, Rect.w, Rect.h, nFace );
		_PaintBorder( pRenderer, &Rect, nBorder );
		_PaintTextCentered( pRenderer, pCtl->szText, Rect, pCtl->bEnabled );
		return;
	}

	if( strcmp( pCtl->szClass, "EDIT" ) == 0 ) {
		_PaintRect( pRenderer, Rect.x, Rect.y, Rect.w, Rect.h, pCtl->bEnabled ? _COL_EDIT_BG : _COL_EDIT_BG_OFF );
		_PaintBorder( pRenderer, &Rect, ( _Launcher.nFocus == nIndex ) ? _COL_ACCENT : _COL_BORDER );
		int nH = _nFontHeight ? _nFontHeight : 13;
		_PaintText( pRenderer, pCtl->szText, Rect.x + 6, Rect.y + ( Rect.h - (float)nH ) * 0.5f, pCtl->bEnabled );
		if( _Launcher.nFocus == nIndex && _Launcher.bTextInput ) {
			int nW = 0, nHText = 0;
			_MeasureText( pCtl->szText, &nW, &nHText );
			(void)nHText;
			float fCaretX = Rect.x + 6;
			const char *pszUpTo = pCtl->szText;
			char szPart[_MAX_TEXT];
			int nChars = pCtl->nCaret;
			if( nChars > (int)strlen( pCtl->szText ) ) nChars = (int)strlen( pCtl->szText );
			if( nChars > 0 ) {
				memcpy( szPart, pCtl->szText, (size_t)nChars );
				szPart[nChars] = 0;
				pszUpTo = szPart;
			}
			int nPartW = 0, nPartH = 0;
			_MeasureText( pszUpTo, &nPartW, &nPartH );
			(void)nW;
			fCaretX += nPartW;
			_SetCol( pRenderer, _COL_ACCENT, 255 );
			SDL_RenderFillRect( pRenderer, &(SDL_FRect){ fCaretX, Rect.y + 5, 1.5f, Rect.h - 10 } );
		}
		return;
	}

	if( strcmp( pCtl->szClass, "COMBOBOX" ) == 0 ) {
		Uint32 nBorder = ( _Launcher.nPopupCtl == nIndex ) ? _COL_ACCENT : ( bHover ? _COL_BORDER_HOVER : _COL_BORDER );
		_PaintRect( pRenderer, Rect.x, Rect.y, Rect.w, Rect.h, pCtl->bEnabled ? _COL_EDIT_BG : _COL_EDIT_BG_OFF );
		_PaintBorder( pRenderer, &Rect, nBorder );
		// The closed box: the arrow sits in a 20px strip on the right.
		float fStripX = Rect.x + Rect.w - 20;
		_PaintArrowDown( pRenderer, fStripX + 6, Rect.y + Rect.h * 0.5f - 2, 9, 5, pCtl->bEnabled ? _COL_TEXT : _COL_TEXT_OFF );
		const char *pszSel = ( pCtl->nSel >= 0 && pCtl->nSel < pCtl->nItemCount ) ? pCtl->aszItems[pCtl->nSel] : "";
		int nH = _nFontHeight ? _nFontHeight : 13;
		if( pszSel && pszSel[0] ) {
			char szTrimmed[80];
			SDL_strlcpy( szTrimmed, pszSel, sizeof(szTrimmed) );
			_PaintText( pRenderer, szTrimmed, Rect.x + 6, Rect.y + ( Rect.h - (float)nH ) * 0.5f, pCtl->bEnabled );
		}
	}
}

static void _Paint( void ) {
	SDL_Renderer *pRenderer = _Launcher.pRenderer;
	int i;

	if( !pRenderer ) {
		return;
	}
	_PaintRect( pRenderer, 0, 0, (float)_Launcher.nW, (float)_Launcher.nH, _COL_BG );

	for( i=0; i<_Launcher.nCtlCount; i++ ) {
		if( _Launcher.aCtl[i].bVisible ) {
			_PaintCtl( &_Launcher.aCtl[i], i );
		}
	}

	// The open popup of a combobox draws over the controls below it.
	if( _Launcher.nPopupCtl >= 0 ) {
		_Ctl_t *pCtl = &_Launcher.aCtl[_Launcher.nPopupCtl];
		SDL_FRect Popup;
		int nFirst, nVisible;
		_PopupRect( pCtl, &Popup, &nFirst, &nVisible );
		_PaintRect( pRenderer, Popup.x, Popup.y, Popup.w, Popup.h, _COL_EDIT_BG );
		_PaintBorder( pRenderer, &Popup, _COL_BORDER );
		int nH = _nFontHeight ? _nFontHeight : 13;
		int nLast = nFirst + nVisible;
		if( nLast > pCtl->nItemCount ) nLast = pCtl->nItemCount;
		for( i=nFirst; i<nLast; i++ ) {
			float fRowY = Popup.y + 1 + ( i - nFirst ) * _ITEM_HEIGHT;
			BOOL bHover = ( i == _Launcher.nPopupItem );
			if( bHover ) {
				_PaintRect( pRenderer, Popup.x + 1, fRowY, Popup.w - 2, (float)_ITEM_HEIGHT, _COL_ITEM_HOVER );
			}
			_PaintText( pRenderer, pCtl->aszItems[i], Popup.x + 7, fRowY + ( _ITEM_HEIGHT - (float)nH ) * 0.5f, !bHover );
		}
		// A scroll bar strip on the right when the list is taller than the window.
		if( nVisible < pCtl->nItemCount && pCtl->nItemCount > 0 ) {
			float fTrackH = Popup.h - 2;
			float fThumbH = fTrackH * (float)nVisible / (float)pCtl->nItemCount;
			if( fThumbH < 14 ) fThumbH = 14;
			float fThumbY = Popup.y + 1 + ( fTrackH - fThumbH ) * (float)nFirst / (float)( pCtl->nItemCount - nVisible );
			_PaintRect( pRenderer, Popup.x + Popup.w - 7, fThumbY, 5, fThumbH, _COL_BORDER );
		}
	}
	SDL_RenderPresent( pRenderer );
}

static void _RequestPaint( void ) {
	if( _nPaintBatch <= 0 ) {
		_Paint();
	}
}

void ma_dlg_BeginUpdate( void ) {
	_nPaintBatch++;
}

void ma_dlg_EndUpdate( void ) {
	if( _nPaintBatch > 0 ) {
		_nPaintBatch--;
	}
	if( _nPaintBatch == 0 ) {
		_Paint();
	}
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
	_Ctl_t *pCtl = _CtlAt( nX, nY );
	int nIndex = pCtl ? (int)( pCtl - _Launcher.aCtl ) : -1;

	if( bDown ) {
		// A click anywhere closes an open popup. A click on the popup selects.
		if( _Launcher.nPopupCtl >= 0 ) {
			_Ctl_t *pPopup = &_Launcher.aCtl[_Launcher.nPopupCtl];
			SDL_FRect Popup;
			int nFirst, nVisible;
			_PopupRect( pPopup, &Popup, &nFirst, &nVisible );
			int nItem = -1;
			if( (float)nX >= Popup.x && (float)nX < Popup.x + Popup.w && (float)nY >= Popup.y && (float)nY < Popup.y + Popup.h ) {
				int nRow = (int)( ( (float)nY - Popup.y - 1 ) / _ITEM_HEIGHT );
				nItem = nFirst + nRow;
				if( nRow < 0 || nRow >= nVisible || nItem < 0 || nItem >= pPopup->nItemCount ) {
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

		// A combobox click opens its list.
		if( pCtl && strcmp( pCtl->szClass, "COMBOBOX" ) == 0 ) {
			_Launcher.nPopupCtl = nIndex;
			_Launcher.nPopupItem = pCtl->nSel;
			// The selected entry of a list longer than the window starts in view.
			int nVis = ( _Launcher.nH - 2 ) / _ITEM_HEIGHT;
			int nSel = ( pCtl->nSel >= 0 ) ? pCtl->nSel : 0;
			_Launcher.nPopupScroll = nSel - nVis / 2;
			if( _Launcher.nPopupScroll < 0 ) _Launcher.nPopupScroll = 0;
			if( _Launcher.nPopupScroll > pCtl->nItemCount - nVis ) _Launcher.nPopupScroll = pCtl->nItemCount - nVis;
			if( _Launcher.nPopupScroll < 0 ) _Launcher.nPopupScroll = 0;
			_Paint();
			return;
		}

		_Launcher.nFocus = nIndex;
		if( pCtl && strcmp( pCtl->szClass, "EDIT" ) == 0 ) {
			pCtl->nCaret = (int)strlen( pCtl->szText );
			if( !_Launcher.bTextInput ) {
				SDL_StartTextInput( _Launcher.pWindow );
				_Launcher.bTextInput = TRUE;
			}
		}
		// Both button kinds track the press; the release decides.
		if( pCtl && strcmp( pCtl->szClass, "BUTTON" ) == 0 ) {
			pCtl->bPressed = !( pCtl->nStyle & BS_AUTOCHECKBOX );
			_Launcher.nCapture = nIndex;
			_Paint();
		}
		return;
	}

	int nCapture = _Launcher.nCapture;
	_Launcher.nCapture = -1;
	if( nCapture >= 0 ) {
		_Ctl_t *pPressed = &_Launcher.aCtl[nCapture];
		pPressed->bPressed = FALSE;
		if( pCtl == pPressed ) {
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

	case SDL_EVENT_MOUSE_MOTION:
		if( !_Launcher.pWindow || pEvent->motion.windowID != SDL_GetWindowID( _Launcher.pWindow ) ) {
			return;
		}
		_Launcher.nMouseX = (int)pEvent->motion.x;
		_Launcher.nMouseY = (int)pEvent->motion.y;
		{
			_Ctl_t *pCtl = _CtlAt( _Launcher.nMouseX, _Launcher.nMouseY );
			int nHover = pCtl ? (int)( pCtl - _Launcher.aCtl ) : -1;
			if( _Launcher.nPopupCtl >= 0 ) {
				// The hover of the open popup list, scroll-aware.
				_Ctl_t *pPopup = &_Launcher.aCtl[_Launcher.nPopupCtl];
				SDL_FRect Popup;
				int nFirst, nVisible;
				_PopupRect( pPopup, &Popup, &nFirst, &nVisible );
				int nItem = -1;
				if( (float)_Launcher.nMouseX >= Popup.x && (float)_Launcher.nMouseX < Popup.x + Popup.w &&
					(float)_Launcher.nMouseY >= Popup.y && (float)_Launcher.nMouseY < Popup.y + Popup.h ) {
					nItem = nFirst + (int)( ( (float)_Launcher.nMouseY - Popup.y - 1 ) / _ITEM_HEIGHT );
					if( nItem < nFirst || nItem >= nFirst + nVisible || nItem >= pPopup->nItemCount ) nItem = -1;
				}
				if( nItem != _Launcher.nPopupItem ) {
					_Launcher.nPopupItem = nItem;
					_Paint();
				}
			}
			if( nHover != _Launcher.nHover ) {
				_Launcher.nHover = nHover;
				_Paint();
			}
		}
		return;

	case SDL_EVENT_MOUSE_WHEEL:
		if( _Launcher.pWindow && pEvent->wheel.windowID == SDL_GetWindowID( _Launcher.pWindow ) && _Launcher.nPopupCtl >= 0 ) {
			_Ctl_t *pPopup = &_Launcher.aCtl[_Launcher.nPopupCtl];
			SDL_FRect Popup;
			int nFirst, nVisible;
			_PopupRect( pPopup, &Popup, &nFirst, &nVisible );
			int nStep = ( pEvent->wheel.y < 0.0f ) ? 3 : -3;
			_Launcher.nPopupScroll += nStep;
			if( _Launcher.nPopupScroll > pPopup->nItemCount - nVisible ) _Launcher.nPopupScroll = pPopup->nItemCount - nVisible;
			if( _Launcher.nPopupScroll < 0 ) _Launcher.nPopupScroll = 0;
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
		_RequestPaint();
		return 1;

	case _BM_GETCHECK:
		return pCtl->bChecked ? _BST_CHECKED : _BST_UNCHECKED;
	case _BM_SETCHECK:
		pCtl->bChecked = ( wParam != 0 );
		_RequestPaint();
		return 0;

	case _CB_RESETCONTENT:
		for( int i=0; i<pCtl->nItemCount; i++ ) {
			free( pCtl->aszItems[i] );
		}
		pCtl->nItemCount = 0;
		pCtl->nSel = -1;
		_RequestPaint();
		return 0;
	case _CB_ADDSTRING:
		if( pCtl->nItemCount < _MAX_COMBO_ITEMS ) {
			pCtl->aszItems[pCtl->nItemCount++] = strdup( (const char *)lParam );
		}
		return (LRESULT)( pCtl->nItemCount - 1 );
	case _CB_SETCURSEL:
		pCtl->nSel = (int)wParam;
		_RequestPaint();
		return (LRESULT)pCtl->nSel;
	case _CB_GETCURSEL:
		return (LRESULT)pCtl->nSel;
	}
	return 0;
}

LRESULT ma_dlg_SendMessage( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam ) {
	if( hWnd == _DLG_HWND ) {
		// A message to the top level window goes through the procedure.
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
	_Launcher.nHover = -1;
	_Launcher.nPopupCtl = -1;
	SDL_strlcpy( _Launcher.szTitle, pszTitle ? pszTitle : "", sizeof(_Launcher.szTitle) );
	_LoadFont();
	_Paint();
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
	_Launcher.nHover = -1;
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
	_RequestPaint();
	return bWas;
}

// The launch dialog shows one settings page at a time with ShowWindow on the
// child controls. A hidden control is skipped by the hit test and the painter,
// which is exactly the tab behaviour the dialog needs.
BOOL ma_dlg_ShowWindow( HWND hWnd, int nCmdShow ) {
	_Ctl_t *pCtl = _CtlOf( hWnd );
	if( !pCtl ) {
		return FALSE;
	}
	BOOL bWas = pCtl->bVisible;
	pCtl->bVisible = ( nCmdShow != SW_HIDE ) ? TRUE : FALSE;
	if( !pCtl->bVisible ) {
		int nIndex = (int)( pCtl - _Launcher.aCtl );
		if( _Launcher.nPopupCtl == nIndex ) {
			_Launcher.nPopupCtl = -1;
			_Launcher.nPopupItem = -1;
			_Launcher.nPopupScroll = 0;
		}
		if( _Launcher.nFocus == nIndex ) {
			_Launcher.nFocus = -1;
		}
		if( _Launcher.nCapture == nIndex ) {
			_Launcher.nCapture = -1;
		}
		if( _Launcher.nHover == nIndex ) {
			_Launcher.nHover = -1;
		}
	}
	_RequestPaint();
	return bWas;
}

BOOL ma_dlg_IsWindowVisible( HWND hWnd ) {
	_Ctl_t *pCtl = _CtlOf( hWnd );
	if( !pCtl ) {
		return FALSE;
	}
	return pCtl->bVisible;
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
	_RequestPaint();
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

static void _FileDlgPump( _FileDlgState_t *pState ) {
	while( !pState->bDone ) {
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
}

// The Windows filter masks are file globs ("*.mst", "*.iso;*.xiso", "*.*").
// SDL3 takes extension lists instead ("mst", "iso;xiso", or a whole-string
// "*"); anything with a '*' that is not the whole pattern is refused before
// the dialog opens, which reads as the Browse button doing nothing.
static void _ConvertFilterPattern( const char *pszMask, char *pszOut, size_t nOut ) {
	pszOut[0] = 0;
	for( const char *p = pszMask; *p; ) {
		const char *pszEnd = strchr( p, ';' );
		size_t nLen = pszEnd ? (size_t)( pszEnd - p ) : strlen( p );
		char szPart[64];
		if( nLen >= sizeof( szPart ) ) {
			nLen = sizeof( szPart ) - 1;
		}
		memcpy( szPart, p, nLen );
		szPart[nLen] = 0;
		if( strcmp( szPart, "*" ) == 0 || strcmp( szPart, "*.*" ) == 0 ) {
			// An "all files" entry covers the whole filter.
			SDL_strlcpy( pszOut, "*", nOut );
			return;
		}
		if( szPart[0] == '*' && szPart[1] == '.' ) {
			const char *pszExt = szPart + 2;
			if( pszOut[0] && strlen( pszOut ) + 1 < nOut ) {
				SDL_strlcat( pszOut, ";", nOut );
			}
			SDL_strlcat( pszOut, pszExt, nOut );
		} else if( szPart[0] ) {
			// A mask SDL cannot express: the filter becomes All files.
			SDL_strlcpy( pszOut, "*", nOut );
			return;
		}
		p += nLen;
		if( *p == ';' ) {
			p++;
		}
	}
	if( !pszOut[0] ) {
		SDL_strlcpy( pszOut, "*", nOut );
	}
}

BOOL ma_dlg_GetOpenFileNameA( LPOPENFILENAMEA pOfn ) {
	if( !pOfn || !pOfn->lpstrFile || !pOfn->nMaxFile || !_Launcher.pWindow ) {
		return FALSE;
	}
	// The filter string of Windows is "description\0mask\0description\0mask\0\0";
	// the SDL dialog takes one entry per description, with the masks in its
	// own extension-list form.
	SDL_DialogFileFilter aFilters[16];
	char aPatterns[16][128];
	int nFilterCount = 0;
	if( pOfn->lpstrFilter ) {
		const char *pszCursor = pOfn->lpstrFilter;
		while( *pszCursor && nFilterCount < 16 ) {
			const char *pszMask = pszCursor + strlen( pszCursor ) + 1;
			if( !*pszMask ) {
				break;
			}
			_ConvertFilterPattern( pszMask, aPatterns[nFilterCount], sizeof(aPatterns[nFilterCount]) );
			aFilters[nFilterCount].name = pszCursor;
			aFilters[nFilterCount].pattern = aPatterns[nFilterCount];
			nFilterCount++;
			pszCursor = pszMask + strlen( pszMask ) + 1;
		}
	}

	_FileDlgState_t State;
	memset( &State, 0, sizeof(State) );
	SDL_ShowOpenFileDialog( _FileDlgCallback, &State, _Launcher.pWindow,
		nFilterCount ? aFilters : NULL, nFilterCount, NULL, FALSE );

	_FileDlgPump( &State );
	if( !State.szChosen[0] ) {
		return FALSE;
	}
	if( strlen( State.szChosen ) >= pOfn->nMaxFile ) {
		return FALSE;
	}
	SDL_strlcpy( pOfn->lpstrFile, State.szChosen, pOfn->nMaxFile );
	return TRUE;
}

BOOL ma_dlg_GetOpenFolderNameA( char *pszOut, int nOutLen, LPCSTR pszTitle ) {
	if( !pszOut || nOutLen <= 0 || !_Launcher.pWindow ) {
		return FALSE;
	}
	_FileDlgState_t State;
	memset( &State, 0, sizeof(State) );
	SDL_ShowOpenFolderDialog( _FileDlgCallback, &State, _Launcher.pWindow, NULL, FALSE );

	_FileDlgPump( &State );
	if( !State.szChosen[0] || strlen( State.szChosen ) >= (size_t)nOutLen ) {
		return FALSE;
	}
	SDL_strlcpy( pszOut, State.szChosen, (size_t)nOutLen );
	return TRUE;
}