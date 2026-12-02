// Copyright (c) Martin Schweiger
// Licensed under the MIT License
// Production SDK read/delegation functions, adapted to the actual native world.
#include "NativeGraphics.h"
#include "ResourceResolver.h"
#include "VesselLifetime.h"
#include "VesselServices.h"
#include "RigidBodyServices.h"
#include "CelestialServices.h"
#include "GeometryConversions.h"
#include "Body.h"
#include "Vessel.h"
#include "Planet.h"
#include "Base.h"
#include "Camera.h"
#include "Config.h"
#include "PsysCore.h"
#include "Mesh.h"
#include "Nav.h"
#include "elevmgr.h"
#ifdef ORBITER_NATIVE_COCKPIT
#include "Pane.h"
#include "VCockpit.h"
#include "NativeAnnotations.h"
#endif
#include <cstring>
#include <iostream>
#include <stdexcept>
using namespace orbiter::production;
using std::ifstream;
void oapiTriggerRedrawArea(int panel,int vc,int area)
{
#ifdef ORBITER_NATIVE_COCKPIT
    if(auto* pane=ActiveCockpitPane())pane->TriggerRedrawArea(panel,vc,area);
#else
    throw std::runtime_error("Native panel redraw requires the cockpit build");
#endif
}
void oapiTriggerPanelRedrawArea(int panel,int area)
{
#ifdef ORBITER_NATIVE_COCKPIT
    if(auto* pane=ActiveCockpitPane())pane->TriggerPanelRedrawArea(panel,area);
#else
    throw std::runtime_error("Native panel redraw requires the cockpit build");
#endif
}
void oapiGetNavPos(NAVHANDLE handle, VECTOR3 *position)
{
    Vector p;
    static_cast<Nav*>(handle)->GPos(p);
    position->x = p.x;
    position->y = p.y;
    position->z = p.z;
}

oapi::UInt32 oapiGetNavType(NAVHANDLE handle)
{
    return static_cast<Nav*>(handle)->Type();
}

