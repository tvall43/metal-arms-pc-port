//////////////////////////////////////////////////////////////////////////////////////
// fmacpadio.cpp - The fpadio module for macOS, on the SDL3 gamepad API.
//
// This file replaces dx/fdx8padio.cpp in the macOS build. It keeps the sample
// values, the device slots and the keyboard device of the XInput path of that
// file, and it has no DirectInput path.
//////////////////////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "fang.h"
#include "fdx8vid.h"
#include "fmath.h"
#include "fclib.h"
#include "fpadio.h"



#define _DEADZONE_STICKS					0.2f
#define _OO_ONE_MINUS_DEADZONE				( 1.0f / ( 1.0f - _DEADZONE_STICKS ) )

#define _SAMPLES_PER_BUFFER					1

#define _WHEEL_PULSE_MS						60

#define _RUMBLE_DURATION_MS					1000
#define _RUMBLE_RESEND_MS					500

#define _SCRIPT_HOLD_SAMPLES				4
#define _SCRIPT_HOLD_MS						100

#define _VIRTUAL_PAD_NAME					"Metal Arms virtual pad"


typedef struct {
	SDL_Gamepad *poGamepad;
	SDL_JoystickID nJoystickID;
	BOOL bVirtual;

	f32 fSentCoarse, fSentFine;
	Uint64 uRumbleSentMs;

	FPadio_DeviceInfo_t oInfo;
} _Device_t;

typedef struct {
	cchar *pszName;
	SDL_GamepadButton eButton;
} _VirtualButton_t;

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

// Module.
static BOOL _bModuleStarted = FALSE;
static BOOL _bModuleInstalled = FALSE;

// Devices.
static _Device_t _aoDevices[ FPADIO_MAX_DEVICES ];
static SDL_JoystickID _nOpenFailedID;
static f32 _afMotorCoarse[ FPADIO_MAX_DEVICES ], _afMotorFine[ FPADIO_MAX_DEVICES ];

// Double sample buffers.
static FPadio_Sample_t _aaoSamplesA[ FPADIO_MAX_DEVICES ][ _SAMPLES_PER_BUFFER ];
static FPadio_Sample_t _aaoSamplesB[ FPADIO_MAX_DEVICES ][ _SAMPLES_PER_BUFFER ];
static FPadio_Sample_t *_apaoSamplesA[ FPADIO_MAX_DEVICES ];
static FPadio_Sample_t *_apaoSamplesB[ FPADIO_MAX_DEVICES ];
static FPadio_Sample_t **_papaoCurrentSamples;

// Keyboard device.
static LONG _nWheelPulsePrimaryUntil   = 0;
static LONG _nWheelPulseSecondaryUntil = 0;
static BOOL _bChargeModifierLatch = FALSE;
static u32 _auSynthKeyVK[ FPADIO_MAX_INPUTS ];

void (*FPadio_pfnOverlaySample)( FPadio_Sample_t *poSample );

// Check hook MA_PAD_SCRIPT.
static cchar *_pszScriptPath;
static s32 _nScriptSeq;
static FPadio_InputID_e _eScriptInput;
static u32 _uScriptHoldSamples;
static Uint64 _uScriptHoldUntilMs;

// Check hook MA_VIRTUAL_PAD.
static cchar *_pszVirtualPath;
static SDL_JoystickID _nVirtualID;
static s32 _nVirtualSeq;
static BOOL _bVirtualReportPending;
static Sint16 _anVirtualAxes[ 4 ];
static u32 _uVirtualButtons;
static f32 _afVirtualSticks[ 4 ];
static char _szVirtualButtons[ 128 ];
static f32 _fVirtualMouseDX;

static const _VirtualButton_t _aoVirtualButtons[] = {
	{ "A",     SDL_GAMEPAD_BUTTON_SOUTH },
	{ "B",     SDL_GAMEPAD_BUTTON_EAST },
	{ "X",     SDL_GAMEPAD_BUTTON_WEST },
	{ "Y",     SDL_GAMEPAD_BUTTON_NORTH },
	{ "START", SDL_GAMEPAD_BUTTON_START },
	{ "BACK",  SDL_GAMEPAD_BUTTON_BACK },
	{ "LB",    SDL_GAMEPAD_BUTTON_LEFT_SHOULDER },
	{ "RB",    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER },
	{ "LS",    SDL_GAMEPAD_BUTTON_LEFT_STICK },
	{ "RS",    SDL_GAMEPAD_BUTTON_RIGHT_STICK },
	{ "UP",    SDL_GAMEPAD_BUTTON_DPAD_UP },
	{ "DOWN",  SDL_GAMEPAD_BUTTON_DPAD_DOWN },
	{ "LEFT",  SDL_GAMEPAD_BUTTON_DPAD_LEFT },
	{ "RIGHT", SDL_GAMEPAD_BUTTON_DPAD_RIGHT },
};

#define _VIRTUAL_BUTTON_COUNT	( sizeof( _aoVirtualButtons ) / sizeof( _aoVirtualButtons[ 0 ] ) )

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

