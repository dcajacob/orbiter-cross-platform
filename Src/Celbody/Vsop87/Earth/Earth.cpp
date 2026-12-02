// Copyright (c) Martin Schweiger
// Licensed under the MIT License

#define ORBITER_MODULE

#include "Earth.h"

// ======================================================================
// class Earth: implementation
// ======================================================================

#ifdef ORBITER_NATIVE_MODULE
Earth::Earth (const orbiter::native::CelestialInit& context): VSOPOBJ (context)
#else
Earth::Earth (OBJHANDLE hCBody): VSOPOBJ (hCBody)
#endif
{
	a0         = 1.0;   // semi-major axis [AU]
}

#ifdef ORBITER_NATIVE_MODULE
void Earth::clbkInit (std::ifstream* cfg)
#else
void Earth::clbkInit (FILEHANDLE cfg)
#endif
{
	VSOPOBJ::clbkInit (cfg);
	ReadData ("Earth");
}

int Earth::clbkEphemeris (double mjd, int req, double *ret)
{
	VsopEphem (mjd, ret);
	return fmtflag | EPHEM_TRUEPOS | EPHEM_TRUEVEL;
}

int Earth::clbkFastEphemeris (double simt, int req, double *ret)
{
	VsopFastEphem (simt, ret);
	return fmtflag | EPHEM_TRUEPOS | EPHEM_TRUEVEL;
}


// ======================================================================
// API interface
// ======================================================================

#ifdef ORBITER_NATIVE_MODULE
ORBITER_DEFINE_NATIVE_EPHEMERIS_MODULE(Earth, "Legacy Earth VSOP87")
#else
DLLCLBK void InitModule (HINSTANCE hModule)
{}

DLLCLBK void ExitModule (HINSTANCE hModule)
{}

DLLCLBK CELBODY *InitInstance (OBJHANDLE hBody)
{
	return new Earth (hBody);
}

DLLCLBK void ExitInstance (CELBODY *body)
{
	delete (Earth*)body;
}
#endif