int oapiGetNavData(NAVHANDLE handle, NAVDATA *data)
{
    static_cast<Nav*>(handle)->GetData(data);
    return 0;
}
SURFHANDLE orbiter::production::RenderCockpitMfd(int id) {
#ifdef ORBITER_NATIVE_COCKPIT
    auto* pane=GetNativeRenderContext().cockpitPane;return pane?pane->GetMFDSurface(id):nullptr;
#else
    throw std::runtime_error("Native cockpit surface service is unavailable in this build");
#endif
}
SURFHANDLE orbiter::production::RenderCockpitVcMfd(int id,const VCMFDSPEC** spec) {
#ifdef ORBITER_NATIVE_COCKPIT
    auto* pane=GetNativeRenderContext().cockpitPane;*spec=pane?pane->GetVCMFDParams(id):nullptr;
    return pane && pane->GetVC() && pane->MFD(id)?pane->MFD(id)->Texture():nullptr;
#else
    throw std::runtime_error("Native virtual cockpit MFD service is unavailable in this build");
#endif
}
SURFHANDLE orbiter::production::RenderCockpitVcHud(const VCHUDSPEC** spec) {
#ifdef ORBITER_NATIVE_COCKPIT
    auto* pane=GetNativeRenderContext().cockpitPane;
    auto* vc=pane && pane->GetHUD()?pane->GetVC():nullptr;
    if(!vc)return nullptr;*spec=vc->GetHUDParams();return vc->GetHUDSurf();
#else
    throw std::runtime_error("Native virtual cockpit HUD service is unavailable in this build");
#endif
}
void orbiter::production::RenderCockpitOverlay() {
#ifdef ORBITER_NATIVE_COCKPIT
    auto* pane=GetNativeRenderContext().cockpitPane;
    if(!pane)throw std::logic_error("Native cockpit pane is not bound");pane->Render();
    if(auto *notes=GetNativeRenderContext().annotations)notes->Render();
#else
    throw std::runtime_error("Native cockpit overlay service is unavailable in this build");
#endif
}
MESHHANDLE oapiCreateMesh(oapi::UInt32 ngrp,MESHGROUP* grp)
{
    Mesh* mesh=new Mesh;
    for(oapi::UInt32 i=0;i<ngrp;i++)
        mesh->AddGroup(grp[i].Vtx,grp[i].nVtx,grp[i].Idx,grp[i].nIdx,grp[i].MtrlIdx,grp[i].TexIdx,grp[i].zBias,0,true);
    return mesh;
}
bool oapiAddMeshGroupBlock(MESHHANDLE mesh, oapi::UInt32 group, const NTVERTEX *vertices, oapi::UInt32 nv,
                           const oapi::UInt16 *indices, oapi::UInt32 ni)
{
    return static_cast<Mesh*>(mesh)->AddGroupBlock(group, vertices, nv, indices, ni);
}
oapi::UInt32 oapiAddMeshGroup(MESHHANDLE mesh,MESHGROUP* group)
{
    return static_cast<Mesh*>(mesh)->AddGroup(group->Vtx,group->nVtx,group->Idx,group->nIdx,
        group->MtrlIdx,group->TexIdx,group->zBias,0,true);
}
namespace {
Vessel* liveVessel(OBJHANDLE handle) {
    for(auto* vessel:GetNativeRenderContext().world->GetVessels())if(vessel==handle)return vessel;
    return nullptr;
}
Body* liveBody(OBJHANDLE handle) {
    auto* world=GetNativeRenderContext().world;
    for(int i=0;i<world->nObj();++i)if(world->GetObj(i)==handle)return world->GetObj(i);
    return nullptr;
}
VesselLifetimeServices& lifetime() {
    auto* result=GetNativeRenderContext().lifetime;
    if(!result)throw std::logic_error("Native vessel lifetime service is not bound");return *result;
}
void validateCreation(const char* name,const char* classname) {
    // Vessel headers preserve interior spaces, as used by NASSP crew and ALSEP.
    if(!name || !*name || std::strlen(name)>=64 || name[0]==' ' || name[std::strlen(name)-1]==' ' ||
       !classname || !*classname || std::strpbrk(name,"\r\n\t:;,") ||
       GetNativeRenderContext().world->GetVessel(name,true))throw std::runtime_error("Invalid or duplicate native vessel name/class");
    // The legacy Stage module uses its vessel name as a relative mesh path.
    if(std::strpbrk(name,"/\\")) {
        if(ResourceResolver::Normalize(classname)!="stage")
            throw std::runtime_error("Path separators are only allowed in legacy Stage vessel names");
        ResourceResolver::Normalize(name);
    }
}
}
OBJHANDLE oapiSetFocusObject(OBJHANDLE handle) {
    auto* vessel=liveVessel(handle);if(!vessel)return nullptr;
    return orbiter::production::SetFocusObject(lifetime(),vessel);
}
VESSEL* oapiGetFocusInterface() {auto* vessel=GetNativeRenderContext().focus;return vessel?vessel->GetModuleInterface():nullptr;}
OBJHANDLE oapiGetVesselByName(char* name) {return GetNativeRenderContext().world->GetVessel(name,true);}
OBJHANDLE oapiGetVesselByIndex(int index) {auto* world=GetNativeRenderContext().world;return index>=0 && index<world->nVessel()?world->GetVessel(index):nullptr;}
oapi::UInt32 oapiGetVesselCount() {return GetNativeRenderContext().world->nVessel();}
OBJHANDLE oapiCreateVessel(const char* name,const char* classname,const VESSELSTATUS& status) {
    validateCreation(name,classname);
    auto* vessel=new Vessel(GetNativeRenderContext().world,name,classname,status);
    GetVesselServices().InsertVessel(vessel);return vessel;
}
OBJHANDLE oapiCreateVesselEx(const char* name,const char* classname,const void* status) {
    validateCreation(name,classname);
    if(!status || (*static_cast<const int*>(status)!=1 && *static_cast<const int*>(status)!=2))
        throw std::runtime_error("Unsupported native vessel status version");
    auto* vessel=new Vessel(GetNativeRenderContext().world,name,classname,status);
    GetVesselServices().InsertVessel(vessel);return vessel;
}
bool oapiDeleteVessel(OBJHANDLE handle,OBJHANDLE alternative) {
    auto* vessel=liveVessel(handle);if(!vessel)return false;
    if(GetNativeRenderContext().camera->Target()==vessel && alternative) {
        auto* replacement=liveBody(alternative);if(!replacement || replacement==vessel)return false;
        lifetime().SetView(replacement,1);
    }
    vessel->RequestDestruct();return true;
}
namespace {char debugMessage[1024]{};void RenderLog(const char* text) {std::clog<<text<<'\n';}}
 double oapiCameraAperture ()
{
	return GetNativeRenderContext().camera->Aperture();
}

 void oapiCameraGlobalDir (VECTOR3 *gdir)
{
	const Vector gd = GetNativeRenderContext().camera->Direction();
	gdir->x = gd.x;
	gdir->y = gd.y;
	gdir->z = gd.z;
}

 void oapiCameraGlobalPos (VECTOR3 *gpos)
{
	const Vector *gp = GetNativeRenderContext().camera->GPosPtr();
	gpos->x = gp->x;
	gpos->y = gp->y;
	gpos->z = gp->z;
}

 bool oapiCameraInternal ()
{
	return GetNativeRenderContext().camera->IsInternal();
}

 OBJHANDLE oapiCameraProxyGbody ()
{
	return (OBJHANDLE)GetNativeRenderContext().camera->ProxyPlanet();
}

 void oapiCameraRotationMatrix (MATRIX3 *rmat)
{
	const Matrix &m = GetNativeRenderContext().camera->GRot();
	for (int i = 0; i < 9; i++) rmat->data[i] = m.data[i];

}

 int oapiCockpitMode ()
{
#ifdef ORBITER_NATIVE_COCKPIT
	auto *pane = GetNativeRenderContext().cockpitPane;
	return pane ? pane->GetPanelMode() : 0;
#else
	return 0;
#endif
}

