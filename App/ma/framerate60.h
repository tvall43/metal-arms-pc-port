//////////////////////////////////////////////////////////////////////////////////////
// framerate60.h - Converts a chance that the game rolls once in each frame.
//////////////////////////////////////////////////////////////////////////////////////

#ifndef _FRAMERATE60_H_
#define _FRAMERATE60_H_ 1

#include <math.h>
#include "fang.h"
#include "floop.h"

// Some game code rolls a chance once in each frame to start an event, with a value that was tuned at
// 60 fps, the Xbox frame rate. This returns the chance to roll for the last frame, so that the event has
// the same chance to happen in a given time at any frame rate. A frame of 1/60 s gets the tuned value, and
// a frame of length 0 (a paused game) gets 0. A roll that sets a state for each frame, such as a light
// that is on or off, already keeps its share of the time at any frame rate and must not use this.
FINLINE f32 framerate60_Chance( f32 fChanceAt60fps ) {
	if( FLoop_fPreviousLoopSecs <= 0.0f || fChanceAt60fps <= 0.0f ) {
		return 0.0f;
	}
	if( fChanceAt60fps >= 1.0f ) {
		return 1.0f;
	}
	return 1.0f - powf( 1.0f - fChanceAt60fps, FLoop_fPreviousLoopSecs * 60.0f );
}

#endif
