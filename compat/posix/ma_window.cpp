// The heap and the stack of the game inside the memory window of the macOS build.
// See ma_window.h for the reason.
//
// The heap is one region that is reserved at the first allocation. Free blocks are kept in
// lists by size class, and a freed block is joined with free neighbours at once.
#include "ma_window.h"

// This file is the one place that must reach the system functions behind the macros of ma_window.h.
#undef malloc
#undef calloc
#undef realloc
#undef strdup
#undef free

#if defined(__APPLE__)
	#include <mach/mach.h>
	#include <mach/mach_vm.h>
	#include <malloc/malloc.h>
#else
	// compat/posix/malloc.h is a stub, and the system header would declare malloc
	// behind the macros again, so the one function that is needed is declared here.
	extern "C" size_t malloc_usable_size( void *pMem );
#endif
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#include <new>

#if defined(MA_LINUX)
// The Linux program links at its low non-PIE base, so the window is [0, 4 GB) and a
// 32-bit value is the address itself. The heap is reserved at 1 GB: above the program
// image and its bss, below the mmap area of the shared libraries.
#define _WINDOW_BASE		0ull
#define _WINDOW_END			0x100000000ull
#define _SCAN_FIRST			0x40000000ull
#define _SCAN_END			0xC0000000ull
#define _SCAN_STEP			0x001000000ull
#else
#define _WINDOW_BASE		0x100000000ull
#define _WINDOW_END			0x200000000ull

// The system loads its shared libraries from 0x180000000 up, and the program image and the
// small-block zones of the system malloc lie just above 4 GB, so the heap goes between them.
#define _SCAN_FIRST			0x110000000ull
#define _SCAN_END			0x180000000ull
#define _SCAN_STEP			0x001000000ull
#endif

#define _STACK_BYTES		( 32u * 1024u * 1024u )

#define _STATE_FREE			0x46524545u
#define _STATE_USED			0x55534544u
#define _STATE_ALIGNED		0x414c4e44u

#define _HEADER_BYTES		16u
#define _MIN_BLOCK_BYTES	32u
#define _BIN_COUNT			32

// Every block starts with this header, and the memory of the caller follows it.
// A pointer with an alignment above 16 has a second header in front of it with the state
// _STATE_ALIGNED, and nBack is then the distance back to the memory of the real block.
struct _Block_t {
	uint32_t nBytes;		// Size of the block with its header
	uint32_t nPrevBytes;	// Size of the block before this one, 0 for the first block
	uint32_t nState;
	uint32_t nBack;
};

struct _FreeLinks_t {
	_Block_t *pNext;
	_Block_t *pPrev;
};

static pthread_mutex_t _Lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *_pArena;
static size_t _nArenaBytes;
static _Block_t *_apBin[_BIN_COUNT];

static inline _FreeLinks_t *_Links( _Block_t *pBlock ) { return (_FreeLinks_t *)( pBlock + 1 ); }
static inline _Block_t *_Next( _Block_t *pBlock ) { return (_Block_t *)( (uint8_t *)pBlock + pBlock->nBytes ); }
static inline _Block_t *_Prev( _Block_t *pBlock ) { return (_Block_t *)( (uint8_t *)pBlock - pBlock->nPrevBytes ); }

static inline int _BinOf( uint32_t nBytes ) {
	return 31 - __builtin_clz( nBytes );
}

static void _Fatal( const char *pszWhat, const void *pAddress ) {
	fprintf( stderr, "[ma] FAILED: memory window: %s (%p)\n", pszWhat, pAddress );
	fflush( stderr );
	abort();
}

static void _BinInsert( _Block_t *pBlock ) {
	int nBin = _BinOf( pBlock->nBytes );
	pBlock->nState = _STATE_FREE;
	_Links( pBlock )->pPrev = NULL;
	_Links( pBlock )->pNext = _apBin[nBin];
	if( _apBin[nBin] ) {
		_Links( _apBin[nBin] )->pPrev = pBlock;
	}
	_apBin[nBin] = pBlock;
}