void oapiCameraSetCockpitDir(double polar, double azimuth, bool)
{
    GetNativeRenderContext().camera->SetCockpitDir(polar, azimuth);
}

SURFHANDLE oapiLoadTexture(const char *fname, bool dynamic)
{
    auto *client = GetNativeRenderContext().graphics;
    return client ? client->clbkLoadTexture(fname, 8 & (dynamic ? 3 : 0)) : nullptr;
}

void oapiReleaseTexture(SURFHANDLE texture)
{
    if (auto *client = GetNativeRenderContext().graphics) client->ReleaseTextureResource(texture);
}
SURFHANDLE oapiLoadSurfaceEx(const char* name,oapi::UInt32 attributes,bool path)
{
    auto* client=GetNativeRenderContext().graphics;
    return client ? client->clbkLoadSurface(name,attributes,path) : nullptr;
}
SURFHANDLE oapiCreateTextureSurface(int width,int height)
{
    auto* client=GetNativeRenderContext().graphics;
    return client ? client->clbkCreateTexture(width,height) : nullptr;
}

SURFHANDLE oapiCreateSurfaceEx(int width, int height, oapi::UInt32 attrib)
{
    auto *client = GetNativeRenderContext().graphics;
    return client ? client->clbkCreateSurfaceEx(width, height, attrib) : nullptr;
}

