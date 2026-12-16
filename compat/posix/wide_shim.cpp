//////////////////////////////////////////////////////////////////////////////////////
// wide_shim.cpp - Wide string functions with 16-bit characters for the macOS build.
//
// The macOS build compiles with -fshort-wchar, and the wide functions of the macOS C
// library expect 32-bit characters. windows.h maps the names that the engine calls
// (wcslen, _snwprintf ...) to the ma_ functions in this file.
//////////////////////////////////////////////////////////////////////////////////////

#include <windows.h>


//////////////////////////////////////////////////////////////////////////////////////
// Local Definitions:
//////////////////////////////////////////////////////////////////////////////////////

#define _NUMBER_BUFFER_BYTES	512
#define _MAX_NUMBER_FIELD		400		// Largest width or precision of a numeric conversion

typedef enum {
	_LENGTH_NONE,
	_LENGTH_SHORT,
	_LENGTH_LONG,
	_LENGTH_64
} _Length_e;

typedef struct {
	WCHAR *pDst;
	size_t nCount;		// Characters that fit in pDst
	size_t nTotal;		// Characters that the format has produced
} _Output_t;


//////////////////////////////////////////////////////////////////////////////////////
// Local Functions:
//////////////////////////////////////////////////////////////////////////////////////

static inline WCHAR _ToLower( WCHAR c ) {
	return ( c >= L'A' && c <= L'Z' ) ? (WCHAR)( c + ( L'a' - L'A' ) ) : c;
}

static inline WCHAR _ToUpper( WCHAR c ) {
	return ( c >= L'a' && c <= L'z' ) ? (WCHAR)( c - ( L'a' - L'A' ) ) : c;
}

static inline void _Put( _Output_t *pOut, WCHAR c ) {
	if( pOut->nTotal < pOut->nCount ) {
		pOut->pDst[ pOut->nTotal ] = c;
	}
	pOut->nTotal++;
}

static void _PutPad( _Output_t *pOut, int nPad ) {
	for( ; nPad > 0; nPad-- ) {
		_Put( pOut, L' ' );
	}
}

static void _PutWide( _Output_t *pOut, const WCHAR *pwsz, int nLen, int nWidth, BOOL bLeft ) {
	int i;

	if( !bLeft ) {
		_PutPad( pOut, nWidth - nLen );
	}
	for( i = 0; i < nLen; i++ ) {
		_Put( pOut, pwsz[ i ] );
	}
	if( bLeft ) {
		_PutPad( pOut, nWidth - nLen );
	}
}

static void _PutNarrow( _Output_t *pOut, const char *psz, int nLen, int nWidth, BOOL bLeft ) {
	int i;

	if( !bLeft ) {
		_PutPad( pOut, nWidth - nLen );
	}
	for( i = 0; i < nLen; i++ ) {
		_Put( pOut, (WCHAR)(unsigned char)psz[ i ] );
	}
	if( bLeft ) {
		_PutPad( pOut, nWidth - nLen );
	}
}

// Builds the snprintf format of one numeric conversion: flags, width, precision, length and type.
static void _BuildNumberFormat( char *pszFormat, const char *pszFlags, int nWidth, int nPrecision, const char *pszLength, char cType ) {
	char *p = pszFormat;

	*p++ = '%';
	while( *pszFlags ) {
		*p++ = *pszFlags++;
	}
	if( nWidth >= 0 ) {
		p += sprintf( p, "%d", ( nWidth > _MAX_NUMBER_FIELD ) ? _MAX_NUMBER_FIELD : nWidth );
	}
	if( nPrecision >= 0 ) {
		p += sprintf( p, ".%d", ( nPrecision > _MAX_NUMBER_FIELD ) ? _MAX_NUMBER_FIELD : nPrecision );
	}
	while( *pszLength ) {
		*p++ = *pszLength++;
	}
	*p++ = cType;
	*p = 0;
}


//////////////////////////////////////////////////////////////////////////////////////
// Narrow string functions of the MSVC C runtime:
//////////////////////////////////////////////////////////////////////////////////////

