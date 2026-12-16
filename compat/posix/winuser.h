// The user32 and gdi32 part of the Windows header layer of the macOS build: the types, constants
// and functions that the video module and the game call. compat/macos/user32_sdl.cpp implements
// the functions on SDL3. compat/macos/windows.h includes this file at its end.
#pragma once

// ---- window messages ----
#define WM_NULL 0x0000
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_SIZE 0x0005
#define WM_ACTIVATE 0x0006
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_ERASEBKGND 0x0014
#define WM_SHOWWINDOW 0x0018
#define WM_ACTIVATEAPP 0x001C
#define WM_SETCURSOR 0x0020
#define WM_NCHITTEST 0x0084
#define WM_NCACTIVATE 0x0086
#define WM_INPUT 0x00FF
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define WM_COMMAND 0x0111
#define WM_SYSCOMMAND 0x0112
#define WM_TIMER 0x0113
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_RBUTTONDBLCLK 0x0206
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#define WM_MBUTTONDBLCLK 0x0209
#define WM_MOUSEWHEEL 0x020A
#define WM_POWERBROADCAST 0x0218
#define WM_USER 0x0400
#define WM_APP 0x8000

#define WHEEL_DELTA 120
#define MK_LBUTTON 0x0001
#define MK_RBUTTON 0x0002
#define MK_SHIFT 0x0004
#define MK_CONTROL 0x0008
#define MK_MBUTTON 0x0010

#define SIZE_RESTORED 0
#define SIZE_MINIMIZED 1
#define SIZE_MAXIMIZED 2
#define WA_INACTIVE 0
#define WA_ACTIVE 1
#define WA_CLICKACTIVE 2

#define HTERROR (-2)
#define HTTRANSPARENT (-1)
#define HTNOWHERE 0
#define HTCLIENT 1
#define HTCAPTION 2

#define PBT_APMQUERYSUSPEND 0x0000
#define PBT_APMQUERYSUSPENDFAILED 0x0002
#define PBT_APMSUSPEND 0x0004
#define PBT_APMRESUMESUSPEND 0x0007
#define BROADCAST_QUERY_DENY 0x424D5144

#define SC_SIZE 0xF000
#define SC_MOVE 0xF010
#define SC_MINIMIZE 0xF020
#define SC_MAXIMIZE 0xF030
#define SC_CLOSE 0xF060
#define SC_KEYMENU 0xF100
#define SC_RESTORE 0xF120
#define SC_SCREENSAVE 0xF140
#define SC_MONITORPOWER 0xF170

// ---- window styles ----
#define WS_OVERLAPPED 0x00000000u
#define WS_POPUP 0x80000000u
#define WS_CHILD 0x40000000u
#define WS_MINIMIZE 0x20000000u
#define WS_VISIBLE 0x10000000u
#define WS_DISABLED 0x08000000u
#define WS_CLIPSIBLINGS 0x04000000u
#define WS_CLIPCHILDREN 0x02000000u
#define WS_MAXIMIZE 0x01000000u
#define WS_CAPTION 0x00C00000u
#define WS_BORDER 0x00800000u
#define WS_DLGFRAME 0x00400000u
#define WS_SYSMENU 0x00080000u
#define WS_THICKFRAME 0x00040000u
#define WS_MINIMIZEBOX 0x00020000u
#define WS_MAXIMIZEBOX 0x00010000u
#define WS_OVERLAPPEDWINDOW (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)
#define WS_EX_TOPMOST 0x00000008u
#define WS_EX_APPWINDOW 0x00040000u

#define CS_VREDRAW 0x0001
#define CS_HREDRAW 0x0002
#define CS_DBLCLKS 0x0008
#define CS_OWNDC 0x0020

#define CW_USEDEFAULT ((int)0x80000000)

#define SW_HIDE 0
#define SW_SHOWNORMAL 1
#define SW_NORMAL 1
#define SW_SHOWMINIMIZED 2
#define SW_SHOWMAXIMIZED 3
#define SW_MAXIMIZE 3
#define SW_SHOWNOACTIVATE 4
#define SW_SHOW 5
#define SW_MINIMIZE 6
#define SW_SHOWMINNOACTIVE 7
#define SW_SHOWNA 8
#define SW_RESTORE 9
#define SW_SHOWDEFAULT 10