static void _BinRemove( _Block_t *pBlock ) {
	_FreeLinks_t *pLinks = _Links( pBlock );
	if( pLinks->pPrev ) {
		_Links( pLinks->pPrev )->pNext = pLinks->pNext;
	} else {
		_apBin[_BinOf( pBlock->nBytes )] = pLinks->pNext;
	}
	if( pLinks->pNext ) {
		_Links( pLinks->pNext )->pPrev = pLinks->pPrev;
	}
}

// Reserves the heap. The pages get real memory only when they are first written.
static void _Reserve( void ) {
	static const size_t anBytes[] = { 1024u * 1024u * 1024u, 512u * 1024u * 1024u, 256u * 1024u * 1024u };
	size_t i;

	for( i = 0; i < sizeof(anBytes) / sizeof(anBytes[0]) && !_pArena; i++ ) {
		unsigned long long nAddress;

		for( nAddress = _SCAN_FIRST; nAddress + anBytes[i] <= _SCAN_END; nAddress += _SCAN_STEP ) {
#if defined(__APPLE__)
			mach_vm_address_t nGot = nAddress;

			if( mach_vm_allocate( mach_task_self(), &nGot, anBytes[i], VM_FLAGS_FIXED | VM_MAKE_TAG( VM_MEMORY_APPLICATION_SPECIFIC_1 ) ) == KERN_SUCCESS ) {
				_pArena = (uint8_t *)nGot;
				_nArenaBytes = anBytes[i];
				break;
			}
#else
			// Linux: reserve the range without committing it. The pages get real memory
			// only when they are first written, like the mach reservation above.
			void *pGot = mmap( (void *)nAddress, anBytes[i], PROT_READ | PROT_WRITE,
				MAP_FIXED_NOREPLACE | MAP_NORESERVE | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );

			if( pGot != MAP_FAILED ) {
				_pArena = (uint8_t *)pGot;
				_nArenaBytes = anBytes[i];
				break;
			}
#endif
		}
	}

	if( !_pArena ) {
		_Fatal( "no free address range for the heap", NULL );
	}

	// The last header is a block of size 0 that is always in use, so that a join never
	// reads past the end of the region.
	_Block_t *pFirst = (_Block_t *)_pArena;
	pFirst->nBytes = (uint32_t)( _nArenaBytes - _HEADER_BYTES );
	pFirst->nPrevBytes = 0;
	_BinInsert( pFirst );

	_Block_t *pEnd = _Next( pFirst );
	pEnd->nBytes = 0;
	pEnd->nPrevBytes = pFirst->nBytes;
	pEnd->nState = _STATE_USED;
	pEnd->nBack = 0;
}

static void *_AllocLocked( size_t nBytes ) {
	if( !_pArena ) {
		_Reserve();
	}
	if( nBytes > _nArenaBytes ) {
		return NULL;
	}

	uint32_t nNeed = (uint32_t)( ( nBytes + _HEADER_BYTES + 15u ) & ~(size_t)15u );
	if( nNeed < _MIN_BLOCK_BYTES ) {
		nNeed = _MIN_BLOCK_BYTES;
	}

	_Block_t *pBlock = NULL;
	int nBin;

	// A block in the size class of the request can be too small, so that list is searched.
	// Every block of a higher class is large enough.
	for( pBlock = _apBin[_BinOf( nNeed )]; pBlock; pBlock = _Links( pBlock )->pNext ) {
		if( pBlock->nBytes >= nNeed ) {
			break;
		}
	}
	for( nBin = _BinOf( nNeed ) + 1; !pBlock && nBin < _BIN_COUNT; nBin++ ) {
		pBlock = _apBin[nBin];
	}
	if( !pBlock ) {
		return NULL;
	}

	_BinRemove( pBlock );

	if( pBlock->nBytes - nNeed >= _MIN_BLOCK_BYTES ) {
		_Block_t *pRest = (_Block_t *)( (uint8_t *)pBlock + nNeed );
		pRest->nBytes = pBlock->nBytes - nNeed;
		pRest->nPrevBytes = nNeed;
		pRest->nBack = 0;
		pBlock->nBytes = nNeed;
		_Next( pRest )->nPrevBytes = pRest->nBytes;
		_BinInsert( pRest );
	}

	pBlock->nState = _STATE_USED;
	pBlock->nBack = 0;
	return pBlock + 1;
}

