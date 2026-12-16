// The memory window of the 64-bit macOS build.
//
// The game keeps pointers in 32-bit values (handles, script cells, pointer fields of the disc
// data). The macOS build keeps those 32-bit values and puts everything they can point at
// between 4 GB and 8 GB: the program image is loaded there by the system, and this module
// supplies the heap and the stack of the game there. fang_Ptr() in fang.h turns the low 32 bits
// back into a pointer.
//
// CMake force-includes this header in every source file of the macOS build, so that malloc and
// its relatives in the game and its libraries allocate inside the window.
#ifndef _MA_WINDOW_H_
#define _MA_WINDOW_H_ 1

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
#include <cstdlib>
#include <cstring>
extern "C" {
#endif

// Memory from these functions lies inside the window. ma_window_Free() and ma_window_Realloc()
// also accept memory that the system malloc returned, and hand it back to the system.
void *ma_window_Alloc( size_t nBytes, size_t nAlign );
void *ma_window_Malloc( size_t nBytes );
void *ma_window_Calloc( size_t nCount, size_t nBytes );
void *ma_window_Realloc( void *pMem, size_t nBytes );
char *ma_window_Strdup( const char *pszText );
void ma_window_Free( void *pMem );

// Returns the number of bytes from pMem to the end of its block, or 0 when pMem is not a
// block of this heap that is in use.
size_t ma_window_UsableSize( const void *pMem );

// A 4-byte pointer field cannot hold an address outside the window, such as a Direct3D object
// of DXVK. ma_window_OutsideHandle() gives such an address a number at or above 0xF0000000 that
// the field stores instead, and ma_window_OutsideTarget() returns the address of a number. One
// address always gets the same number, and a number stays valid until the program ends.
uint32_t ma_window_OutsideHandle( const void *pTarget );
void *ma_window_OutsideTarget( uint32_t nHandle );

// Returns 1 when the address lies between 4 GB and 8 GB.
int ma_window_Contains( const void *pAddress );

// Calls pFcn( pArg ) on a stack inside the window and returns its result. The main thread of a
// macOS process starts on a stack far above 8 GB, so main() runs the game through this call.
int ma_window_RunOnWindowStack( int (*pFcn)( void *pArg ), void *pArg );

// Checks that code, data, stack and heap of the caller lie inside the window. Prints the
// addresses and returns 0 when one does not.
int ma_window_SelfCheck( void );

#ifdef __cplusplus
}
namespace std {
	using ::ma_window_Malloc;
	using ::ma_window_Calloc;
	using ::ma_window_Realloc;
	using ::ma_window_Strdup;
	using ::ma_window_Free;
}
#endif

#define malloc		ma_window_Malloc
#define calloc		ma_window_Calloc
#define realloc		ma_window_Realloc
#define strdup		ma_window_Strdup
#define free		ma_window_Free

#endif