#define SWP_NOSIZE 0x0001
#define SWP_NOMOVE 0x0002
#define SWP_NOZORDER 0x0004
#define SWP_NOREDRAW 0x0008
#define SWP_NOACTIVATE 0x0010
#define SWP_FRAMECHANGED 0x0020
#define SWP_SHOWWINDOW 0x0040
#define SWP_HIDEWINDOW 0x0080
#define SWP_NOOWNERZORDER 0x0200

#define HWND_TOP ((HWND)0)
#define HWND_BOTTOM ((HWND)1)
#define HWND_TOPMOST ((HWND)-1)
#define HWND_NOTOPMOST ((HWND)-2)
#define HWND_DESKTOP ((HWND)0)

#define GWL_WNDPROC (-4)
#define GWL_HINSTANCE (-6)
#define GWL_HWNDPARENT (-8)
#define GWL_STYLE (-16)
#define GWL_EXSTYLE (-20)
#define GWL_USERDATA (-21)
#define GWLP_WNDPROC (-4)
#define GWLP_USERDATA (-21)
#define GCL_HCURSOR (-12)
#define GCL_HICON (-14)

#define SM_CXSCREEN 0
#define SM_CYSCREEN 1
#define SM_CYCAPTION 4
#define SM_CXBORDER 5
#define SM_CYBORDER 6
#define SM_CXDLGFRAME 7
#define SM_CYDLGFRAME 8
#define SM_CXFULLSCREEN 16
#define SM_CYFULLSCREEN 17
#define SM_CXFRAME 32
#define SM_CYFRAME 33
#define SM_CMONITORS 80

#define SPI_GETSCREENSAVEACTIVE 0x0010
#define SPI_SETSCREENSAVEACTIVE 0x0011

#define PM_NOREMOVE 0x0000
#define PM_REMOVE 0x0001

#define MAKEINTRESOURCEA(i) ((LPSTR)((ULONG_PTR)((WORD)(i))))
#define MAKEINTRESOURCE MAKEINTRESOURCEA
#define IDC_ARROW MAKEINTRESOURCE(32512)
#define IDC_IBEAM MAKEINTRESOURCE(32513)
#define IDC_WAIT MAKEINTRESOURCE(32514)
#define IDC_CROSS MAKEINTRESOURCE(32515)
#define IDI_APPLICATION MAKEINTRESOURCE(32512)

#define MAKEWPARAM(l, h) ((WPARAM)(DWORD)MAKELONG(l, h))
#define MAKELPARAM(l, h) ((LPARAM)(DWORD)MAKELONG(l, h))
#define GET_X_LPARAM(lp) ((int)(short)LOWORD(lp))
#define GET_Y_LPARAM(lp) ((int)(short)HIWORD(lp))
#define GET_WHEEL_DELTA_WPARAM(wp) ((short)HIWORD(wp))

// ---- dialog controls (the launcher window) ----
#define WM_GETTEXT 0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_SETTEXT 0x000C
#define WM_VSCROLL 0x0115
#define BM_GETCHECK 0x00F0
#define BM_SETCHECK 0x00F1
#define BST_UNCHECKED 0
#define BST_CHECKED 1
#define CB_GETCURSEL 0x0147
#define CB_ADDSTRING 0x0143
#define CB_RESETCONTENT 0x014B
#define CB_SETCURSEL 0x014E
#define CBN_SELCHANGE 1
#define CBN_ERR (-1)
#define BN_CLICKED 0
#define BS_PUSHBUTTON 0x00000000u
#define BS_DEFPUSHBUTTON 0x00000001u
#define BS_AUTOCHECKBOX 0x00000003u
#define ES_AUTOHSCROLL 0x00000080u
#define CBS_DROPDOWNLIST 0x00000003u
#define SS_LEFT 0x00000000u
#define WS_TABSTOP 0x00010000u
#define WS_VSCROLL 0x00200000u
#define WS_EX_DLGMODALFRAME 0x00000001u
#define WS_POPUPWINDOW (WS_POPUP | WS_BORDER | WS_SYSMENU)
#define CB_ERR (-1)
#define EM_SETSEL 0x00B1
#define EM_SETLIMITTEXT 0x00C5
#define COLOR_BTNFACE 15
#define COLOR_WINDOW 5
#define IDC_HAND MAKEINTRESOURCE(32649)

