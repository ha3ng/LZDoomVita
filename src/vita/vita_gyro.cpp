// [Vita] Gyro aiming: turning or tilting the Vita turns the view, on top of
// the right stick. Off unless the vita_gyro cvar is set (PS Vita Options).

#include <math.h>
#include <psp2/motion.h>

#include "c_cvars.h"
#include "c_console.h"
#include "doomstat.h"
#include "g_game.h"
#include "menu/menu.h"
#include "vita/vita_system.h"

CVAR(Bool, vita_gyro, false, CVAR_ARCHIVE|CVAR_GLOBALCONFIG)
CVAR(Float, vita_gyro_sens, 1.f, CVAR_ARCHIVE|CVAR_GLOBALCONFIG)	// 1 = the view turns as far as the Vita does

// Called once per frame from I_StartTic.
void Vita_GyroTic()
{
	static bool started = false;
	static unsigned long long last = 0;
	static double restYaw = 0, restPitch = 0;

	bool active = vita_gyro && gamestate == GS_LEVEL && menuactive == MENU_Off &&
		ConsoleState == c_up && !paused;
	if (!active)
	{
		last = 0;	// no jump when it starts again
		restYaw = restPitch = 0;
		return;
	}
	if (!started)
	{
		started = true;
		sceMotionStartSampling();
		sceMotionMagnetometerOff();
	}

	SceMotionState state;
	if (sceMotionGetState(&state) < 0) return;
	unsigned long long now = Vita_TimeUS();
	if (last == 0) { last = now; return; }
	double dt = (now - last) / 1000000.0;
	last = now;
	if (dt > 0.1) dt = 0.1;

	// Held in landscape: y points up (turning left/right), x to the right
	// (tilting up/down). Angular velocity is in radians per second.
	double yaw = state.angularVelocity.y;
	double pitch = state.angularVelocity.x;
	const double deadzone = 0.02;	// keeps a Vita lying still from drifting
	if (fabs(yaw) < deadzone) yaw = 0;
	if (fabs(pitch) < deadzone) pitch = 0;

	const double unitsPerRadian = 65536.0 / (2 * M_PI);	// view angles: 65536 per turn
	double scale = unitsPerRadian * vita_gyro_sens * dt;
	restYaw += -yaw * scale;		// turning the Vita left turns the view left
	restPitch += pitch * scale;		// up/down sign checked on a Vita
	int turn = (int)restYaw, look = (int)restPitch;
	restYaw -= turn;
	restPitch -= look;
	if (turn) G_AddViewAngle(turn, true);
	if (look) G_AddViewPitch(look, true);
}