// Returns the block of a pointer that this module returned.
static _Block_t *_BlockOf( void *pMem ) {
	_Block_t *pBlock = (_Block_t *)pMem - 1;

	if( pBlock->nState == _STATE_ALIGNED ) {
		pBlock = (_Block_t *)( (uint8_t *)pMem - pBlock->nBack ) - 1;
	}
	if( pBlock->nState != _STATE_USED ) {
		_Fatal( "free or realloc of a block that is not in use", pMem );
	}
	return pBlock;
}

static inline int _InArena( const void *pMem ) {
	return _pArena && (const uint8_t *)pMem >= _pArena + _HEADER_BYTES && (const uint8_t *)pMem < _pArena + _nArenaBytes;
}

extern "C" size_t ma_window_UsableSize( const void *pMem ) {
	size_t nBytes = 0;

	if( !_InArena( pMem ) ) {
		return 0;
	}

	pthread_mutex_lock( &_Lock );
	const _Block_t *pBlock = (const _Block_t *)pMem - 1;
	if( pBlock->nState == _STATE_ALIGNED ) {
		pBlock = (const _Block_t *)( (const uint8_t *)pMem - pBlock->nBack ) - 1;
	}
	if( pBlock->nState == _STATE_USED ) {
		nBytes = (size_t)( (const uint8_t *)pBlock + pBlock->nBytes - (const uint8_t *)pMem );
	}
	pthread_mutex_unlock( &_Lock );
	return nBytes;
}

#if defined(__APPLE__)
// The heap is also a malloc zone of the system. The system free(), realloc() and malloc_size()
// ask each zone for the owner of a pointer, so a block of this heap that reaches them comes
// back to this module. That happens when code inside the C++ library of the system frees a
// block that inline library code in the program allocated with the operator new below.
static malloc_zone_t _Zone;
static malloc_introspection_t _ZoneIntrospection;
static int _bZoneRegistered;

static size_t _ZoneSize( malloc_zone_t *pZone, const void *pMem ) { return ma_window_UsableSize( pMem ); }
static void *_ZoneMalloc( malloc_zone_t *pZone, size_t nBytes ) { return ma_window_Alloc( nBytes, 16 ); }
static void *_ZoneCalloc( malloc_zone_t *pZone, size_t nCount, size_t nBytes ) { return ma_window_Calloc( nCount, nBytes ); }
static void *_ZoneValloc( malloc_zone_t *pZone, size_t nBytes ) { return ma_window_Alloc( nBytes, (size_t)getpagesize() ); }
static void _ZoneFree( malloc_zone_t *pZone, void *pMem ) { ma_window_Free( pMem ); }
static void *_ZoneRealloc( malloc_zone_t *pZone, void *pMem, size_t nBytes ) { return ma_window_Realloc( pMem, nBytes ); }
static void _ZoneDestroy( malloc_zone_t *pZone ) {}
static void *_ZoneMemalign( malloc_zone_t *pZone, size_t nAlign, size_t nBytes ) { return ma_window_Alloc( nBytes, nAlign ); }
static void _ZoneFreeSized( malloc_zone_t *pZone, void *pMem, size_t nBytes ) { ma_window_Free( pMem ); }
static kern_return_t _ZoneEnumerate( task_t Task, void *pContext, unsigned nTypeMask, vm_address_t nZone, memory_reader_t pFcnReader, vm_range_recorder_t pFcnRecorder ) { return KERN_SUCCESS; }
static size_t _ZoneGoodSize( malloc_zone_t *pZone, size_t nBytes ) { return ( nBytes + 15u ) & ~(size_t)15u; }
static boolean_t _ZoneCheck( malloc_zone_t *pZone ) { return 1; }
static void _ZonePrint( malloc_zone_t *pZone, boolean_t bVerbose ) {}
static void _ZoneLog( malloc_zone_t *pZone, void *pAddress ) {}
static void _ZoneForceLock( malloc_zone_t *pZone ) { pthread_mutex_lock( &_Lock ); }
static void _ZoneForceUnlock( malloc_zone_t *pZone ) { pthread_mutex_unlock( &_Lock ); }
static void _ZoneStatistics( malloc_zone_t *pZone, malloc_statistics_t *pStats ) { memset( pStats, 0, sizeof(*pStats) ); }
static boolean_t _ZoneLocked( malloc_zone_t *pZone ) { return 0; }