typedef struct tagOPENFILENAMEA {
	DWORD lStructSize;
	HWND hwndOwner;
	HINSTANCE hInstance;
	LPCSTR lpstrFilter;
	LPSTR lpstrCustomFilter;
	DWORD nMaxCustFilter;
	DWORD nFilterIndex;
	LPSTR lpstrFile;
	DWORD nMaxFile;
	LPSTR lpstrFileTitle;
	DWORD nMaxFileTitle;
	LPCSTR lpstrInitialDir;
	LPCSTR lpstrTitle;
	DWORD Flags;
	WORD nFileOffset;
	WORD nFileExtension;
	LPCSTR lpstrDefExt;
	LPVOID lCustData;
	DWORD dwHookProc;
	LPCSTR lpTemplateName;
} OPENFILENAMEA, *LPOPENFILENAMEA;
typedef OPENFILENAMEA OPENFILENAME;
typedef LPOPENFILENAMEA LPOPENFILENAME;
#define OFN_FILEMUSTEXIST 0x00001000
#define OFN_PATHMUSTEXIST 0x00000800
#define OFN_EXPLORER 0x00080000
#define OFN_HIDEREADONLY 0x00000004

// ---- raw input ----
#define RID_INPUT 0x10000003
#define RID_HEADER 0x10000005
#define RIM_TYPEMOUSE 0
#define RIM_TYPEKEYBOARD 1
#define RIM_TYPEHID 2
#define RIDEV_REMOVE 0x00000001
#define RIDEV_NOLEGACY 0x00000030
#define RIDEV_INPUTSINK 0x00000100
#define MOUSE_MOVE_RELATIVE 0
#define MOUSE_MOVE_ABSOLUTE 1

// ---- gdi32 ----
#define BI_RGB 0
#define BI_BITFIELDS 3
#define DIB_RGB_COLORS 0
#define WHITE_BRUSH 0
#define LTGRAY_BRUSH 1
#define GRAY_BRUSH 2
#define DKGRAY_BRUSH 3
#define BLACK_BRUSH 4
#define NULL_BRUSH 5
#define SRCCOPY 0x00CC0020

typedef HANDLE HRAWINPUT;
typedef LRESULT (CALLBACK *WNDPROC)(HWND, UINT, WPARAM, LPARAM);

typedef struct tagWNDCLASSA {
	UINT style;
	WNDPROC lpfnWndProc;
	int cbClsExtra;
	int cbWndExtra;
	HINSTANCE hInstance;
	HICON hIcon;
	HCURSOR hCursor;
	HBRUSH hbrBackground;
	LPCSTR lpszMenuName;
	LPCSTR lpszClassName;
} WNDCLASSA, *PWNDCLASSA, *LPWNDCLASSA;

typedef struct tagWNDCLASSW {
	UINT style;
	WNDPROC lpfnWndProc;
	int cbClsExtra;
	int cbWndExtra;
	HINSTANCE hInstance;
	HICON hIcon;
	HCURSOR hCursor;
	HBRUSH hbrBackground;
	LPCWSTR lpszMenuName;
	LPCWSTR lpszClassName;
} WNDCLASSW, *PWNDCLASSW, *LPWNDCLASSW;

typedef struct tagWINDOWPLACEMENT {
	UINT length;
	UINT flags;
	UINT showCmd;
	POINT ptMinPosition;
	POINT ptMaxPosition;
	RECT rcNormalPosition;
} WINDOWPLACEMENT, *PWINDOWPLACEMENT, *LPWINDOWPLACEMENT;

typedef struct tagRAWINPUTDEVICE {
	USHORT usUsagePage;
	USHORT usUsage;
	DWORD dwFlags;
	HWND hwndTarget;
} RAWINPUTDEVICE, *PRAWINPUTDEVICE, *LPRAWINPUTDEVICE;
typedef const RAWINPUTDEVICE *PCRAWINPUTDEVICE;

typedef struct tagRAWINPUTHEADER {
	DWORD dwType;
	DWORD dwSize;
	HANDLE hDevice;
	WPARAM wParam;
} RAWINPUTHEADER, *PRAWINPUTHEADER, *LPRAWINPUTHEADER;