SURFHANDLE oapiRegisterParticleTexture(char *name)
{
    auto *client = GetNativeRenderContext().graphics;
    return client ? client->clbkLoadTexture((std::string(name) + ".dds").c_str(), 0x8) : nullptr;
}

 oapi::Font *oapiCreateFont (int height, bool prop, char *face, FontStyle style)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	oapi::Font *font = NULL;
	if (gc) font = gc->CreateFontResource (height, prop, face, style, 0);
	return font;
}

 oapi::Pen *oapiCreatePen (int style, int width, oapi::UInt32 col)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	if (gc) return gc->CreatePenResource (style, width, col);
	else    return NULL;
}

 SURFHANDLE oapiCreateSurface (int width, int height)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	return (gc ? gc->CreateSurfaceResource (width, height) : NULL);
}

 char *oapiDebugString ()
{
	return debugMessage;
}

 void oapiDeleteMesh (MESHHANDLE hMesh)
{
	Mesh *mesh = (Mesh*)hMesh;
	if (mesh) delete mesh;
}

 ELEVHANDLE oapiElevationManager (OBJHANDLE hPlanet)
{
	Body *body = (Body*)hPlanet;
	if (body->Type() != OBJTP_PLANET) return 0;
	Planet *planet = (Planet*)body;
	return (ELEVHANDLE)planet->ElevMgr();
}

 void oapiEquToLocal (OBJHANDLE hObj, double lng, double lat, double rad, VECTOR3 *loc)
{
	if (((Body*)hObj)->s0) {
		Vector vloc;
		((Body*)hObj)->EquatorialToLocal(lng, lat, rad, vloc);
		loc->x = vloc.x, loc->y = vloc.y, loc->z = vloc.z;
	}
}

 OBJHANDLE oapiGetBaseByIndex (OBJHANDLE hPlanet, int index)
{
	Planet *p = (Planet*)hPlanet;
	if (index < 0 || index >= p->nBase()) return 0;
	return (OBJHANDLE)p->GetBase (index);
}

 oapi::UInt32 oapiGetBaseCount (OBJHANDLE hPlanet)
{
	Body *body = (Body*)hPlanet;
	return (body->Type() == OBJTP_PLANET ? ((Planet*)body)->nBase() : 0);
}

 OBJHANDLE oapiGetBasePlanet (OBJHANDLE hBase)
{
	return (OBJHANDLE)((Base*)hBase)->RefPlanet();
}

 oapi::UInt32 oapiGetColour (oapi::UInt32 red, oapi::UInt32 green, oapi::UInt32 blue)
{
	return ((red << 16) + (green << 8) + blue);
}

 OBJHANDLE oapiGetFocusObject ()
{
	return (OBJHANDLE)GetNativeRenderContext().focus;
}

 OBJHANDLE oapiGetGbodyByIndex (int index)
{
	return (GetNativeRenderContext().world ? GetNativeRenderContext().world->GetGravObj (index) : 0);
}

 oapi::UInt32 oapiGetGbodyCount ()
{
	return (GetNativeRenderContext().world ? GetNativeRenderContext().world->nGrav() : 0);
}

 void oapiGetGlobalPos (OBJHANDLE hObj, VECTOR3 *pos)
{
	if (((Body*)hObj)->s0) {
		Vector gp(((Body*)hObj)->GPos());
		pos->x = gp.x, pos->y = gp.y, pos->z = gp.z;
	}
}

 double oapiGetMass (OBJHANDLE hObj)
{
	return ((Body*)hObj)->Mass();
}

 const char* oapiGetMeshFilename(MESHHANDLE hMesh)
{
	return hMesh ? ((Mesh*)hMesh)->GetName() : NULL;
}

 int oapiGetMeshGroup (DEVMESHHANDLE hMesh, oapi::UInt32 grpidx, GROUPREQUESTSPEC *grs)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	return (gc ? gc->MeshGroup (hMesh, grpidx, grs) : -1);
}

int oapiEditMeshGroup (DEVMESHHANDLE hMesh, oapi::UInt32 grpidx, GROUPEDITSPEC *ges)
{
    auto *gc = GetNativeRenderContext().graphics;
    return gc ? gc->EditMeshGroup(hMesh, static_cast<int>(grpidx), ges) : -1;
}

bool oapiSetTexture (DEVMESHHANDLE hMesh, oapi::UInt32 texidx, SURFHANDLE tex)
{
    auto *gc = GetNativeRenderContext().graphics;
    return gc && gc->SetMeshTexture(hMesh, static_cast<int>(texidx), tex);
}