char *ma_itoa( int nValue, char *pszDest, int nRadix ) {
	char szDigits[ 40 ];
	int nDigits = 0;
	unsigned int nRemain;
	char *p = pszDest;

	if( nRadix < 2 || nRadix > 36 ) {
		*pszDest = 0;
		return pszDest;
	}

	// MSVC writes a minus sign for radix 10 only, and prints the bit pattern for every other radix.
	if( nRadix == 10 && nValue < 0 ) {
		*p++ = '-';
		nRemain = 0u - (unsigned int)nValue;
	} else {
		nRemain = (unsigned int)nValue;
	}

	do {
		unsigned int nDigit = nRemain % (unsigned int)nRadix;
		szDigits[ nDigits++ ] = (char)( ( nDigit < 10 ) ? ( '0' + nDigit ) : ( 'a' + nDigit - 10 ) );
		nRemain /= (unsigned int)nRadix;
	} while( nRemain );

	while( nDigits ) {
		*p++ = szDigits[ --nDigits ];
	}
	*p = 0;

	return pszDest;
}

char *ma_strupr( char *psz ) {
	char *p;

	for( p = psz; *p; p++ ) {
		if( *p >= 'a' && *p <= 'z' ) {
			*p = (char)( *p - ( 'a' - 'A' ) );
		}
	}
	return psz;
}

char *ma_strlwr( char *psz ) {
	char *p;

	for( p = psz; *p; p++ ) {
		if( *p >= 'A' && *p <= 'Z' ) {
			*p = (char)( *p + ( 'a' - 'A' ) );
		}
	}
	return psz;
}


//////////////////////////////////////////////////////////////////////////////////////
// Wide string functions:
//////////////////////////////////////////////////////////////////////////////////////

#undef wcslen

// clang replaces a loop that looks for the end of a wide string with a call to wcslen(), in
// this file and in every engine file. The wcslen() of the macOS C library reads 32-bit
// characters, so this 16-bit definition takes those calls for the whole executable. The
// attribute keeps clang from replacing the loop below with a call to this same function.
extern "C" __attribute__((no_builtin("wcslen"))) size_t wcslen( const wchar_t *psz ) {
	const wchar_t *p = psz;

	while( *p ) {
		p++;
	}
	return (size_t)( p - psz );
}

size_t ma_wcslen( const WCHAR *psz ) {
	return wcslen( psz );
}

WCHAR *ma_wcscpy( WCHAR *pDst, const WCHAR *pSrc ) {
	WCHAR *p = pDst;

	while( ( *p++ = *pSrc++ ) != 0 ) {
	}
	return pDst;
}

WCHAR *ma_wcsncpy( WCHAR *pDst, const WCHAR *pSrc, size_t n ) {
	size_t i = 0;

	for( ; i < n && pSrc[ i ]; i++ ) {
		pDst[ i ] = pSrc[ i ];
	}
	for( ; i < n; i++ ) {
		pDst[ i ] = 0;
	}
	return pDst;
}

WCHAR *ma_wcscat( WCHAR *pDst, const WCHAR *pSrc ) {
	ma_wcscpy( pDst + ma_wcslen( pDst ), pSrc );
	return pDst;
}

WCHAR *ma_wcsncat( WCHAR *pDst, const WCHAR *pSrc, size_t n ) {
	WCHAR *p = pDst + ma_wcslen( pDst );

	for( ; n && *pSrc; n-- ) {
		*p++ = *pSrc++;
	}
	*p = 0;
	return pDst;
}

int ma_wcscmp( const WCHAR *a, const WCHAR *b ) {
	while( *a && *a == *b ) {
		a++;
		b++;
	}
	return (int)*a - (int)*b;
}

int ma_wcsncmp( const WCHAR *a, const WCHAR *b, size_t n ) {
	for( ; n; n--, a++, b++ ) {
		if( *a != *b ) {
			return (int)*a - (int)*b;
		}
		if( !*a ) {
			break;
		}
	}
	return 0;
}

int ma_wcsicmp( const WCHAR *a, const WCHAR *b ) {
	while( *a && _ToLower( *a ) == _ToLower( *b ) ) {
		a++;
		b++;
	}
	return (int)_ToLower( *a ) - (int)_ToLower( *b );
}