static FINLINE void _RenormalizeStick( f32 &rfX, f32 &rfY ) {
	f32 fMag2, fAngle, fMultipler, fSin, fCos;

	fMag2 = ( rfX * rfX ) + ( rfY * rfY );
	if( fMag2 > 0.0f ) {
		fAngle = fmath_Atan( rfY, rfX );

		fmath_SinCos( fAngle, &fSin, &fCos );
		fMultipler = fmath_Inv( FMATH_MAX( FMATH_FABS( fSin ), FMATH_FABS( fCos ) ) );
		fMultipler *= _OO_ONE_MINUS_DEADZONE;

		rfX *= fMultipler;
		rfY *= fMultipler;

		fMag2 = ( rfX * rfX ) + ( rfY * rfY );
		if( fMag2 > 1.0f ) {
			fMultipler = fmath_InvSqrt( fMag2 );
			rfX *= fMultipler;
			rfY *= fMultipler;
		}
	}
}

static FINLINE void _ApplyDeadzone( f32 &rfValue ) {

	if( rfValue < -_DEADZONE_STICKS ) {
		rfValue += _DEADZONE_STICKS;
	} else if( rfValue > _DEADZONE_STICKS ) {
		rfValue -= _DEADZONE_STICKS;
	} else {
		rfValue = 0.0f;
	}
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

//// Keyboard device.
//
// The key bindings and the values below are the ones of _KeyboardSyntheticSample
// in dx/fdx8padio.cpp, so that the keyboard and the mouse buttons play the same
// on both platforms.
//
static BOOL _KeyDown( int nVK ) {
	return ( 0 != ( GetAsyncKeyState( nVK ) & 0x8000 ) );
}

void fpadio_SetSynthKeyOverrides( const u32 *pauVKPerInput )
{
	if( NULL == pauVKPerInput ) {
		fang_MemZero( _auSynthKeyVK, sizeof( _auSynthKeyVK ) );
	} else {
		fang_MemCopy( _auSynthKeyVK, pauVKPerInput, sizeof( _auSynthKeyVK ) );
	}
}

static BOOL _KeyBound( int nInputID, int nDefaultVK )
{
	u32 uVK = _auSynthKeyVK[ nInputID - 1 ];
	return _KeyDown( ( 0 != uVK ) ? (int)uVK : nDefaultVK );
}

static void _KeyboardSyntheticSample( FPadio_Sample_t *poSample )
{
	static const f32 _fSqrtHalf = 0.70710678118654752440f;
	f32 fX, fY;
	f32 *paf = poSample->afInputValues;

	fang_MemZero( paf, sizeof( poSample->afInputValues ) );
	poSample->bValid = TRUE;

	if( !fdx8vid_HaveFocus() ) {
		return;
	}

	fX = 0.0f;
	fY = 0.0f;
	if( _KeyDown( 'D' ) ) { fX += 1.0f; }
	if( _KeyDown( 'A' ) ) { fX -= 1.0f; }
	if( _KeyDown( 'W' ) ) { fY += 1.0f; }
	if( _KeyDown( 'S' ) ) { fY -= 1.0f; }
	if( ( 0.0f != fX ) && ( 0.0f != fY ) ) { fX *= _fSqrtHalf; fY *= _fSqrtHalf; }
	paf[ FPADIO_INPUT_STICK_LEFT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_LEFT_Y - 1 ] = fY;

	fX = 0.0f;
	fY = 0.0f;
	if( _KeyDown( 'L' ) ) { fX += 1.0f; }
	if( _KeyDown( 'J' ) ) { fX -= 1.0f; }
	if( _KeyDown( 'I' ) ) { fY += 1.0f; }
	if( _KeyDown( 'K' ) ) { fY -= 1.0f; }
	if( ( 0.0f != fX ) && ( 0.0f != fY ) ) { fX *= _fSqrtHalf; fY *= _fSqrtHalf; }
	paf[ FPADIO_INPUT_STICK_RIGHT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_RIGHT_Y - 1 ] = fY;

	fX = 0.0f;
	fY = 0.0f;
	if( _KeyDown( VK_RIGHT ) ) { fX += 1.0f; }
	if( _KeyDown( VK_LEFT )  ) { fX -= 1.0f; }
	if( _KeyDown( VK_UP )    ) { fY += 1.0f; }
	if( _KeyDown( VK_DOWN )  ) { fY -= 1.0f; }
	if( ( 0.0f != fX ) && ( 0.0f != fY ) ) { fX *= _fSqrtHalf; fY *= _fSqrtHalf; }
	paf[ FPADIO_INPUT_DPAD_X - 1 ] = fX;
	paf[ FPADIO_INPUT_DPAD_Y - 1 ] = fY;

	paf[ FPADIO_INPUT_CROSS_BOTTOM          - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_BOTTOM, VK_SPACE ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_CROSS_RIGHT           - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_RIGHT,  VK_TAB )   ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_CROSS_LEFT            - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_LEFT,   'Q' )      ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_CROSS_TOP             - 1 ] = _KeyBound( FPADIO_INPUT_CROSS_TOP,    'E' )      ? 1.0f : 0.0f;
	// A [KEYMAP] override replaces the whole default key set of an input with one key.
	paf[ FPADIO_INPUT_START                 - 1 ] = ( ( 0 != _auSynthKeyVK[ FPADIO_INPUT_START - 1 ] )
		? _KeyBound( FPADIO_INPUT_START, 0 )
		: ( _KeyDown( VK_RETURN ) || _KeyDown( 'P' ) || _KeyDown( VK_ESCAPE ) ) ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_BACK       - 1 ] = _KeyBound( FPADIO_INPUT_XB_DBUTTON_BACK, VK_BACK ) ? 1.0f : 0.0f;

	// The left mouse button is the full pull of the right trigger, and Ctrl held at any moment
	// of the press makes the whole press a half pull, which the weapons read as a charge.
	if( 0 != _auSynthKeyVK[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] ) {
		paf[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] = _KeyBound( FPADIO_INPUT_TRIGGER_RIGHT, 0 ) ? 1.0f : 0.0f;
	} else {
		BOOL bFireDown = _KeyDown( VK_LBUTTON );
		BOOL bChargeModifier = _KeyDown( VK_LCONTROL ) || _KeyDown( VK_RCONTROL );
		if( bFireDown && bChargeModifier ) {
			_bChargeModifierLatch = TRUE;
		}
		if( !bFireDown ) {
			_bChargeModifierLatch = FALSE;
		}
		paf[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] = bFireDown ? ( _bChargeModifierLatch ? 0.5f : 1.0f ) : 0.0f;
	}
	paf[ FPADIO_INPUT_TRIGGER_LEFT          - 1 ] = ( ( 0 != _auSynthKeyVK[ FPADIO_INPUT_TRIGGER_LEFT - 1 ] )
		? _KeyBound( FPADIO_INPUT_TRIGGER_LEFT, 0 )
		: ( _KeyDown( VK_RBUTTON ) || _KeyDown( VK_LSHIFT ) ) ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_ABUTTON_BLACK      - 1 ] = _KeyBound( FPADIO_INPUT_XB_ABUTTON_BLACK, 'X' ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_ABUTTON_WHITE      - 1 ] = _KeyBound( FPADIO_INPUT_XB_ABUTTON_WHITE, 'C' ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_LEFT - 1 ] = _KeyBound( FPADIO_INPUT_XB_DBUTTON_STICK_LEFT,  VK_LMENU ) ? 1.0f : 0.0f;
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT- 1 ] = _KeyBound( FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT, 'R' )      ? 1.0f : 0.0f;

	// A wheel notch becomes a button press of _WHEEL_PULSE_MS, because the wheel has no held
	// state and fpad needs to see the button down in at least one sample. A deadline of zero
	// means that no pulse is active.
	{
		LONG nNotch = fdx8vid_ConsumeMouseWheel();
		if( 0 != nNotch ) {
			if( _KeyBound( FPADIO_INPUT_CROSS_LEFT, 'Q' ) ) {
				_nWheelPulseSecondaryUntil = (LONG)GetTickCount() + _WHEEL_PULSE_MS;
			} else {
				_nWheelPulsePrimaryUntil = (LONG)GetTickCount() + _WHEEL_PULSE_MS;
			}
		}
		if( ( 0 != _nWheelPulsePrimaryUntil ) && ( (LONG)( GetTickCount() - (DWORD)_nWheelPulsePrimaryUntil ) < 0 ) ) {
			paf[ FPADIO_INPUT_CROSS_RIGHT - 1 ] = 1.0f;
		}
		if( ( 0 != _nWheelPulseSecondaryUntil ) && ( (LONG)( GetTickCount() - (DWORD)_nWheelPulseSecondaryUntil ) < 0 ) ) {
			paf[ FPADIO_INPUT_CROSS_LEFT - 1 ] = 1.0f;
		}
	}
}