static void _RegisterZone( void ) {
	_ZoneIntrospection.enumerator = _ZoneEnumerate;
	_ZoneIntrospection.good_size = _ZoneGoodSize;
	_ZoneIntrospection.check = _ZoneCheck;
	_ZoneIntrospection.print = _ZonePrint;
	_ZoneIntrospection.log = _ZoneLog;
	_ZoneIntrospection.force_lock = _ZoneForceLock;
	_ZoneIntrospection.force_unlock = _ZoneForceUnlock;
	_ZoneIntrospection.statistics = _ZoneStatistics;
	_ZoneIntrospection.zone_locked = _ZoneLocked;

	_Zone.size = _ZoneSize;
	_Zone.malloc = _ZoneMalloc;
	_Zone.calloc = _ZoneCalloc;
	_Zone.valloc = _ZoneValloc;
	_Zone.free = _ZoneFree;
	_Zone.realloc = _ZoneRealloc;
	_Zone.destroy = _ZoneDestroy;
	_Zone.zone_name = "ma_window";
	_Zone.introspect = &_ZoneIntrospection;
	_Zone.version = 8;
	_Zone.memalign = _ZoneMemalign;
	_Zone.free_definite_size = _ZoneFreeSized;
	malloc_zone_register( &_Zone );
}
#endif	// __APPLE__

extern "C" void *ma_window_Alloc( size_t nBytes, size_t nAlign ) {
	void *pMem;
	int bRegisterZone;

	if( nBytes > 0xF0000000u || nAlign > 0x10000000u ) {
		return NULL;
	}

	pthread_mutex_lock( &_Lock );
	if( nAlign <= 16 ) {
		pMem = _AllocLocked( nBytes );
	} else {
		// The second header needs 16 bytes in front of the aligned address.
		uint8_t *pRaw = (uint8_t *)_AllocLocked( nBytes + nAlign + _HEADER_BYTES );
		pMem = NULL;
		if( pRaw ) {
			uintptr_t nAligned = ( (uintptr_t)pRaw + _HEADER_BYTES + nAlign - 1 ) & ~( (uintptr_t)nAlign - 1 );
			_Block_t *pSecond = (_Block_t *)nAligned - 1;
			pSecond->nState = _STATE_ALIGNED;
			pSecond->nBack = (uint32_t)( nAligned - (uintptr_t)pRaw );
			pMem = (void *)nAligned;
		}
	}
#if defined(__APPLE__)
	bRegisterZone = _pArena && !_bZoneRegistered;
	_bZoneRegistered = _bZoneRegistered || bRegisterZone;
#else
	bRegisterZone = 0;
#endif
	pthread_mutex_unlock( &_Lock );

#if defined(__APPLE__)
	if( bRegisterZone ) {
		_RegisterZone();
	}
#else
	(void)bRegisterZone;
#endif

	if( !pMem ) {
		fprintf( stderr, "[ma] FAILED: memory window: out of memory for %zu bytes\n", nBytes );
	}
	return pMem;
}