int oapiSetMaterial (DEVMESHHANDLE hMesh, oapi::UInt32 matidx, const MATERIAL *mat)
{
    auto *gc = GetNativeRenderContext().graphics;
    return gc ? gc->SetMeshMaterial(hMesh, static_cast<int>(matidx), mat) : 1;
}

 OBJHANDLE oapiGetObjectByIndex (int index)
{
	return (OBJHANDLE)(GetNativeRenderContext().world ? GetNativeRenderContext().world->GetObj (index) : 0);
}

 oapi::UInt32 oapiGetObjectCount ()
{
	return (GetNativeRenderContext().world ? GetNativeRenderContext().world->nObj() : 0);
}

 void oapiGetObjectName (OBJHANDLE hObj, char *name, int n)
{
	strncpy (name, ((Body*)hObj)->Name(), n);
}

 const void *oapiGetObjectParam (OBJHANDLE hObj, oapi::UInt32 paramtype)
{
	switch (((Body*)hObj)->Type()) {
	case OBJTP_VESSEL:
		return ((Vessel*)hObj)->GetParam (paramtype);
	case OBJTP_PLANET:
		return ((Planet*)hObj)->GetParam (paramtype);
	default:
		return ((Body*)hObj)->GetParam (paramtype);
	}
}

 int oapiGetObjectType (OBJHANDLE hObj)
{
	int i;

	Body *body = (Body*)hObj;

	// Try for celestial body
	CelestialBody *cbody = 0;
	try {
		cbody = dynamic_cast<CelestialBody*>(body);
	}
	catch(...) {
		cbody = 0;
	}
	if (cbody) return body->Type();

	// Try for surface base
	Base *base = 0;
	try {
		base = dynamic_cast<Base*>(body);
	}
	catch(...) {
		base = 0;
	}
	if (base) return body->Type();

	// Try for vessel. Here we go through the list of current
	// vessels, to avoid deleted vessels (which may still cast ok)
	for (i = 0; i < GetNativeRenderContext().world->nVessel(); i++) {
		if (body == GetNativeRenderContext().world->GetVessel(i))
			return body->Type();
	}

	return OBJTP_INVALID;
}

 bool oapiGetPause ()
{
	return !!GetNativeRenderContext().paused;
}

 const ATMCONST *oapiGetPlanetAtmConstants (OBJHANDLE hPlanet)
{
	return ((Planet*)hPlanet)->AtmParams ();
}

 void oapiGetPlanetAtmParams (OBJHANDLE hPlanet, double rad, ATMPARAM *prm)
{
	// This should operate directly on altitude
	Planet *planet = (Planet*)hPlanet;
	planet->GetAtmParam (rad - planet->Size(), 0, 0, prm);
}

 void oapiGetRotationMatrix (OBJHANDLE hObj, MATRIX3 *mat)
{
	if (((Body*)hObj)->s0) {
		const Matrix& m = ((Body*)hObj)->GRot();
		for (int i = 0; i < 9; i++) mat->data[i] = m.data[i];
	}
}

 bool oapiGetShowGrapplePoints ()
{
	return GetNativeRenderContext().showGrapple;
}

void oapiSetShowGrapplePoints (bool show)
{
	GetNativeRenderContext().showGrapple = show;
}

bool oapiGetSurfaceSize(SURFHANDLE hSrf, int *width, int *height)
{
	auto* gc = GetNativeRenderContext().graphics;
	return (gc ? gc->clbkGetSurfaceSize(hSrf, (oapi::UInt32*)width, (oapi::UInt32*)height) : false);
}

void WriteScenario_state (FILEHANDLE f, char *tag, const AnimState &s)
{
	char cbuf[256];
	sprintf (cbuf, "%d %0.4f", s.action-1, s.pos);
	oapiWriteScenario_string (f, tag, cbuf);
}

void sscan_state (char *str, AnimState &s)
{
	int a;
	double p;
	sscanf (str, "%d%lf", &a, &p);
	s.action = (AnimState::Action)(a+1);
	s.pos = p;
}

 double oapiGetSimStep ()
{
	return GetNativeRenderContext().time->SimDT;
}

 double oapiGetSimTime ()
{
	return GetNativeRenderContext().time->SimT0;
}