// Only device 0 merges the keyboard. A stick or the d-pad of the pad wins when it is out of
// the dead zone, and buttons and triggers of both sources add up to at most 1.
static void _MergeKeyboardInto( FPadio_Sample_t *poPad, FPadio_Sample_t *poScratch )
{
	u32 uInput;
	f32 fPad, fKey;

	_KeyboardSyntheticSample( poScratch );

	for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
	{
		fPad = poPad->afInputValues[ uInput ];
		fKey = poScratch->afInputValues[ uInput ];

		switch( (FPadio_InputID_e)( uInput + 1 ) )
		{
			case FPADIO_INPUT_STICK_LEFT_X:
			case FPADIO_INPUT_STICK_LEFT_Y:
			case FPADIO_INPUT_STICK_RIGHT_X:
			case FPADIO_INPUT_STICK_RIGHT_Y:
			case FPADIO_INPUT_DPAD_X:
			case FPADIO_INPUT_DPAD_Y:
				poPad->afInputValues[ uInput ] = ( FMATH_FABS( fPad ) > _DEADZONE_STICKS ) ? fPad : fKey;
				break;

			default:
				fPad += fKey;
				FMATH_CLAMP( fPad, 0.0f, 1.0f );
				poPad->afInputValues[ uInput ] = fPad;
				break;
		}
	}

	poPad->bValid = poPad->bValid || poScratch->bValid;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

//// Controllers.
//
static void _CloseDevice( u32 uSlot )
{
	_Device_t *poDevice = &( _aoDevices[ uSlot ] );

	if( poDevice->poGamepad )
	{
		SDL_CloseGamepad( poDevice->poGamepad );
	}

	poDevice->poGamepad     = NULL;
	poDevice->nJoystickID   = 0;
	poDevice->bVirtual      = FALSE;
	poDevice->fSentCoarse   = 0.0f;
	poDevice->fSentFine     = 0.0f;
	poDevice->uRumbleSentMs = 0;
}

// A new controller takes the lowest free slot, and a controller keeps its slot until SDL
// reports that it is gone.
static void _OpenNewGamepads( void )
{
	SDL_JoystickID *panIDs;
	SDL_Gamepad *poGamepad;
	cchar *pszName;
	int nCount, nIndex;
	u32 uSlot, uFree;

	panIDs = SDL_GetGamepads( &nCount );
	if( !panIDs )
	{
		return;
	}

	for( nIndex = 0; nIndex < nCount; ++nIndex )
	{
		uFree = FPADIO_MAX_DEVICES;
		for( uSlot = 0; uSlot < FPADIO_MAX_DEVICES; ++uSlot )
		{
			if( _aoDevices[ uSlot ].poGamepad && ( _aoDevices[ uSlot ].nJoystickID == panIDs[ nIndex ] ) )
			{
				break;
			}
			if( !_aoDevices[ uSlot ].poGamepad && ( FPADIO_MAX_DEVICES == uFree ) )
			{
				uFree = uSlot;
			}
		}
		if( ( uSlot < FPADIO_MAX_DEVICES ) || ( FPADIO_MAX_DEVICES == uFree ) )
		{
			continue;
		}

		// A check run with MA_VIRTUAL_PAD opens the virtual pad only. A real controller on the
		// desk would take the first slot, and its stick could move the player during the check.
		if( _pszVirtualPath && ( panIDs[ nIndex ] != _nVirtualID ) )
		{
			continue;
		}

		poGamepad = SDL_OpenGamepad( panIDs[ nIndex ] );
		if( !poGamepad )
		{
			// This function runs each frame, so the same failure is logged one time only.
			if( _nOpenFailedID != panIDs[ nIndex ] )
			{
				_nOpenFailedID = panIDs[ nIndex ];
				DEVPRINTF( "[ma] input: gamepad open failed: %s\n", SDL_GetError() );
			}
			continue;
		}

		_aoDevices[ uFree ].poGamepad   = poGamepad;
		_aoDevices[ uFree ].nJoystickID = panIDs[ nIndex ];
		_aoDevices[ uFree ].bVirtual    = ( 0 != _nVirtualID ) && ( _nVirtualID == panIDs[ nIndex ] );

		pszName = SDL_GetGamepadName( poGamepad );
		if( !pszName )
		{
			pszName = "unknown";
		}
		DEVPRINTF( "[ma] input: gamepad opened: %s\n", pszName );
		DEVPRINTF( "[ma] input: gamepad slot %u: %s\n", uFree, pszName );
	}

	SDL_free( panIDs );
}

static FINLINE f32 _Button( SDL_Gamepad *poGamepad, SDL_GamepadButton eButton )
{
	return SDL_GetGamepadButton( poGamepad, eButton ) ? 1.0f : 0.0f;
}

// SDL reports a stick pushed up as a negative Y, and XInput and the game use a positive Y
// for up, so this function gives the value that XInput gives for the same stick position.
static FINLINE f32 _StickUp( SDL_Gamepad *poGamepad, SDL_GamepadAxis eAxis )
{
	s32 nValue = -(s32)SDL_GetGamepadAxis( poGamepad, eAxis );

	return (f32)FMATH_MIN( nValue, 32767 ) * ( 1.0f / 32767.0f );
}

// The values, the signs and the button map are the ones of _XInputSample in dx/fdx8padio.cpp.
static void _GamepadSample( u32 uSlot, FPadio_Sample_t *poSample )
{
	_Device_t *poDevice = &( _aoDevices[ uSlot ] );
	SDL_Gamepad *poPad = poDevice->poGamepad;
	f32 *paf = poSample->afInputValues;
	f32 fX, fY;

	fang_MemZero( paf, sizeof( poSample->afInputValues ) );

	if( poPad && !SDL_GamepadConnected( poPad ) )
	{
		DEVPRINTF( "[ma] input: gamepad removed from slot %u\n", uSlot );
		_CloseDevice( uSlot );
		poPad = NULL;
	}

	if( !poPad )
	{
		poSample->bValid = FALSE;
		return;
	}

	poSample->bValid = TRUE;

	// The virtual pad of the checks has no focus gate, because the game window of an
	// unattended check run does not always get the keyboard focus.
	if( !poDevice->bVirtual && !fdx8vid_HaveFocus() )
	{
		return;
	}

	fX = (f32)SDL_GetGamepadAxis( poPad, SDL_GAMEPAD_AXIS_LEFTX ) * ( 1.0f / 32767.0f );
	fY = _StickUp( poPad, SDL_GAMEPAD_AXIS_LEFTY );
	_ApplyDeadzone( fX );
	_ApplyDeadzone( fY );
	_RenormalizeStick( fX, fY );
	paf[ FPADIO_INPUT_STICK_LEFT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_LEFT_Y - 1 ] = fY;

	fX = (f32)SDL_GetGamepadAxis( poPad, SDL_GAMEPAD_AXIS_RIGHTX ) * ( 1.0f / 32767.0f );
	fY = _StickUp( poPad, SDL_GAMEPAD_AXIS_RIGHTY );
	_ApplyDeadzone( fX );
	_ApplyDeadzone( fY );
	_RenormalizeStick( fX, fY );
	paf[ FPADIO_INPUT_STICK_RIGHT_X - 1 ] = fX;
	paf[ FPADIO_INPUT_STICK_RIGHT_Y - 1 ] = fY;

	paf[ FPADIO_INPUT_DPAD_X - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT ) - _Button( poPad, SDL_GAMEPAD_BUTTON_DPAD_LEFT );
	paf[ FPADIO_INPUT_DPAD_Y - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_DPAD_UP )    - _Button( poPad, SDL_GAMEPAD_BUTTON_DPAD_DOWN );

	paf[ FPADIO_INPUT_TRIGGER_LEFT  - 1 ] = (f32)SDL_GetGamepadAxis( poPad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER )  * ( 1.0f / 32767.0f );
	paf[ FPADIO_INPUT_TRIGGER_RIGHT - 1 ] = (f32)SDL_GetGamepadAxis( poPad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER ) * ( 1.0f / 32767.0f );

	// The shoulder buttons are the White and Black buttons of the first Xbox pad.
	paf[ FPADIO_INPUT_START                 - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_START );
	paf[ FPADIO_INPUT_XB_DBUTTON_BACK       - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_BACK );
	paf[ FPADIO_INPUT_CROSS_BOTTOM          - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_SOUTH );
	paf[ FPADIO_INPUT_CROSS_RIGHT           - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_EAST );
	paf[ FPADIO_INPUT_CROSS_LEFT            - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_WEST );
	paf[ FPADIO_INPUT_CROSS_TOP             - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_NORTH );
	paf[ FPADIO_INPUT_XB_ABUTTON_WHITE      - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER );
	paf[ FPADIO_INPUT_XB_ABUTTON_BLACK      - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER );
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_LEFT - 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_LEFT_STICK );
	paf[ FPADIO_INPUT_XB_DBUTTON_STICK_RIGHT- 1 ] = _Button( poPad, SDL_GAMEPAD_BUTTON_RIGHT_STICK );
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

//// Check hooks of tools/macos_drive.py.
//
// The driver replaces each file with a rename, so one read gives one whole state. A file
// that is missing or that does not parse changes nothing.
//
static BOOL _ReadLine( cchar *pszPath, char *pszLine, u32 uSize )
{
	FILE *pFile = fopen( pszPath, "r" );
	BOOL bRead;

	if( !pFile )
	{
		return FALSE;
	}

	bRead = ( NULL != fgets( pszLine, (int)uSize, pFile ) );
	fclose( pFile );

	return bRead;
}

static void _ScriptPadWork( FPadio_Sample_t *poSample )
{
	char szLine[ 64 ], szToken[ 16 ];
	int nSeq;

	if( !_pszScriptPath )
	{
		return;
	}

	if( _ReadLine( _pszScriptPath, szLine, sizeof( szLine ) ) &&
		( 2 == sscanf( szLine, "%d %15s", &nSeq, szToken ) ) &&
		( nSeq != _nScriptSeq ) )
	{
		_nScriptSeq = nSeq;

		if( !strcmp( szToken, "START" ) ) {
			_eScriptInput = FPADIO_INPUT_START;
		} else if( !strcmp( szToken, "A" ) ) {
			_eScriptInput = FPADIO_INPUT_CROSS_BOTTOM;
		} else {
			_eScriptInput = FPADIO_INPUT_NONE;
		}

		// The press lasts some samples and then ends, because the menus act on the change
		// from released to pressed and need a release before the next press.
		_uScriptHoldSamples = _SCRIPT_HOLD_SAMPLES;
		_uScriptHoldUntilMs = SDL_GetTicks() + _SCRIPT_HOLD_MS;

		DEVPRINTF( "[ma] input: pad script seq=%d token=%s\n", nSeq, szToken );
	}

	if( FPADIO_INPUT_NONE == _eScriptInput )
	{
		return;
	}

	if( ( 0 == _uScriptHoldSamples ) && ( SDL_GetTicks() >= _uScriptHoldUntilMs ) )
	{
		_eScriptInput = FPADIO_INPUT_NONE;
		return;
	}

	if( _uScriptHoldSamples )
	{
		--_uScriptHoldSamples;
	}

	poSample->afInputValues[ _eScriptInput - 1 ] = 1.0f;
	poSample->bValid = TRUE;
}

static void _VirtualPadAttach( void )
{
	SDL_VirtualJoystickDesc oDesc;

	SDL_INIT_INTERFACE( &oDesc );
	oDesc.type     = SDL_JOYSTICK_TYPE_GAMEPAD;
	oDesc.naxes    = SDL_GAMEPAD_AXIS_COUNT;
	oDesc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
	oDesc.name     = _VIRTUAL_PAD_NAME;

	_nVirtualID = SDL_AttachVirtualJoystick( &oDesc );
	if( !_nVirtualID )
	{
		DEVPRINTF( "[ma] input: virtual pad attach failed: %s\n", SDL_GetError() );
		return;
	}

	DEVPRINTF( "[ma] input: virtual pad attached\n" );
}

static _Device_t *_VirtualPadDevice( void )
{
	u32 uSlot;

	for( uSlot = 0; uSlot < FPADIO_MAX_DEVICES; ++uSlot )
	{
		if( _aoDevices[ uSlot ].poGamepad && _aoDevices[ uSlot ].bVirtual )
		{
			return &( _aoDevices[ uSlot ] );
		}
	}

	return NULL;
}

static Sint16 _VirtualAxis( f32 fUnit )
{
	FMATH_CLAMP( fUnit, -1.0f, 1.0f );
	return (Sint16)( fUnit * 32767.0f );
}

// Reads "seq=<n> lx=<f> ly=<f> buttons=<list>" and gives a new seq to SDL. The stick values
// are SDL axis values in units of the full range, so a negative ly is the stick pushed up.
// The keys rx and ry are also read, and the list holds button names with commas between them.
static void _VirtualPadApply( void )
{
	_Device_t *poDevice = _VirtualPadDevice();
	SDL_Joystick *poJoystick;
	char szLine[ 256 ], szButtons[ sizeof( _szVirtualButtons ) ];
	char *pszField, *pszName;
	f32 afSticks[ 4 ] = { 0.0f, 0.0f, 0.0f, 0.0f };
	f32 fMouseDX = 0.0f;
	int nSeq = 0;
	BOOL bHaveSeq = FALSE;
	u32 uButtons = 0, uIndex;

	if( !poDevice || !_ReadLine( _pszVirtualPath, szLine, sizeof( szLine ) ) )
	{
		return;
	}

	szButtons[ 0 ] = 0;

	for( pszField = strtok( szLine, " \t\r\n" ); pszField; pszField = strtok( NULL, " \t\r\n" ) )
	{
		if( !strncmp( pszField, "seq=", 4 ) ) {
			bHaveSeq = ( 1 == sscanf( pszField + 4, "%d", &nSeq ) );
		} else if( !strncmp( pszField, "lx=", 3 ) ) {
			afSticks[ 0 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "ly=", 3 ) ) {
			afSticks[ 1 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "rx=", 3 ) ) {
			afSticks[ 2 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "ry=", 3 ) ) {
			afSticks[ 3 ] = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "mx=", 3 ) ) {
			fMouseDX = (f32)atof( pszField + 3 );
		} else if( !strncmp( pszField, "buttons=", 8 ) ) {
			strncpy( szButtons, pszField + 8, sizeof( szButtons ) - 1 );
			szButtons[ sizeof( szButtons ) - 1 ] = 0;
		}
	}

	if( !bHaveSeq || ( nSeq == _nVirtualSeq ) )
	{
		return;
	}

	strcpy( _szVirtualButtons, szButtons );
	for( pszName = strtok( szButtons, ",+|" ); pszName; pszName = strtok( NULL, ",+|" ) )
	{
		for( uIndex = 0; uIndex < _VIRTUAL_BUTTON_COUNT; ++uIndex )
		{
			if( !strcmp( pszName, _aoVirtualButtons[ uIndex ].pszName ) )
			{
				uButtons |= ( 1 << uIndex );
			}
		}
	}

	poJoystick = SDL_GetGamepadJoystick( poDevice->poGamepad );

	for( uIndex = 0; uIndex < 4; ++uIndex )
	{
		_afVirtualSticks[ uIndex ] = afSticks[ uIndex ];
		_anVirtualAxes[ uIndex ]   = _VirtualAxis( afSticks[ uIndex ] );
		SDL_SetJoystickVirtualAxis( poJoystick, SDL_GAMEPAD_AXIS_LEFTX + uIndex, _anVirtualAxes[ uIndex ] );
	}

	// The lowest axis value is the released position of a trigger of an SDL gamepad.
	SDL_SetJoystickVirtualAxis( poJoystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER,  SDL_JOYSTICK_AXIS_MIN );
	SDL_SetJoystickVirtualAxis( poJoystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN );

	for( uIndex = 0; uIndex < _VIRTUAL_BUTTON_COUNT; ++uIndex )
	{
		SDL_SetJoystickVirtualButton( poJoystick, _aoVirtualButtons[ uIndex ].eButton, 0 != ( uButtons & ( 1 << uIndex ) ) );
	}

	_uVirtualButtons       = uButtons;
	_fVirtualMouseDX       = fMouseDX;
	_nVirtualSeq           = nSeq;
	_bVirtualReportPending = TRUE;
}

