// The launcher window layer: the Win32 common-control subset that the launch
// dialog of main_win.cpp builds itself with. The controls are drawn with SDL3
// and live on their own top-level window, which shares nothing with the game
// window of user32_sdl.cpp. dlgctrl.cpp implements this module.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <SDL3/SDL.h>

// The launcher layer answers these calls while its window is up.
BOOL ma_dlg_IsUp( void );
void ma_dlg_RegisterProc( LPCSTR pszClassName, WNDPROC pFcnProc );
HWND ma_dlg_CreateWindow( DWORD nExStyle, LPCSTR pszClassName, LPCSTR pszTitle,
	DWORD nStyle, int nX, int nY, int nWidth, int nHeight, HMENU hMenu );
BOOL ma_dlg_DestroyWindow( HWND hWnd );
HWND ma_dlg_GetDlgItem( HWND hwndDlg, int nID );
BOOL ma_dlg_SetDlgItemTextA( HWND hwndDlg, int nID, LPCSTR pszText );
int ma_dlg_GetDlgItemTextA( HWND hwndDlg, int nID, LPSTR pszOut, int nOutLen );
LRESULT ma_dlg_SendDlgItemMessageA( HWND hwndDlg, int nID, UINT nMsg, WPARAM wParam, LPARAM lParam );
LRESULT ma_dlg_SendMessage( HWND hWnd, UINT nMsg, WPARAM wParam, LPARAM lParam );
BOOL ma_dlg_EnableWindow( HWND hWnd, BOOL bEnable );
void ma_dlg_BeginUpdate( void );
void ma_dlg_EndUpdate( void );
BOOL ma_dlg_ShowWindow( HWND hWnd, int nCmdShow );
BOOL ma_dlg_IsWindowVisible( HWND hWnd );
BOOL ma_dlg_SetWindowPos( HWND hWnd, HWND hWndInsertAfter, int nX, int nY, int nW, int nH, UINT nFlags );
int ma_dlg_GetWindowTextA( HWND hWnd, LPSTR pszOut, int nOutLen );
BOOL ma_dlg_SetWindowTextA( HWND hWnd, LPCSTR pszText );
BOOL ma_dlg_UpdateWindow( HWND hWnd );
BOOL ma_dlg_IsWindow( HWND hWnd );
BOOL ma_dlg_GetMessage( MSG *pMsg, HWND hWnd, int nMin, int nMax );
BOOL ma_dlg_PeekMessage( MSG *pMsg, HWND hWnd, int nMin, int nMax, UINT nRemove );
void ma_dlg_TranslateMessage( const MSG *pMsg );
void ma_dlg_DispatchMessage( const MSG *pMsg );
void ma_dlg_PostQuitMessage( int nResult );
void ma_dlg_HandleEvent( const SDL_Event *pEvent );
void ma_dlg_Pump( void );
BOOL ma_dlg_GetOpenFileNameA( LPOPENFILENAMEA pOfn );
BOOL ma_dlg_GetOpenFolderNameA( char *pszOut, int nOutLen, LPCSTR pszTitle );

#ifdef __cplusplus
}
#endif