typedef struct tagRAWMOUSE {
	USHORT usFlags;
	union {
		ULONG ulButtons;
		struct { USHORT usButtonFlags; USHORT usButtonData; };
	};
	ULONG ulRawButtons;
	LONG lLastX;
	LONG lLastY;
	ULONG ulExtraInformation;
} RAWMOUSE, *PRAWMOUSE, *LPRAWMOUSE;

typedef struct tagRAWKEYBOARD {
	USHORT MakeCode;
	USHORT Flags;
	USHORT Reserved;
	USHORT VKey;
	UINT Message;
	ULONG ExtraInformation;
} RAWKEYBOARD, *PRAWKEYBOARD, *LPRAWKEYBOARD;

typedef struct tagRAWINPUT {
	RAWINPUTHEADER header;
	union {
		RAWMOUSE mouse;
		RAWKEYBOARD keyboard;
	} data;
} RAWINPUT, *PRAWINPUT, *LPRAWINPUT;

typedef struct _ICONINFO {
	BOOL fIcon;
	DWORD xHotspot;
	DWORD yHotspot;
	HBITMAP hbmMask;
	HBITMAP hbmColor;
} ICONINFO, *PICONINFO;

typedef struct tagBITMAP {
	LONG bmType;
	LONG bmWidth;
	LONG bmHeight;
	LONG bmWidthBytes;
	WORD bmPlanes;
	WORD bmBitsPixel;
	LPVOID bmBits;
} BITMAP, *PBITMAP, *LPBITMAP;

typedef struct tagRGBQUAD {
	BYTE rgbBlue;
	BYTE rgbGreen;
	BYTE rgbRed;
	BYTE rgbReserved;
} RGBQUAD, *LPRGBQUAD;

typedef struct tagBITMAPINFOHEADER {
	DWORD biSize;
	LONG biWidth;
	LONG biHeight;
	WORD biPlanes;
	WORD biBitCount;
	DWORD biCompression;
	DWORD biSizeImage;
	LONG biXPelsPerMeter;
	LONG biYPelsPerMeter;
	DWORD biClrUsed;
	DWORD biClrImportant;
} BITMAPINFOHEADER, *PBITMAPINFOHEADER, *LPBITMAPINFOHEADER;

typedef struct tagBITMAPINFO {
	BITMAPINFOHEADER bmiHeader;
	RGBQUAD bmiColors[1];
} BITMAPINFO, *PBITMAPINFO, *LPBITMAPINFO;

// This structure is written to .bmp files, so it keeps the 14 byte layout of Windows.
#pragma pack(push, 2)
typedef struct tagBITMAPFILEHEADER {
	WORD bfType;
	DWORD bfSize;
	WORD bfReserved1;
	WORD bfReserved2;
	DWORD bfOffBits;
} BITMAPFILEHEADER, *PBITMAPFILEHEADER, *LPBITMAPFILEHEADER;
#pragma pack(pop)