// SDL gives a new virtual state to the gamepad in its next event pump. The seq is logged
// when the gamepad of the game's own slot reads back that state, and not before, because
// the driver takes the log line as the proof that the game got the state from SDL.
static void _VirtualPadReport( void )
{
	_Device_t *poDevice = _VirtualPadDevice();
	u32 uIndex;

	if( !_bVirtualReportPending || !poDevice )
	{
		return;
	}

	for( uIndex = 0; uIndex < 4; ++uIndex )
	{
		if( SDL_GetGamepadAxis( poDevice->poGamepad, (SDL_GamepadAxis)( SDL_GAMEPAD_AXIS_LEFTX + uIndex ) ) != _anVirtualAxes[ uIndex ] )
		{
			return;
		}
	}

	for( uIndex = 0; uIndex < _VIRTUAL_BUTTON_COUNT; ++uIndex )
	{
		if( SDL_GetGamepadButton( poDevice->poGamepad, _aoVirtualButtons[ uIndex ].eButton ) != ( 0 != ( _uVirtualButtons & ( 1 << uIndex ) ) ) )
		{
			return;
		}
	}

	_bVirtualReportPending = FALSE;

	DEVPRINTF( "[ma] input: virtual pad seq=%d lx=%.3f ly=%.3f rx=%.3f ry=%.3f mx=%.1f buttons=%s\n", _nVirtualSeq,
		_afVirtualSticks[ 0 ], _afVirtualSticks[ 1 ], _afVirtualSticks[ 2 ], _afVirtualSticks[ 3 ], _fVirtualMouseDX, _szVirtualButtons );
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

f32 fpadio_GetVirtualMouseDX( void )
{
	return _fVirtualMouseDX;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

// SDL3 is the only pad backend of the non-Windows builds; the ini Backend key
// still reaches this call through main_win.cpp, so it is accepted and ignored.
void fpadio_SetBackend( FPadio_Backend_e oeBackend )
{
	(void)oeBackend;
}

BOOL fpadio_ModuleStartup( void )
{
	FASSERT_MSG( ! _bModuleStarted, "[ FPADIO ] Error: System already started !!!" );

	_bModuleStarted = TRUE;
	_bModuleInstalled = FALSE;

	return TRUE;

} // fpadio_ModuleStartup

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_ModuleShutdown( void )
{
	fpadio_Uninstall();

	_bModuleStarted = FALSE;

} // fpadio_ModuleShutdown

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

FPadio_Error_e fpadio_Install( const FPadio_Init_t *poInit /* = NULL */ )
{
	FASSERT_MSG( _bModuleStarted,     "[ FPADIO ] Error: System not started !!!" );
	FASSERT_MSG( ! _bModuleInstalled, "[ FPADIO ] Error: System already installed !!!" );

	u32 uIndex, uInput;
	_Device_t *poDevice;
	char szName[ 64 ];

	// SDL drops the input of a controller while the game has no keyboard focus unless this
	// hint is set. The focus gate of this module does that work, as it does for XInput, and
	// the virtual pad of the checks must also work in a window that has no focus.
	SDL_SetHint( SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1" );

	if( !SDL_InitSubSystem( SDL_INIT_GAMEPAD ) )
	{
		DEVPRINTF( "[ FPADIO ] Error %u: SDL_InitSubSystem() failed: %s !!!\n", __LINE__, SDL_GetError() );
		return FPADIO_ERROR;
	}

	fang_MemZero( _aoDevices, sizeof( _aoDevices ) );
	fang_MemZero( _afMotorCoarse, sizeof( _afMotorCoarse ) );
	fang_MemZero( _afMotorFine,   sizeof( _afMotorFine ) );
	fang_MemZero( _aaoSamplesA, sizeof( _aaoSamplesA ) );
	fang_MemZero( _aaoSamplesB, sizeof( _aaoSamplesB ) );

	// Each of the four slots is a device from the start, as in the XInput mode of the Windows
	// module, and the name is the same so that the device info does not differ. A slot with
	// no controller gives samples that are not valid.
	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		poDevice = &( _aoDevices[ uIndex ] );

		sprintf( szName, "Xbox Controller %u (XInput)", uIndex + 1 );
		fclib_strcpy( poDevice->oInfo.szName, szName );
		poDevice->oInfo.oeID    = FPADIO_INPUT_XB_GAMEPAD;
		poDevice->oInfo.uInputs = FPADIO_MAX_INPUTS;
		for( uInput = 0; uInput < FPADIO_MAX_INPUTS; ++uInput )
		{
			poDevice->oInfo.aeInputIDs[ uInput ] = (FPadio_InputID_e)( uInput + 1 );
		}

		_apaoSamplesA[ uIndex ] = _aaoSamplesA[ uIndex ];
		_apaoSamplesB[ uIndex ] = _aaoSamplesB[ uIndex ];
	}

	_papaoCurrentSamples = _apaoSamplesA;

	_nOpenFailedID             = 0;
	_nWheelPulsePrimaryUntil   = 0;
	_nWheelPulseSecondaryUntil = 0;
	_bChargeModifierLatch      = FALSE;

	_pszScriptPath      = getenv( "MA_PAD_SCRIPT" );
	_nScriptSeq         = -1;
	_eScriptInput       = FPADIO_INPUT_NONE;
	_uScriptHoldSamples = 0;
	if( _pszScriptPath && !*_pszScriptPath )
	{
		_pszScriptPath = NULL;
	}

	_pszVirtualPath        = getenv( "MA_VIRTUAL_PAD" );
	_fVirtualMouseDX       = 0.0f;
	_nVirtualID            = 0;
	_nVirtualSeq           = -1;
	_bVirtualReportPending = FALSE;
	if( _pszVirtualPath && !*_pszVirtualPath )
	{
		_pszVirtualPath = NULL;
	}
	if( _pszVirtualPath )
	{
		_VirtualPadAttach();
	}

	_bModuleInstalled = TRUE;

	_OpenNewGamepads();

	return FPADIO_NO_ERROR;

} // fpadio_Install

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_Uninstall( void )
{
	u32 uIndex;

	if( ! _bModuleInstalled )
	{
		return;
	}

	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		if( _aoDevices[ uIndex ].poGamepad )
		{
			SDL_RumbleGamepad( _aoDevices[ uIndex ].poGamepad, 0, 0, 0 );
		}
		_CloseDevice( uIndex );
	}

	if( _nVirtualID )
	{
		SDL_DetachVirtualJoystick( _nVirtualID );
		_nVirtualID = 0;
	}

	SDL_QuitSubSystem( SDL_INIT_GAMEPAD );

	_bModuleInstalled = FALSE;

} // fpadio_Uninstall

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

BOOL fpadio_IsInstalled( void )
{
	return _bModuleInstalled;

} // fpadio_IsInstalled

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_SetForcefeedback_XB( u32 uDeviceIndex, f32 fUnitVibeCoarse, f32 fUnitVibeFine )
{
	FASSERT_MSG( _bModuleInstalled,                 "[ FPADIO ] Error: System not installed !!!" );
	FASSERT_MSG( FPADIO_MAX_DEVICES > uDeviceIndex, "[ FPADIO ] Error: Invalid device index !!!" );

	FMATH_CLAMP( fUnitVibeCoarse, 0.0f, 1.0f );
	FMATH_CLAMP( fUnitVibeFine,   0.0f, 1.0f );

	_afMotorCoarse[ uDeviceIndex ] = fUnitVibeCoarse;
	_afMotorFine[   uDeviceIndex ] = fUnitVibeFine;

} // fpadio_SetForcefeedback_XB

void fpadio_ApplyAllForcefeedbacks( void )
{
	FASSERT_MSG( _bModuleInstalled, "[ FPADIO ] Error: System not installed !!!" );

	// A pad must not rumble while the player works in another application.
	BOOL bFocus = fdx8vid_HaveFocus();
	Uint64 uNowMs = SDL_GetTicks();
	_Device_t *poDevice;
	f32 fCoarse, fFine;
	u32 uIndex;

	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		poDevice = &( _aoDevices[ uIndex ] );
		if( !poDevice->poGamepad )
		{
			continue;
		}

		fCoarse = bFocus ? _afMotorCoarse[ uIndex ] : 0.0f;
		fFine   = bFocus ? _afMotorFine[   uIndex ] : 0.0f;

		// An SDL rumble ends after its duration, so a constant rumble is sent again before
		// that time. If the game stops calling this function, the motors stop on their own.
		if( ( fCoarse == poDevice->fSentCoarse ) && ( fFine == poDevice->fSentFine ) &&
			( ( ( 0.0f == fCoarse ) && ( 0.0f == fFine ) ) || ( ( uNowMs - poDevice->uRumbleSentMs ) < _RUMBLE_RESEND_MS ) ) )
		{
			continue;
		}

		SDL_RumbleGamepad( poDevice->poGamepad, (Uint16)( fCoarse * 65535.0f ), (Uint16)( fFine * 65535.0f ), _RUMBLE_DURATION_MS );

		poDevice->fSentCoarse   = fCoarse;
		poDevice->fSentFine     = fFine;
		poDevice->uRumbleSentMs = uNowMs;
	}

} // fpadio_ApplyAllForcefeedbacks

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