int ma_wcsnicmp( const WCHAR *a, const WCHAR *b, size_t n ) {
	for( ; n; n--, a++, b++ ) {
		if( _ToLower( *a ) != _ToLower( *b ) ) {
			return (int)_ToLower( *a ) - (int)_ToLower( *b );
		}
		if( !*a ) {
			break;
		}
	}
	return 0;
}

WCHAR *ma_wcschr( const WCHAR *psz, WCHAR c ) {
	for( ; ; psz++ ) {
		if( *psz == c ) {
			return (WCHAR *)psz;
		}
		if( !*psz ) {
			return NULL;
		}
	}
}

WCHAR *ma_wcsrchr( const WCHAR *psz, WCHAR c ) {
	const WCHAR *pFound = NULL;

	for( ; ; psz++ ) {
		if( *psz == c ) {
			pFound = psz;
		}
		if( !*psz ) {
			return (WCHAR *)pFound;
		}
	}
}

WCHAR *ma_wcsstr( const WCHAR *psz, const WCHAR *pszFind ) {
	size_t nFindLen = ma_wcslen( pszFind );

	if( !nFindLen ) {
		return (WCHAR *)psz;
	}
	for( ; *psz; psz++ ) {
		if( *psz == *pszFind && !ma_wcsncmp( psz, pszFind, nFindLen ) ) {
			return (WCHAR *)psz;
		}
	}
	return NULL;
}

WCHAR *ma_wcsupr( WCHAR *psz ) {
	WCHAR *p;

	for( p = psz; *p; p++ ) {
		*p = _ToUpper( *p );
	}
	return psz;
}

WCHAR *ma_wcslwr( WCHAR *psz ) {
	WCHAR *p;

	for( p = psz; *p; p++ ) {
		*p = _ToLower( *p );
	}
	return psz;
}

int ma_wtoi( const WCHAR *psz ) {
	BOOL bNegative = FALSE;
	unsigned int nValue = 0;

	while( *psz == L' ' || ( *psz >= L'\t' && *psz <= L'\r' ) ) {
		psz++;
	}
	if( *psz == L'-' || *psz == L'+' ) {
		bNegative = ( *psz == L'-' );
		psz++;
	}
	while( *psz >= L'0' && *psz <= L'9' ) {
		nValue = nValue * 10u + (unsigned int)( *psz - L'0' );
		psz++;
	}
	return bNegative ? (int)( 0u - nValue ) : (int)nValue;
}

double ma_wtof( const WCHAR *psz ) {
	char szNumber[ 128 ];
	int nLen = 0;

	while( *psz == L' ' || ( *psz >= L'\t' && *psz <= L'\r' ) ) {
		psz++;
	}
	while( nLen < (int)sizeof( szNumber ) - 1 && *psz < 0x80 && *psz && strchr( "+-.0123456789eEdD", (char)*psz ) ) {
		// MSVC accepts d and D as the exponent letter.
		szNumber[ nLen++ ] = ( *psz == L'd' || *psz == L'D' ) ? 'e' : (char)*psz;
		psz++;
	}
	szNumber[ nLen ] = 0;
	return strtod( szNumber, NULL );
}


//////////////////////////////////////////////////////////////////////////////////////
// The printf family with the MSVC rules:
//////////////////////////////////////////////////////////////////////////////////////

