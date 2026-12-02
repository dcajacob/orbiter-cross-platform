// Copyright (c) Martin Schweiger
// Licensed under the MIT License

#ifndef __VSOP87_EARTH
#define __VSOP87_EARTH

#include "Vsop87.h"

// ======================================================================
// class Earth: interface
// ======================================================================

class Earth: public VSOPOBJ {
public:
#ifdef ORBITER_NATIVE_MODULE
	Earth (const orbiter::native::CelestialInit& context);
	void clbkInit (std::ifstream* cfg) override;
	int clbkEphemeris (double mjd, int req, double *ret) override;
	int clbkFastEphemeris (double simt, int req, double *ret) override;
#else
	Earth (OBJHANDLE hCBody);
	void clbkInit (FILEHANDLE cfg);
	int clbkEphemeris (double mjd, int req, double *ret);
	int clbkFastEphemeris (double simt, int req, double *ret);
#endif
};

#endif // !__VSOP87_EARTH