extern "C" void ma_window_Free( void *pMem ) {
	if( !pMem ) {
		return;
	}

	pthread_mutex_lock( &_Lock );
	if( !_InArena( pMem ) ) {
		pthread_mutex_unlock( &_Lock );
		free( pMem );
		return;
	}

	_Block_t *pBlock = _BlockOf( pMem );
	_Block_t *pNext = _Next( pBlock );

	if( pNext->nState == _STATE_FREE ) {
		_BinRemove( pNext );
		pBlock->nBytes += pNext->nBytes;
	}
	if( pBlock->nPrevBytes ) {
		_Block_t *pPrev = _Prev( pBlock );
		if( pPrev->nState == _STATE_FREE ) {
			_BinRemove( pPrev );
			pPrev->nBytes += pBlock->nBytes;
			pBlock->nState = 0;
			pBlock = pPrev;
		}
	}
	_Next( pBlock )->nPrevBytes = pBlock->nBytes;
	_BinInsert( pBlock );
	pthread_mutex_unlock( &_Lock );
}

extern "C" void *ma_window_Malloc( size_t nBytes ) {
	return ma_window_Alloc( nBytes, 16 );
}

extern "C" void *ma_window_Calloc( size_t nCount, size_t nBytes ) {
	size_t nTotal = nCount * nBytes;
	void *pMem;

	if( nBytes && nTotal / nBytes != nCount ) {
		return NULL;
	}
	pMem = ma_window_Alloc( nTotal, 16 );
	if( pMem ) {
		memset( pMem, 0, nTotal );
	}
	return pMem;
}

extern "C" void *ma_window_Realloc( void *pMem, size_t nBytes ) {
	size_t nOldBytes;
	void *pNew;

	if( !pMem ) {
		return ma_window_Alloc( nBytes, 16 );
	}

	pthread_mutex_lock( &_Lock );
	if( _InArena( pMem ) ) {
		_Block_t *pBlock = _BlockOf( pMem );
		nOldBytes = (size_t)( (uint8_t *)pBlock + pBlock->nBytes - (uint8_t *)pMem );
	} else {
		nOldBytes =
#if defined(__APPLE__)
			malloc_size( pMem );
#else
			malloc_usable_size( pMem );
#endif
	}
	pthread_mutex_unlock( &_Lock );

	pNew = ma_window_Alloc( nBytes, 16 );
	if( pNew ) {
		memcpy( pNew, pMem, nOldBytes < nBytes ? nOldBytes : nBytes );
		ma_window_Free( pMem );
	}
	return pNew;
}

extern "C" char *ma_window_Strdup( const char *pszText ) {
	size_t nBytes = strlen( pszText ) + 1;
	char *pszCopy = (char *)ma_window_Alloc( nBytes, 16 );

	if( pszCopy ) {
		memcpy( pszCopy, pszText, nBytes );
	}
	return pszCopy;
}

#define _OUTSIDE_FIRST		0xF0000000u
#define _OUTSIDE_MAX		( 1u << 20 )
#define _OUTSIDE_HASH_SLOTS	( 1u << 21 )

static pthread_mutex_t _OutsideLock = PTHREAD_MUTEX_INITIALIZER;
static const void **_apOutsideTarget;		// The address of each number, in the order of first use.
static uint32_t *_anOutsideHash;			// An open hash table from an address to its number plus one.
static uint32_t _nOutsideCount;