int ma_vsnwprintf( WCHAR *pDst, size_t nCount, const WCHAR *pszFormat, va_list Args ) {
	_Output_t Out;
	const WCHAR *p = pszFormat;
	char szFormat[ 48 ];
	char szNumber[ _NUMBER_BUFFER_BYTES ];

	Out.pDst = pDst;
	Out.nCount = pDst ? nCount : 0;
	Out.nTotal = 0;

	while( *p ) {
		char szFlags[ 8 ];
		int nFlags = 0;
		BOOL bLeft = FALSE;
		int nWidth = -1;
		int nPrecision = -1;
		_Length_e nLength = _LENGTH_NONE;
		WCHAR cType;

		if( *p != L'%' ) {
			_Put( &Out, *p++ );
			continue;
		}
		p++;
		if( *p == L'%' ) {
			_Put( &Out, *p++ );
			continue;
		}

		// Flags.
		for( ; *p == L'-' || *p == L'+' || *p == L' ' || *p == L'#' || *p == L'0'; p++ ) {
			szFlags[ nFlags ] = 0;
			if( nFlags < 5 && !strchr( szFlags, (char)*p ) ) {
				szFlags[ nFlags++ ] = (char)*p;
			}
			if( *p == L'-' ) {
				bLeft = TRUE;
			}
		}
		szFlags[ nFlags ] = 0;

		// Width.
		if( *p == L'*' ) {
			nWidth = va_arg( Args, int );
			if( nWidth < 0 ) {
				nWidth = -nWidth;
				if( !bLeft ) {
					bLeft = TRUE;
					szFlags[ nFlags++ ] = '-';
					szFlags[ nFlags ] = 0;
				}
			}
			p++;
		} else if( *p >= L'0' && *p <= L'9' ) {
			nWidth = 0;
			while( *p >= L'0' && *p <= L'9' ) {
				nWidth = ( nWidth < 100000 ) ? ( nWidth * 10 + ( *p - L'0' ) ) : nWidth;
				p++;
			}
		}

		// Precision.
		if( *p == L'.' ) {
			p++;
			nPrecision = 0;
			if( *p == L'*' ) {
				nPrecision = va_arg( Args, int );
				if( nPrecision < 0 ) {
					nPrecision = -1;
				}
				p++;
			} else {
				while( *p >= L'0' && *p <= L'9' ) {
					nPrecision = ( nPrecision < 100000 ) ? ( nPrecision * 10 + ( *p - L'0' ) ) : nPrecision;
					p++;
				}
			}
		}

		// Length. A long is 32 bits wide in MSVC, so l does not make an integer wider.
		if( *p == L'h' ) {
			nLength = _LENGTH_SHORT;
			p += ( p[ 1 ] == L'h' ) ? 2 : 1;
		} else if( *p == L'l' ) {
			if( p[ 1 ] == L'l' ) {
				nLength = _LENGTH_64;
				p += 2;
			} else {
				nLength = _LENGTH_LONG;
				p++;
			}
		} else if( *p == L'w' ) {
			nLength = _LENGTH_LONG;
			p++;
		} else if( *p == L'L' ) {
			p++;
		} else if( *p == L'I' ) {
			if( p[ 1 ] == L'6' && p[ 2 ] == L'4' ) {
				nLength = _LENGTH_64;
				p += 3;
			} else if( p[ 1 ] == L'3' && p[ 2 ] == L'2' ) {
				p += 3;
			} else {
				nLength = _LENGTH_64;
				p++;
			}
		} else if( *p == L'z' || *p == L'j' || *p == L't' ) {
			nLength = _LENGTH_64;
			p++;
		}

		cType = *p;
		if( !cType ) {
			break;
		}
		p++;

		switch( cType ) {
		case L'd':
		case L'i': {
			long long nValue;

			if( nLength == _LENGTH_64 ) {
				nValue = va_arg( Args, long long );
			} else if( nLength == _LENGTH_SHORT ) {
				nValue = (short)va_arg( Args, int );
			} else {
				nValue = va_arg( Args, int );
			}
			_BuildNumberFormat( szFormat, szFlags, nWidth, nPrecision, "ll", 'd' );
			_PutNarrow( &Out, szNumber, snprintf( szNumber, sizeof( szNumber ), szFormat, nValue ), 0, FALSE );
			break;
		}

		case L'u':
		case L'x':
		case L'X':
		case L'o': {
			unsigned long long nValue;

			if( nLength == _LENGTH_64 ) {
				nValue = va_arg( Args, unsigned long long );
			} else if( nLength == _LENGTH_SHORT ) {
				nValue = (unsigned short)va_arg( Args, unsigned int );
			} else {
				nValue = va_arg( Args, unsigned int );
			}
			_BuildNumberFormat( szFormat, szFlags, nWidth, nPrecision, "ll", (char)cType );
			_PutNarrow( &Out, szNumber, snprintf( szNumber, sizeof( szNumber ), szFormat, nValue ), 0, FALSE );
			break;
		}

		case L'e':
		case L'E':
		case L'f':
		case L'g':
		case L'G':
		case L'a':
		case L'A': {
			double fValue = va_arg( Args, double );
			int nLen;

			_BuildNumberFormat( szFormat, szFlags, nWidth, nPrecision, "", (char)cType );
			nLen = snprintf( szNumber, sizeof( szNumber ), szFormat, fValue );
			if( nLen < (int)sizeof( szNumber ) ) {
				_PutNarrow( &Out, szNumber, nLen, 0, FALSE );
			} else {
				// A %f of a very large value is longer than the fixed buffer.
				char *pszLong = (char *)malloc( (size_t)nLen + 1 );
				if( pszLong ) {
					snprintf( pszLong, (size_t)nLen + 1, szFormat, fValue );
					_PutNarrow( &Out, pszLong, nLen, 0, FALSE );
					free( pszLong );
				}
			}
			break;
		}

		case L'p': {
			void *pValue = va_arg( Args, void * );

			_PutNarrow( &Out, szNumber, snprintf( szNumber, sizeof( szNumber ), "%0*llX", (int)( sizeof( void * ) * 2 ), (unsigned long long)(uintptr_t)pValue ), nWidth, bLeft );
			break;
		}

		case L'c':
		case L'C': {
			int nChar = va_arg( Args, int );
			BOOL bWide = ( cType == L'c' ) ? ( nLength != _LENGTH_SHORT ) : ( nLength == _LENGTH_LONG );

			if( bWide ) {
				WCHAR wc = (WCHAR)nChar;
				_PutWide( &Out, &wc, 1, nWidth, bLeft );
			} else {
				char c = (char)nChar;
				_PutNarrow( &Out, &c, 1, nWidth, bLeft );
			}
			break;
		}

		case L's':
		case L'S': {
			BOOL bWide = ( cType == L's' ) ? ( nLength != _LENGTH_SHORT ) : ( nLength == _LENGTH_LONG );
			int nLen = 0;

			if( bWide ) {
				const WCHAR *pwsz = va_arg( Args, const WCHAR * );

				if( !pwsz ) {
					pwsz = L"(null)";
				}
				while( pwsz[ nLen ] && ( nPrecision < 0 || nLen < nPrecision ) ) {
					nLen++;
				}
				_PutWide( &Out, pwsz, nLen, nWidth, bLeft );
			} else {
				const char *psz = va_arg( Args, const char * );

				if( !psz ) {
					psz = "(null)";
				}
				while( psz[ nLen ] && ( nPrecision < 0 || nLen < nPrecision ) ) {
					nLen++;
				}
				_PutNarrow( &Out, psz, nLen, nWidth, bLeft );
			}
			break;
		}

		case L'n':
			// MSVC disables %n. The argument is taken so that the later ones stay in step.
			(void)va_arg( Args, void * );
			break;

		default:
			_Put( &Out, cType );
			break;
		}
	}

	if( !pDst ) {
		return (int)Out.nTotal;
	}
	if( Out.nTotal < nCount ) {
		pDst[ Out.nTotal ] = 0;
		return (int)Out.nTotal;
	}

	// MSVC does not write a terminator when the result fills the buffer or is longer.
	return ( Out.nTotal == nCount ) ? (int)Out.nTotal : -1;
}

int ma_snwprintf( WCHAR *pDst, size_t nCount, const WCHAR *pszFormat, ... ) {
	va_list Args;
	int nResult;

	va_start( Args, pszFormat );
	nResult = ma_vsnwprintf( pDst, nCount, pszFormat, Args );
	va_end( Args );
	return nResult;
}

int ma_vswprintf( WCHAR *pDst, const WCHAR *pszFormat, va_list Args ) {
	// This is the old MSVC form of vswprintf, which has no count and trusts the caller's buffer.
	return ma_vsnwprintf( pDst, (size_t)0x7fffffff, pszFormat, Args );
}

int ma_swprintf( WCHAR *pDst, const WCHAR *pszFormat, ... ) {
	va_list Args;
	int nResult;

	va_start( Args, pszFormat );
	nResult = ma_vswprintf( pDst, pszFormat, Args );
	va_end( Args );
	return nResult;
}