#ifdef __cplusplus
extern "C" {
#endif

// The game loop calls this once per frame on the main thread. It reads the SDL events and
// calls the window procedure with the matching Windows messages.
void ma_user32_PumpEvents(void);

// Window classes and windows. An HWND is the SDL_Window pointer, which is what DXVK native expects.
ATOM RegisterClassA(const WNDCLASSA *pClass);
ATOM RegisterClassW(const WNDCLASSW *pClass);
BOOL UnregisterClassA(LPCSTR pszClassName, HINSTANCE hInstance);
HWND CreateWindowExA(DWORD nExStyle, LPCSTR pszClassName, LPCSTR pszTitle, DWORD nStyle, int nX, int nY, int nWidth, int nHeight, HWND hParent, HMENU hMenu, HINSTANCE hInstance, LPVOID pParam);
HWND CreateWindowExW(DWORD nExStyle, LPCWSTR pszClassName, LPCWSTR pszTitle, DWORD nStyle, int nX, int nY, int nWidth, int nHeight, HWND hParent, HMENU hMenu, HINSTANCE hInstance, LPVOID pParam);
BOOL DestroyWindow(HWND hWnd);
BOOL IsWindow(HWND hWnd);
BOOL ShowWindow(HWND hWnd, int nCmdShow);
BOOL UpdateWindow(HWND hWnd);
BOOL IsIconic(HWND hWnd);
BOOL IsWindowVisible(HWND hWnd);
HWND GetParent(HWND hWnd);
HWND GetDesktopWindow(void);
// The game window is the only window this process has. The class name the
// engine registers ("Fang D3D Window") is matched; the title is ignored
// because the callers pass NULL.
HWND FindWindowA(LPCSTR pszClass, LPCSTR pszName);
HWND GetFocus(void);
HWND SetFocus(HWND hWnd);
HWND GetActiveWindow(void);
HWND GetForegroundWindow(void);
BOOL SetForegroundWindow(HWND hWnd);
BOOL SetWindowTextA(HWND hWnd, LPCSTR pszTitle);

// A window has no frame in this layer: the window rectangle is the client rectangle in screen coordinates.
BOOL GetClientRect(HWND hWnd, LPRECT pRect);
BOOL GetWindowRect(HWND hWnd, LPRECT pRect);
BOOL AdjustWindowRect(LPRECT pRect, DWORD nStyle, BOOL bMenu);
BOOL AdjustWindowRectEx(LPRECT pRect, DWORD nStyle, BOOL bMenu, DWORD nExStyle);
BOOL MoveWindow(HWND hWnd, int nX, int nY, int nWidth, int nHeight, BOOL bRepaint);
BOOL SetWindowPos(HWND hWnd, HWND hWndInsertAfter, int nX, int nY, int nWidth, int nHeight, UINT nFlags);
BOOL GetWindowPlacement(HWND hWnd, WINDOWPLACEMENT *pPlacement);
BOOL SetWindowPlacement(HWND hWnd, const WINDOWPLACEMENT *pPlacement);
BOOL ClientToScreen(HWND hWnd, LPPOINT pPoint);
BOOL ScreenToClient(HWND hWnd, LPPOINT pPoint);
BOOL SetRect(LPRECT pRect, int nLeft, int nTop, int nRight, int nBottom);

// The value is as wide as a pointer, so that a window procedure or a handle fits on arm64.
LONG_PTR GetWindowLongPtrA(HWND hWnd, int nIndex);
LONG_PTR SetWindowLongPtrA(HWND hWnd, int nIndex, LONG_PTR nValue);
LONG GetWindowLongA(HWND hWnd, int nIndex);
LONG SetWindowLongA(HWND hWnd, int nIndex, LONG nValue);
ULONG_PTR SetClassLongPtrA(HWND hWnd, int nIndex, LONG_PTR nValue);

int GetSystemMetrics(int nIndex);
BOOL SystemParametersInfoA(UINT nAction, UINT nParam, PVOID pParam, UINT nWinIni);
HKL GetKeyboardLayout(DWORD nThread);

HCURSOR LoadCursorA(HINSTANCE hInstance, LPCSTR pszName);
HICON LoadIconA(HINSTANCE hInstance, LPCSTR pszName);
HCURSOR SetCursor(HCURSOR hCursor);
HCURSOR GetCursor(void);
int ShowCursor(BOOL bShow);
BOOL GetCursorPos(LPPOINT pPoint);
BOOL SetCursorPos(int nX, int nY);
HWND SetCapture(HWND hWnd);
BOOL ReleaseCapture(void);
HWND GetCapture(void);

// Raw input does not exist here. RegisterRawInputDevices returns FALSE, and the video module
// then reads the mouse with GetCursorPos and SetCursorPos.
BOOL RegisterRawInputDevices(PCRAWINPUTDEVICE pDevices, UINT nCount, UINT nSize);
UINT GetRawInputData(HRAWINPUT hRawInput, UINT nCommand, LPVOID pData, UINT *pnSize, UINT nHeaderSize);

LRESULT DefWindowProcA(HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam);
LRESULT CallWindowProcA(WNDPROC pProc, HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam);
LRESULT SendMessageA(HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam);

// The launcher surface: the launch dialog of main_win.cpp builds common
// controls (STATIC, BUTTON, EDIT, COMBOBOX) as children and drives its own
// message loop. dlgctrl.cpp implements this surface on SDL3 while its window
// is up, and user32_sdl.cpp routes the matching calls there.
HWND GetDlgItem(HWND hDlg, int nID);
BOOL SetDlgItemTextA(HWND hDlg, int nID, LPCSTR pszText);
#define SetDlgItemText SetDlgItemTextA
int GetDlgItemTextA(HWND hDlg, int nID, LPSTR pszOut, int nOutLen);
#define GetDlgItemText GetDlgItemTextA
LRESULT SendDlgItemMessageA(HWND hDlg, int nID, UINT nMsg, WPARAM wParam, LPARAM lParam);
#define SendDlgItemMessage SendDlgItemMessageA
int GetWindowTextA(HWND hWnd, LPSTR pszOut, int nOutLen);
#define GetWindowText GetWindowTextA
int GetWindowTextLengthA(HWND hWnd);
#define GetWindowTextLength GetWindowTextLengthA
BOOL EnableWindow(HWND hWnd, BOOL bEnable);
BOOL InvalidateRect(HWND hWnd, const RECT *pRect, BOOL bErase);
BOOL GetMessageA(LPMSG pMsg, HWND hWnd, int nMin, int nMax);
#define GetMessage GetMessageA
BOOL PeekMessageA(LPMSG pMsg, HWND hWnd, int nMin, int nMax, UINT nRemove);
#define PeekMessage PeekMessageA
BOOL TranslateMessage(const MSG *pMsg);
LRESULT DispatchMessageA(const MSG *pMsg);
#define DispatchMessage DispatchMessageA
void PostQuitMessage(int nResult);
BOOL PostMessageA(HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam);
#define PostMessage PostMessageA
BOOL GetOpenFileNameA(LPOPENFILENAMEA pOfn);
#define GetOpenFileName GetOpenFileNameA
#include "dlgctrl.h" // ma_dlg_* of the launcher, which main_win.cpp drives directly

// GDI does not exist here. GetIconInfo returns FALSE and the other functions return no object,
// so code that builds a cursor image from GDI bitmaps takes its failure path.
BOOL GetIconInfo(HICON hIcon, ICONINFO *pIconInfo);
int GetObjectA(HANDLE hObject, int nBytes, LPVOID pObject);
HDC GetDC(HWND hWnd);
int ReleaseDC(HWND hWnd, HDC hDC);
HDC CreateCompatibleDC(HDC hDC);
BOOL DeleteDC(HDC hDC);
HGDIOBJ SelectObject(HDC hDC, HGDIOBJ hObject);
BOOL DeleteObject(HGDIOBJ hObject);
HGDIOBJ GetStockObject(int nObject);
int GetDIBits(HDC hDC, HBITMAP hBitmap, UINT nStart, UINT nLines, LPVOID pBits, BITMAPINFO *pInfo, UINT nUsage);

#ifdef __cplusplus
}
#endif