static bool IsValidBodyHandle (const PlanetarySystem *psys, const Body *body)
{
	if (!body) return false;
	if (!psys) return true;
	if (psys->isObject (body)) return true;
	for (size_t i = 0; i < psys->nPlanet(); ++i) {
		const Planet *planet = psys->GetPlanet (static_cast<int>(i));
		if (!planet) continue;
		for (orbiter::production::UInt32 j = 0; j < planet->nBase(); ++j)
			if (planet->GetBase (j) == body) return true;
	}
	return false;
}

 double oapiGetSize (OBJHANDLE hObj)
{
	const auto *body = static_cast<const Body*>(hObj);
	if (!IsValidBodyHandle (GetNativeRenderContext().world, body)) return 0.0;
	return body->Size();
}

 oapi::Sketchpad *oapiGetSketchpad (SURFHANDLE surf)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	oapi::Sketchpad *skp = NULL;
	if (gc && surf) skp = gc->AcquireSketchpad (surf);
	return skp;
}

 double oapiGetSysTime ()
{
	return GetNativeRenderContext().time->SysT0;
}

 SURFHANDLE oapiGetTextureHandle (MESHHANDLE hMesh, oapi::UInt32 texidx)
{
	Mesh *mesh = (Mesh*)hMesh;
	return (mesh ? mesh->GetTexture (texidx-1) : 0);
}

 VESSEL *oapiGetVesselInterface (OBJHANDLE hVessel)
{
	if (((Body*)hVessel)->Type() != OBJTP_VESSEL) return 0;
	else return ((Vessel*)hVessel)->GetModuleInterface();
}

 VECTOR3 oapiGetWindVector (OBJHANDLE hPlanet, double lng, double lat, double alt, int frame, double *windspeed)
{
	return MakeVECTOR3 (((Planet*)hPlanet)->WindVelocity (lng, lat, alt, frame, 0, windspeed));
}

 void oapiGlobalToEqu (OBJHANDLE hObj, const VECTOR3 &glob, double *lng, double *lat, double *rad)
{
	if (((Body*)hObj)->s0) {
		Vector vglob(glob.x, glob.y, glob.z);
		((Body*)hObj)->GlobalToEquatorial(vglob, *lng, *lat, *rad);
	}
}

 MESHHANDLE oapiLoadMesh (const char *fname)
{
	// Retain the original optional SDK load behavior (e.g. invisible small-body
    // shape probes). Required vessel meshes use the strict MeshServices loader.
    const auto* resources=GetNativeRenderContext().meshFiles;
    const std::string relative=ResourceResolver::Normalize(std::string(fname)+".msh");
    ifstream ifs(resources->Contains(relative)?resources->Resolve(relative):resources->Root()/relative);
	Mesh *mesh = new Mesh; GetRigidBodyServices().TraceAllocation(__FILE__,__LINE__);
	ifs >> *mesh;
	return (MESHHANDLE)mesh;
}

 const MESHHANDLE oapiLoadMeshGlobal (const char *fname)
{
	auto mesh=GetVesselServices().Meshes().LoadMesh(fname);
	if(GetNativeRenderContext().graphics) GetNativeRenderContext().graphics->StoreMesh((MESHHANDLE)mesh,fname);
	return (const MESHHANDLE)mesh;
}

 void oapiLocalToEqu (OBJHANDLE hObj, const VECTOR3 &loc, double *lng, double *lat, double *rad)
{
	if (((Body*)hObj)->s0) {
		Vector vloc(loc.x, loc.y, loc.z);
		((Body*)hObj)->LocalToEquatorial(vloc, *lng, *lat, *rad);
	}
}

 MESHGROUP *oapiMeshGroup (MESHHANDLE hMesh, oapi::UInt32 idx)
{
	if (!hMesh) {
		static bool errecho = true;
		if (errecho) {
			RenderLog("Invalid mesh handle. Returned NULL. (Continuing)");
			errecho = false;
		}
		return 0;
	}
	return (MESHGROUP*)(((Mesh*)hMesh)->GetGroup (idx));
}

 oapi::UInt32 oapiMeshGroupCount (MESHHANDLE hMesh)
{
	if (!hMesh) {
		static bool errecho = true;
		if (errecho) {
			RenderLog("Invalid mesh handle. Returned 0. (Continuing)");
			errecho = false;
		}
		return 0;
	}
	return ((Mesh*)hMesh)->nGroup();
}

 MESHGROUPEX *oapiMeshGroupEx (MESHHANDLE hMesh, oapi::UInt32 idx)
{
	return (MESHGROUPEX*)(((Mesh*)hMesh)->GetGroup (idx));
}

 MATERIAL *oapiMeshMaterial (MESHHANDLE hMesh, oapi::UInt32 idx)
{
	return ((Mesh*)hMesh)->GetMaterial (idx);
}

 oapi::UInt32 oapiMeshMaterialCount (MESHHANDLE hMesh)
{
	return ((Mesh*)hMesh)->nMaterial();
}

 oapi::UInt32 oapiMeshTextureCount (MESHHANDLE hMesh)
{
	return ((Mesh*)hMesh)->nTexture();
}

 bool oapiPlanetHasAtmosphere (OBJHANDLE hPlanet)
{
	return ((Planet*)hPlanet)->HasAtmosphere();
}

 void oapiReleaseFont (oapi::Font *font)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	if (gc) gc->ReleaseFontResource (font);
}

 void oapiReleasePen (oapi::Pen *pen)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	if (gc) gc->ReleasePenResource (pen);
}

 void oapiReleaseSketchpad (oapi::Sketchpad *skp)
{
	NativeGraphics *gc = GetNativeRenderContext().graphics;
	if (gc && skp) gc->ReleaseSketchpadResource (skp);
}

 double oapiSurfaceElevation (OBJHANDLE hPlanet, double lng, double lat)
{
	Body *body = (Body*)hPlanet;
	if (body->Type() != OBJTP_PLANET) return 0.0;
	Planet *planet = (Planet*)body;
	ElevationManager *emgr = planet->ElevMgr();
	return (emgr ? emgr->Elevation (lat, lng) : 0.0);
}

 void oapiWriteLog (char *line)
{
	RenderLog (line);
}