extern "C" uint32_t ma_window_OutsideHandle( const void *pTarget ) {
	uint32_t nSlot, nIndex;

	pthread_mutex_lock( &_OutsideLock );
	if( !_apOutsideTarget ) {
		_apOutsideTarget = (const void **)calloc( _OUTSIDE_MAX, sizeof(void *) );
		_anOutsideHash = (uint32_t *)calloc( _OUTSIDE_HASH_SLOTS, sizeof(uint32_t) );
		if( !_apOutsideTarget || !_anOutsideHash ) {
			_Fatal( "no memory for the table of outside addresses", pTarget );
		}
	}

	nSlot = (uint32_t)( ( (uintptr_t)pTarget >> 4 ) * 0x9E3779B1u ) & ( _OUTSIDE_HASH_SLOTS - 1 );
	while( _anOutsideHash[nSlot] && _apOutsideTarget[_anOutsideHash[nSlot] - 1] != pTarget ) {
		nSlot = ( nSlot + 1 ) & ( _OUTSIDE_HASH_SLOTS - 1 );
	}
	if( !_anOutsideHash[nSlot] ) {
		if( _nOutsideCount >= _OUTSIDE_MAX ) {
			_Fatal( "the table of outside addresses is full", pTarget );
		}
		_apOutsideTarget[_nOutsideCount] = pTarget;
		_anOutsideHash[nSlot] = ++_nOutsideCount;
	}
	nIndex = _anOutsideHash[nSlot] - 1;
	pthread_mutex_unlock( &_OutsideLock );
	return _OUTSIDE_FIRST + nIndex;
}

extern "C" void *ma_window_OutsideTarget( uint32_t nHandle ) {
	void *pTarget;

	pthread_mutex_lock( &_OutsideLock );
	if( nHandle < _OUTSIDE_FIRST || nHandle - _OUTSIDE_FIRST >= _nOutsideCount ) {
		_Fatal( "a 4-byte pointer field holds a number that no outside address has", (void *)(uintptr_t)nHandle );
	}
	pTarget = (void *)_apOutsideTarget[nHandle - _OUTSIDE_FIRST];
	pthread_mutex_unlock( &_OutsideLock );
	return pTarget;
}

extern "C" int ma_window_Contains( const void *pAddress ) {
	return (uintptr_t)pAddress >= _WINDOW_BASE && (uintptr_t)pAddress < _WINDOW_END;
}

// ma_window_CallOnStack( pStackTop, pFcn, pArg ) moves the stack pointer to pStackTop, calls
// pFcn( pArg ), moves the stack pointer back and returns the result of pFcn.
extern "C" int ma_window_CallOnStack( void *pStackTop, int (*pFcn)( void *pArg ), void *pArg );
#if defined(__APPLE__) && defined(__aarch64__)
__asm__(
	".text\n"
	".globl _ma_window_CallOnStack\n"
	".p2align 2\n"
	"_ma_window_CallOnStack:\n"
	"	stp x29, x30, [sp, #-32]!\n"
	"	mov x29, sp\n"
	"	str x19, [sp, #16]\n"
	"	mov x19, sp\n"
	"	mov sp, x0\n"
	"	mov x0, x2\n"
	"	blr x1\n"
	"	mov sp, x19\n"
	"	ldr x19, [sp, #16]\n"
	"	ldp x29, x30, [sp], #32\n"
	"	ret\n"
);
#elif defined(__aarch64__)
// Linux aarch64 uses the ELF symbol name. The hint instruction is bti c: a NOP on
// cores without branch target identification, and valid as the landing pad on cores
// that use it. The stack pointer must stay 16-byte aligned, and _STACK_BYTES is.
__asm__(
	".text\n"
	".globl ma_window_CallOnStack\n"
	".p2align 2\n"
	".type ma_window_CallOnStack, %function\n"
	"ma_window_CallOnStack:\n"
	"	hint #34\n"
	"	stp x29, x30, [sp, #-32]!\n"
	"	mov x29, sp\n"
	"	str x19, [sp, #16]\n"
	"	mov x19, sp\n"
	"	mov sp, x0\n"
	"	mov x0, x2\n"
	"	blr x1\n"
	"	mov sp, x19\n"
	"	ldr x19, [sp, #16]\n"
	"	ldp x29, x30, [sp], #32\n"
	"	ret\n"
);
#elif defined(__x86_64__)
// The System V ABI passes pStackTop in %rdi, pFcn in %rsi and pArg in %rdx. The
// caller keeps the stack 16-byte aligned, so pStackTop is 16-byte aligned too
// and the %rsp at the call below is aligned as the ABI requires.
__asm__(
	".text\n"
	".globl ma_window_CallOnStack\n"
	".p2align 2\n"
	"ma_window_CallOnStack:\n"
	"	pushq %rbp\n"
	"	movq %rsp, %rbp\n"
	"	pushq %rbx\n"
	"	movq %rsp, %rbx\n"
	"	movq %rdi, %rsp\n"
	"	movq %rdx, %rdi\n"
	"	callq *%rsi\n"
	"	movq %rbx, %rsp\n"
	"	popq %rbx\n"
	"	popq %rbp\n"
	"	ret\n"
);
#else
	#error "ma_window_CallOnStack has no assembly for this platform"