#define WNDCLASS WNDCLASSA
#define RegisterClass RegisterClassA
#define UnregisterClass UnregisterClassA
#define CreateWindowA(pszClass, pszTitle, nStyle, nX, nY, nW, nH, hParent, hMenu, hInst, pParam) CreateWindowExA(0, pszClass, pszTitle, nStyle, nX, nY, nW, nH, hParent, hMenu, hInst, pParam)
#define CreateWindowW(pszClass, pszTitle, nStyle, nX, nY, nW, nH, hParent, hMenu, hInst, pParam) CreateWindowExW(0, pszClass, pszTitle, nStyle, nX, nY, nW, nH, hParent, hMenu, hInst, pParam)
#define CreateWindow CreateWindowA
#define CreateWindowEx CreateWindowExA
#define SetWindowText SetWindowTextA
#define GetWindowLongPtr GetWindowLongPtrA
#define SetWindowLongPtr SetWindowLongPtrA
#define GetWindowLong GetWindowLongA
#define SetWindowLong SetWindowLongA
#define SetClassLongPtr SetClassLongPtrA
#define SetClassLong SetClassLongPtrA
#define SystemParametersInfo SystemParametersInfoA
#define LoadCursor LoadCursorA
#define LoadIcon LoadIconA
#define DefWindowProc DefWindowProcA
#define CallWindowProc CallWindowProcA
#define SendMessage SendMessageA
#define GetObject GetObjectA