oapi::Font* oapiCreateFont(int height,bool prop,const char* face,FontStyle style,int orientation)
{return GetNativeRenderContext().graphics->CreateFontResource(height,prop,face,style,orientation);}
#ifndef ORBITER_NATIVE_COCKPIT
void oapiAddNotification(int type,const char* title,const char* message)
{std::clog<<title<<": "<<message<<'\n';}
#endif
namespace orbiter::production {
namespace {NativeRenderContext* current=nullptr;}
NativeRenderContext* BindNativeRenderContext(NativeRenderContext* next)
{auto* old=current;current=next;return old;}
Pane* ActiveCockpitPane()
{return current ? current->cockpitPane : nullptr;}
NativeRenderContext& GetNativeRenderContext()
{if(!current) throw std::logic_error("Native production render context is unbound");return *current;}
const void* RenderConfig(oapi::UInt32 id) {return GetNativeRenderContext().configuration->GetParam(id);}
bool RenderTexturePath(const char* name,char* path,bool planet)
{
    return RenderTexturePath(name,path,planet,256);
}
bool RenderTexturePath(const char* name,char* path,bool planet,std::size_t capacity)
{
    if(!path || !capacity) return false;
    const auto* resources=planet?GetNativeRenderContext().planetTextures:GetNativeRenderContext().textures;
    if(!resources) throw std::logic_error("Native texture resources are unbound");
    std::filesystem::path result;
    if(!planet && GetNativeRenderContext().highTextures && GetNativeRenderContext().highTextures->Contains(name)) {
        result=GetNativeRenderContext().highTextures->Resolve(name);
        const auto text=result.string();
        if(text.size()>=capacity)throw std::runtime_error("Texture path too long");
        std::strcpy(path,text.c_str());
        return true;
    }
    if(resources->Contains(name)) result=resources->Resolve(name);
    else if(resources->ContainsDirectory(name)) result=resources->ResolveDirectory(name);
    else if(planet) result=resources->Root()/ResourceResolver::Normalize(name);
    else return false;
    const auto text=result.string();
    if(text.size()>=capacity) throw std::runtime_error("Renderer asset path exceeds its buffer contract");
    std::strcpy(path,text.c_str());
    return true;
}
void RenderRegisterVisual(OBJHANDLE object,VISHANDLE visual) {static_cast<Body*>(object)->RegisterVisual(visual);}
void RenderUnregisterVisual(OBJHANDLE object) {static_cast<Body*>(object)->UnregisterVisual();}
oapi::UInt32 RenderBaseTiles(OBJHANDLE object,const SurftileSpec** tiles) {return static_cast<Base*>(object)->GetTileList(tiles);}
void RenderBaseStructures(OBJHANDLE object,MESHHANDLE** a,oapi::UInt32* na,MESHHANDLE** b,oapi::UInt32* nb)
{static_cast<Base*>(object)->ExportBaseStructures(reinterpret_cast<Mesh***>(a),na,reinterpret_cast<Mesh***>(b),nb);}
void RenderBaseShadows(OBJHANDLE object,MESHHANDLE** mesh,double** elevations,oapi::UInt32* count)
{static_cast<Base*>(object)->ExportShadowGeometry(reinterpret_cast<Mesh***>(mesh),elevations,count);}
bool RenderElevationGrid(ELEVHANDLE handle,int a,int b,int c,int d,int e,int f,std::int16_t* parent,float* result,double* mean)
{if(!handle)return false;static_cast<ElevationManager*>(handle)->ElevationGrid(a,b,c,d,e,f,parent,result,mean);return true;}
bool RenderElevationGrid(ELEVHANDLE handle,int a,int b,int c,int d,int e,int f,std::int16_t* parent,std::int16_t* result,double* mean)
{if(!handle)return false;static_cast<ElevationManager*>(handle)->ElevationGrid(a,b,c,d,e,f,parent,result,mean);return true;}
const std::vector<SceneLabelList>& RenderCelestialMarkers() {return GetNativeRenderContext().world->LabelList();}
oapi::UInt32 RenderSurfaceMarkers(OBJHANDLE object,const SceneLabelList** lists)
{int count;*lists=static_cast<Planet*>(object)->LabelList(&count);return count;}
oapi::UInt32 RenderSurfaceLegend(OBJHANDLE object,const SceneLabelType** types)
{auto* planet=static_cast<Planet*>(object);*types=planet->LabelLegend();return planet->NumLabelLegend();}
void RenderDetachParticle(OBJHANDLE vessel,oapi::ParticleStream* stream) {static_cast<Vessel*>(vessel)->DelParticleStream(stream);}
bool RenderHasCelestialModule(OBJHANDLE body) {return GetCelestialServices().HasModule(*static_cast<CelestialBody*>(body));}
OBJHANDLE RenderCelestialParent(OBJHANDLE body) {return const_cast<CelestialBody*>(static_cast<CelestialBody*>(body)->Primary());}
}