#endif

extern "C" int ma_window_RunOnWindowStack( int (*pFcn)( void *pArg ), void *pArg ) {
	size_t nPageBytes = (size_t)getpagesize();
	uint8_t *pStack = (uint8_t *)ma_window_Alloc( _STACK_BYTES, nPageBytes );

	if( !pStack ) {
		return 1;
	}

	// The lowest page is made unreadable, so that a stack overflow stops the program
	// instead of writing into the heap.
	mprotect( pStack, nPageBytes, PROT_NONE );

	return ma_window_CallOnStack( pStack + _STACK_BYTES, pFcn, pArg );
}

static int _nSelfCheckData;

extern "C" int ma_window_SelfCheck( void ) {
	int nStackData = 0;
	void *pHeap = ma_window_Alloc( 64, 16 );
	void *pLargeHeap = ma_window_Alloc( 8u * 1024u * 1024u, 16 );
	const void *apAddress[] = { (const void *)&ma_window_SelfCheck, &_nSelfCheckData, &nStackData, pHeap, pLargeHeap };
	static const char *apszName[] = { "code", "data", "stack", "heap", "large heap" };
	int bGood = 1;
	size_t i;

	for( i = 0; i < sizeof(apAddress) / sizeof(apAddress[0]); i++ ) {
		if( !ma_window_Contains( apAddress[i] ) ) {
			fprintf( stderr, "[ma] FAILED: memory window: %s is at %p, outside 4 GB to 8 GB\n", apszName[i], apAddress[i] );
			bGood = 0;
		}
	}
	printf( "[ma] memory window: code %p data %p stack %p heap %p, heap region %p + %zu MB\n",
		apAddress[0], apAddress[1], apAddress[2], apAddress[3], (void *)_pArena, _nArenaBytes >> 20 );

	ma_window_Free( pLargeHeap );
	ma_window_Free( pHeap );
	return bGood;
}

// These replace the global operators for the program only. CMake links the program with
// -unexported_symbol for them, so the system libraries and DXVK keep the operators of the
// C++ library. A block can still cross between the two sets of operators, for example in a
// std::string. Both directions are safe: ma_window_Free() passes a foreign block to the
// system, and the malloc zone above brings a block of this heap back from the system.

void *operator new( size_t nBytes ) {
	void *pMem = ma_window_Alloc( nBytes, 16 );
	if( !pMem ) {
		_Fatal( "operator new failed", NULL );
	}
	return pMem;
}
void *operator new[]( size_t nBytes ) { return operator new( nBytes ); }
void *operator new( size_t nBytes, const std::nothrow_t & ) noexcept { return ma_window_Alloc( nBytes, 16 ); }
void *operator new[]( size_t nBytes, const std::nothrow_t & ) noexcept { return ma_window_Alloc( nBytes, 16 ); }
void operator delete( void *pMem ) noexcept { ma_window_Free( pMem ); }
void operator delete[]( void *pMem ) noexcept { ma_window_Free( pMem ); }
void operator delete( void *pMem, const std::nothrow_t & ) noexcept { ma_window_Free( pMem ); }
void operator delete[]( void *pMem, const std::nothrow_t & ) noexcept { ma_window_Free( pMem ); }