// The Windows module fills the buffer from a thread of its own. SDL updates the controller
// and keyboard state in the event pump of the main thread, one time per frame, so this
// function takes one sample per call on the calling thread and returns a buffer of one sample.
void fpadio_GetSamples( u32 *puValidSamples, FPadio_Sample_t ***ppapaoSamples )
{
	FASSERT_MSG( _bModuleInstalled, "[ FPADIO ] Error: System not installed !!!" );
	FASSERT_MSG( puValidSamples,    "[ FPADIO ] Error: NULL pointer !!!" );
	FASSERT_MSG( ppapaoSamples,     "[ FPADIO ] Error: NULL pointer !!!" );

	FPadio_Sample_t oTempSynth;
	u32 uIndex;

	if( !_bModuleInstalled ) {
		*puValidSamples = 0;
		*ppapaoSamples = NULL;
		return;
	}

	_OpenNewGamepads();

	if( _pszVirtualPath )
	{
		_VirtualPadReport();
		_VirtualPadApply();
	}

	for( uIndex = 0; uIndex < FPADIO_MAX_DEVICES; ++uIndex )
	{
		_GamepadSample( uIndex, &( _papaoCurrentSamples[ uIndex ][ 0 ] ) );
	}

	_MergeKeyboardInto( &( _papaoCurrentSamples[ 0 ][ 0 ] ), &oTempSynth );
	_ScriptPadWork( &( _papaoCurrentSamples[ 0 ][ 0 ] ) );
	if( FPadio_pfnOverlaySample ) {
		FPadio_pfnOverlaySample( &( _papaoCurrentSamples[ 0 ][ 0 ] ) );
	}

	*puValidSamples = _SAMPLES_PER_BUFFER;
	*ppapaoSamples = _papaoCurrentSamples;
	_papaoCurrentSamples = ( _apaoSamplesA == _papaoCurrentSamples ) ? _apaoSamplesB : _apaoSamplesA;

} // fpadio_GetSamples

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

void fpadio_GetDeviceInfo( u32 uDeviceIndex, FPadio_DeviceInfo_t *poDeviceInfo )
{
	FASSERT_MSG( _bModuleInstalled,                 "[ FPADIO ] Error: System not installed !!!" );
	FASSERT_MSG( FPADIO_MAX_DEVICES > uDeviceIndex, "[ FPADIO ] Error: Invalid device index !!!" );
	FASSERT_MSG( poDeviceInfo,                      "[ FPADIO ] Error: NULL pointer !!!" );

	fang_MemCopy( poDeviceInfo, &( _aoDevices[ uDeviceIndex ].oInfo ), sizeof( _aoDevices[ uDeviceIndex ].oInfo ) );

} // fpadio_GetDeviceInfo

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