OBJHANDLE oapiGetGbodyByName (char *name)
{
	return (GetNativeRenderContext().world ? GetNativeRenderContext().world->GetGravObj (name, true) : 0);
}

double oapiGetPlanetObliquity (OBJHANDLE hPlanet)
{
	return ((Planet*)hPlanet)->Obliquity();
}

double oapiGetPlanetTheta (OBJHANDLE hPlanet)
{
	return ((Planet*)hPlanet)->EqLng();
}

void oapiBlt(SURFHANDLE target,SURFHANDLE source,int x,int y,int sx,int sy,int width,int height,oapi::UInt32 color_key) {
    if(!source || !target)return;
    auto* graphics=GetNativeRenderContext().graphics;
    if(!graphics)return;
    // The original OrbiterAPI.cpp warns once and ignores this obsolete SDK
    // argument. It always delegates the same rectangle with default flags.
    if(color_key!=SURF_NO_CK) {
        static bool warn=true;
        if(warn){std::clog<<"Obsolete oapiBlt: colour key argument not supported by graphics client\n";warn=false;}
    }
    if(!graphics->clbkBlt(target,x,y,source,sx,sy,width,height))throw std::runtime_error("Native oapiBlt: graphics surface copy failed");
}

void oapiBlt(SURFHANDLE target,SURFHANDLE source,
    const oapi::SdkRectangle* targetRect,const oapi::SdkRectangle* sourceRect)
{
    if(!source || !target || !targetRect || !sourceRect)return;
    const int tw=targetRect->right-targetRect->left;
    const int th=targetRect->bottom-targetRect->top;
    const int sw=sourceRect->right-sourceRect->left;
    const int sh=sourceRect->bottom-sourceRect->top;
    if(tw<=0 || th<=0 || sw<=0 || sh<=0)return;
    if(auto* graphics=GetNativeRenderContext().graphics) {
        graphics->clbkScaleBlt(target,targetRect->left,targetRect->top,tw,th,
            source,sourceRect->left,sourceRect->top,sw,sh);
    }
}

void oapiSetSurfaceColourKey(SURFHANDLE surface,oapi::UInt32 key)
{
    if(surface)
        if(auto* graphics=GetNativeRenderContext().graphics)
            graphics->clbkSetSurfaceColourKey(surface,key);
}

oapi::Brush* oapiCreateBrush(oapi::UInt32 color) {
    auto* graphics=GetNativeRenderContext().graphics;return graphics?graphics->clbkCreateBrush(color):nullptr;
}
void oapiReleaseBrush(oapi::Brush* brush) {
    if(auto* graphics=GetNativeRenderContext().graphics)graphics->clbkReleaseBrush(brush);
}
void oapiDestroySurface(SURFHANDLE surface) {
    if(auto* graphics=GetNativeRenderContext().graphics)graphics->ReleaseTextureResource(surface);
}
void oapiClearSurface(SURFHANDLE surface,oapi::UInt32 color) {
    if(!surface)return;
    if(auto* graphics=GetNativeRenderContext().graphics)
        if(!graphics->clbkFillSurface(surface,color))throw std::runtime_error("Native oapiClearSurface: graphics fill failed");
}
void oapiColourFill(SURFHANDLE target,oapi::UInt32 color,int x,int y,int width,int height) {
    if(!target)return;
    if(auto* graphics=GetNativeRenderContext().graphics) {
        if(width && height)graphics->clbkFillSurface(target,x,y,width,height,color);
        else graphics->clbkFillSurface(target,color);
    }
}
