// Copyright (c) Martin Schweiger
// Licensed under the MIT License

// ==============================================================
//   ORBITER VISUALISATION PROJECT (OVP)
//   D3D7 Client module
// ==============================================================

// ==============================================================
// Scene.cpp
// Class Scene
//
// A "Scene" represents the 3-D world as seen from a specific
// viewpoint ("camera"). Each scene therefore has a camera object
// associated with it. The Orbiter core supports a single
// camera, but in principle a graphics client could define
// multiple scenes and render them simultaneously into separate
// windows (or into MFD display surfaces, etc.)
// ==============================================================

#include "Scene.h"
#include <algorithm>
#include "Evidence.h"
#include "OGLCamera.h"
#include "OGLMesh.h"
#include "VPlanet.h"
#include "HazeMgr.h"
#include "VVessel.h"
#include "VBase.h"
#include "Particle.h"
#include "Renderer.h"
#include <cmath>
#include <cstring>
#include "Light.h"
//#include "CSphereMgr.h"

namespace {
bool ClipViewportLine(double &x0, double &y0, double &x1, double &y1, double maxX, double maxY)
{
    double t0 = 0.0, t1 = 1.0;
    const double dx = x1 - x0, dy = y1 - y0;
    const auto clip = [&](double p, double q) {
        if (std::abs(p) < 1e-12) return q >= 0.0;
        const double r = q / p;
        if (p < 0.0) {
            if (r > t1) return false;
            if (r > t0) t0 = r;
        } else {
            if (r < t0) return false;
            if (r < t1) t1 = r;
        }
        return true;
    };
    if (!clip(-dx, x0) || !clip(dx, maxX - x0) || !clip(-dy, y0) || !clip(dy, maxY - y0)) return false;
    const double nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy;
    const double nx1 = x0 + t1 * dx, ny1 = y0 + t1 * dy;
    x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
    return true;
}
} // namespace

static bool Vector3Matrix4Multiply (glm::fvec3 *res, const glm::fvec3 *v, const glm::fmat4 &mat)
{
    float x = v->x* mat[0][0] + v->y*mat[1][0] + v->z* mat[2][0] + mat[3][0];
    float y = v->x* mat[0][1] + v->y*mat[1][1] + v->z* mat[2][1] + mat[3][1];
    float z = v->x* mat[0][2] + v->y*mat[1][2] + v->z* mat[2][2] + mat[3][2];
    float w = v->x* mat[0][3] + v->y*mat[1][3] + v->z* mat[2][3] + mat[3][3];

    if (fabs (w) < 1e-5f) return false;

    res->x = x/w;
    res->y = y/w;
    res->z = z/w;
    return true;
}

using namespace oapi;
/*
static D3DMATRIX ident = {
	1,0,0,0,
	0,1,0,0,
	0,0,1,0,
	0,0,0,1
};
*/
OGLMaterial def_mat = {{1,1,1,1},{1,1,1,1},{1,1,1,1},{0,0,0,1},0};
const double LABEL_DISTLIMIT = 0.6;

struct PList { // auxiliary structure for object distance sorting
	vObject *vo; // Both planets and stars use this distance-sorted render list.
	double dist;
};

Scene::Scene (int w, int h)
{
	viewW = w, viewH = h;
	stencilDepth = 8;
//	zclearflag = D3DCLEAR_ZBUFFER;
//	if (stencilDepth) zclearflag |= D3DCLEAR_STENCIL;
	light = nullptr; // Also permit clean teardown before PostCreation or after an initialization error.
	cam = new OGLCamera (w, h);
	csphere = new OGLCelestialSphere ();
	vobjFirst = vobjLast = NULL;
	nstream = 0;
	particleUpdateTime = oapiGetSimTime();
	iVCheck = 0;
	surfLabelsActive = false;
	if (!g_client->GetRenderParam (RP_MAXLIGHTS, &maxlight)) maxlight = 8;
	int maxlight_request = *(int*)g_client->GetConfigParam (CFGPRM_MAXLIGHT);
	if (maxlight_request) maxlight = std::min (maxlight, maxlight_request);
	lightlist = new LIGHTLIST[maxlight];
	memset (&bg_rgba, 0, sizeof (VECTOR3));
	InitResources();
	//cspheremgr = new CSphereManager (_gc, this);
}

Scene::~Scene ()
{
	while (vobjFirst) {
		DelVisualRec (vobjFirst);
	}
	delete cam;
	delete csphere;
	delete light;
	//delete cspheremgr;
	if (nstream) {
		for (int j = 0; j < nstream; j++)
			delete pstream[j];
		delete []pstream;
	}
	delete []lightlist;
	ExitResources();
}

void Scene::SetViewportSize (int w, int h)
{
	viewW = w;
	viewH = h;
	if (cam) cam->SetSize(w, h);
}

void Scene::UpdateVesselAnimations ()
{
	for (VOBJREC *pv = vobjFirst; pv; pv = pv->next) {
		if (pv->vobj && pv->vobj->IsActive() && oapiGetObjectType(pv->vobj->Object()) == OBJTP_VESSEL)
			static_cast<vVessel*>(pv->vobj)->UpdateAnimations();
	}
}

void Scene::Initialise ()
{
	OBJHANDLE hSun = oapiGetGbodyByIndex(0); // generalise later
	light = new OGLLight (hSun, OGLLight::Directional, this, 0);
	light->light.enabled = 1;
	g_client->mRenderContext.ambient = *(oapi::UInt32*)g_client->GetConfigParam (CFGPRM_AMBIENTLEVEL) * 0x01010101;

    // Use the state cache consistently. A raw glDisable(GL_BLEND) here left
    // the cache claiming blending was enabled, making cloud alpha opaque.
    Renderer::Sync();

    // Set miscellaneous renderstates
	/*
	dev->SetRenderState (D3DRENDERSTATE_DITHERENABLE, TRUE);
    dev->SetRenderState (D3DRENDERSTATE_ZENABLE, TRUE);
	dev->SetRenderState (D3DRENDERSTATE_FILLMODE, *(bool*)gc->GetConfigParam (CFGPRM_WIREFRAME) ? D3DFILL_WIREFRAME : D3DFILL_SOLID);
	dev->SetRenderState (D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
	dev->SetRenderState (D3DRENDERSTATE_SPECULARENABLE, FALSE);
    dev->SetRenderState (D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
	dev->SetRenderState (D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
	dev->SetRenderState (D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
	dev->SetRenderState (D3DRENDERSTATE_NORMALIZENORMALS, FALSE);
	dev->SetRenderState (D3DRENDERSTATE_ZBIAS, 0);
	dev->SetRenderState (D3DRENDERSTATE_WRAP0, 0);
	dev->SetRenderState (D3DRENDERSTATE_AMBIENT, *(oapi::UInt32*)gc->GetConfigParam (CFGPRM_AMBIENTLEVEL) * 0x01010101);

	// Set texture renderstates
    dev->SetTextureStageState (0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState (0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState (0, D3DTSS_COLOROP,   D3DTOP_MODULATE);
	dev->SetTextureStageState (0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
	dev->SetTextureStageState (0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
	dev->SetTextureStageState (1, D3DTSS_MINFILTER, D3DTFN_LINEAR);
	dev->SetTextureStageState (1, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
	*/
}

double Scene::ApparentRadiusPixels(OBJHANDLE object) const
{
	VECTOR3 position;
	oapiGetGlobalPos(object, &position);
	const double distance = std::max(0.1, dist(position, *cam->GetGPos()));
	return oapiGetSize(object) * viewH / (distance * cam->GetTanAp());
}

void Scene::CheckVisual (OBJHANDLE hObj)
{
	const double apprad = ApparentRadiusPixels(hObj);

	VOBJREC *pv = FindVisual (hObj);
	if (!pv) pv = AddVisualRec (hObj);

	if (pv->vobj->IsActive()) {
		if (apprad < 1.0) pv->vobj->Activate (false);
	} else {
		if (apprad > 2.0) pv->vobj->Activate (true);
	}
#ifdef UNDEF
	if (pv) { // object has an associated visual
		if (apprad < 1.0) DelVisualRec (pv); // delete visual
	} else {  // object has not visual
		if (apprad > 2.0) AddVisualRec (hObj); // create visual
	}
#endif
	// the range check has a small hysteresis to avoid continuous
	// creation/deletion for objects at the edge of visibility
}

const OGLLight *Scene::GetLight () const
{
	return light;
}

Scene::VOBJREC *Scene::FindVisual (OBJHANDLE hObj)
{
	VOBJREC *pv;
	for (pv = vobjFirst; pv; pv = pv->next) {
		if (pv->vobj->Object() == hObj) return pv;
	}
	return NULL;
}

void Scene::DelVisualRec (VOBJREC *pv)
{
	// unlink the entry
	if (pv->prev) pv->prev->next = pv->next;
	else          vobjFirst = pv->next;

	if (pv->next) pv->next->prev = pv->prev;
	else          vobjLast = pv->prev;

	// delete the visual, its children and the entry itself
	Evidence::Visual("unregister",pv->vobj->GetObject());
	g_client->UnregisterVisObject (pv->vobj->GetObject());
	delete pv->vobj;
	delete pv;
}

Scene::VOBJREC *Scene::AddVisualRec (OBJHANDLE hObj)
{
	// create the visual and entry
    auto entry=std::make_unique<VOBJREC>();
    auto visual=std::unique_ptr<vObject>(vObject::Create(hObj,this));
    entry->vobj=visual.get();
    try {
        g_client->RegisterVisObject(hObj,(VISHANDLE)visual.get());
        Evidence::Visual("register",hObj);
    } catch(...) {
        // A module can fail after the engine has stored the visual handle.
        // Undo that registration before releasing its not-yet-linked visual.
        g_client->UnregisterVisObject(hObj);
        throw;
    }
    VOBJREC* pv=entry.release();visual.release();

	// link entry to end of list
	pv->prev = vobjLast;
	pv->next = NULL;
	if (vobjLast) vobjLast->next = pv;
	else          vobjFirst = pv;
	vobjLast = pv;
	return pv;
}

void Scene::AddLocalLight (const LightEmitter *le, const vObject *vo, int idx)
{
	OGLLight lght;
	switch (le->GetType()) {
	case LightEmitter::LT_POINT: {
		lght.light.dltType = OGLLight::Point;
		lght.light.dvRange = (float)((PointLight*)le)->GetRange();
		const double *att = ((PointLight*)le)->GetAttenuation();
		lght.light.dvAttenuation0 = (float)att[0];
		lght.light.dvAttenuation1 = (float)att[1];
		lght.light.dvAttenuation2 = (float)att[2];
		} break;
	case LightEmitter::LT_SPOT: {
		lght.light.dltType = OGLLight::Spot;
		lght.light.dvRange = (float)((SpotLight*)le)->GetRange();
		const double *att = ((SpotLight*)le)->GetAttenuation();
		lght.light.dvAttenuation0 = (float)att[0];
		lght.light.dvAttenuation1 = (float)att[1];
		lght.light.dvAttenuation2 = (float)att[2];


		float P = float(((SpotLight*)le)->GetPenumbra());
		float U = float(((SpotLight*)le)->GetUmbra());
		if (P > 3.05f) P = 3.05f;
		if (U > 2.96f) U = 2.96f;
		float cosp = cos(P * 0.5f);
		float cosu = cos(U * 0.5f);
		float tanp = tan(P * 0.5f);

		lght.light.dvFalloff = 1.0f;
		lght.light.dvTheta = 1.0f / std::max(1e-5f, cosu - cosp);
		lght.light.dvPhi = cosp;
		} break;
	}
	double intens = le->GetIntensity();
	const COLOUR4 &col_d = le->GetDiffuseColour();
	lght.light.dcvDiffuse = { (float)(col_d.r*intens),
						(float)(col_d.g*intens),
						(float)(col_d.b*intens),
						(float)(col_d.a*intens)};
	const COLOUR4 &col_s = le->GetSpecularColour();
	lght.light.dcvSpecular = {(float)(col_s.r*intens),
						(float)(col_s.g*intens),
						(float)(col_s.b*intens),
						(float)(col_s.a*intens)};
	const COLOUR4 &col_a = le->GetAmbientColour();
	lght.light.dcvAmbient = { (float)(col_a.r*intens),
						(float)(col_a.g*intens),
						(float)(col_a.b*intens),
						(float)(col_a.a*intens)};
	if (lght.light.dltType != OGLLight::Directional) {
		const VECTOR3 pos = le->GetPosition();
		glm::vec3 p = { (float)pos.x, (float)pos.y, (float)pos.z };
		Vector3Matrix4Multiply (&lght.light.dvPosition, &p, vo->MWorld());
	}
	if (lght.light.dltType != OGLLight::Point) {
		MATRIX3 grot;
		oapiGetRotationMatrix (vo->Object(), &grot);
		VECTOR3 d = mul (grot, le->GetDirection());
		lght.light.dvDirection = {(float)d.x, (float)d.y, (float)d.z};
	}
	lght.idx = idx;
	Renderer::SetLight (&lght);
	Renderer::LightEnable (idx, true);
}

void Scene::Update ()
{
	cam->Update (); // update camera parameters
	// The focus vessel can use its visual to position attachments on the first tick.
	CheckVisual(oapiGetFocusObject());
	// Scenario vessels already exist before the renderer subscribes to creations.
	// Show visible docking targets on the first frame, even at low rendering rates.
	if (initialVesselsPending) {
		initialVesselsPending = false;
		const auto count = oapiGetVesselCount();
		for (unsigned i = 0; i < count; ++i) {
			const auto vessel = oapiGetVesselByIndex(i);
			if (ApparentRadiusPixels(vessel) > 2.0) CheckVisual(vessel);
		}
		const int total = oapiGetObjectCount();
		for (int i = 0; i < total; ++i) {
			const auto obj = oapiGetObjectByIndex(i);
			const int type = oapiGetObjectType(obj);
			if (type == OBJTP_PLANET || type == OBJTP_STAR) {
				if (type == OBJTP_STAR || obj == oapiCameraProxyGbody() || ApparentRadiusPixels(obj) > 2.0)
					CheckVisual(obj);
			}
		}
	}
	// Creation notifications precede engine PostCreation/finalization. Register
	// immediately, then refresh visibility with the finalized body/current camera.
	for (auto body:pendingVessels) CheckVisual(body);
	pendingVessels.clear();

	light->Update (); // update light sources

	// check object visibility (one object per frame in the interest
	// of scalability)
	int nobj = oapiGetObjectCount();
	if (iVCheck >= nobj) iVCheck = 0;
	OBJHANDLE hObj = oapiGetObjectByIndex (iVCheck++);
	CheckVisual (hObj);

	// update all existing visuals
	for (VOBJREC *pv = vobjFirst; pv; pv = pv->next) {
		vObject *vo = pv->vobj;
		//OBJHANDLE hObj = vo->Object();
		vo->Update();
	}

	// A rendered frame may follow several simulation steps, or none.
	const double simTime = oapiGetSimTime();
	if (simTime < particleUpdateTime) {
		for (int i = 0; i < nstream; ++i)
			pstream[i]->Timejump();
		particleUpdateTime = simTime;
	}
	if (!oapiGetPause() && simTime > particleUpdateTime) {
		const double elapsed = simTime - particleUpdateTime;
		particleUpdateTime = simTime;
		for (int i = 0; i < nstream;) {
			if (pstream[i]->Expired()) DelParticleStream (i);
			else pstream[i++]->Update(elapsed);
		}
	}
}

VECTOR3 Scene::SkyColour ()
{
	VECTOR3 col = {0,0,0};
	OBJHANDLE hProxy = oapiCameraProxyGbody();
	if (hProxy && oapiPlanetHasAtmosphere (hProxy)) {
		const ATMCONST *atmp = oapiGetPlanetAtmConstants (hProxy);
		VECTOR3 rc, rp, pc;
		oapiCameraGlobalPos (&rc);
		oapiGetGlobalPos (hProxy, &rp);
		pc = rc-rp;
		double cdist = length (pc);
		if (cdist < atmp->radlimit) {
			ATMPARAM prm;
			oapiGetPlanetAtmParams (hProxy, cdist, &prm);
			normalise (rp);
			double coss = dotp (pc, rp) / -cdist;
			double intens = std::min (1.0,(1.0839*coss+0.4581)) * sqrt (prm.rho/atmp->rho0);
			// => intensity=0 at sun zenith distance 115�
			//    intensity=1 at sun zenith distance 60�
			if (intens > 0.0)
				col += _V(atmp->color0.x*intens, atmp->color0.y*intens, atmp->color0.z*intens);
		}
		for (int i = 0; i < 3; i++)
			if (col.data[i] > 1.0) col.data[i] = 1.0;
	}
	return col;
}

void Scene::Render (bool cockpitOverlay)
{
	int i;
	int n;
	VOBJREC *pv;

	Update (); // update camera and visuals
	Renderer::SetViewPort(cam->GetWidth(),cam->GetHeight());

	VECTOR3 bgcol = SkyColour();
	bg_rgba = bgcol;
	int bglvl = 0;
	//if (bg_rgba) { // suppress stars darker than the background
		bglvl = 255.0*(bg_rgba.x + bg_rgba.y + bg_rgba.z);
		bglvl = std::min (bglvl/2, 255);
	//}

	// Clear the viewport
    glClearColor(bgcol.x, bgcol.y, bgcol.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    daySkyWeight = HazeManager::RenderDaySky(cam);

	//if (FAILED (dev->BeginScene ())) return;

	Renderer::SetLight(light);
	int nlight = 1;
	locallight = *static_cast<const bool*>(g_client->GetConfigParam(CFGPRM_LOCALLIGHT));

	if (locallight) {
		int j, k;
		for (pv = vobjFirst; pv; pv = pv->next) {
			if (!pv->vobj->IsActive()) continue;
			OBJHANDLE hObj = pv->vobj->Object();
			if (oapiGetObjectType (hObj) == OBJTP_VESSEL) {
				VESSEL *vessel = oapiGetVesselInterface (hObj);
				int nemitter = vessel->LightEmitterCount();
				for (j = 0; j < nemitter; j++) {
					const LightEmitter *em = vessel->GetLightEmitter(j);
					if (!em->IsActive() || !em->GetIntensity()) continue;
					if (oapiCameraInternal()) {
						if (em->GetVisibility() == LightEmitter::VIS_EXTERNAL)
							continue;
					}
					else {
						if (em->GetVisibility() == LightEmitter::VIS_COCKPIT)
							continue;
					}
					const VECTOR3 *pos = em->GetPositionRef();
					glm::fvec3 q, p = {(float)pos->x, (float)pos->y, (float)pos->z};
					Vector3Matrix4Multiply(&q, &p, pv->vobj->MWorld());
					double dst2 = q.x*q.x + q.y*q.y + q.z*q.z;
					for (k = nlight-1; k >= 1; k--) {
						if (lightlist[k].camdist2 < dst2) {
							break;
						} else if (k < maxlight-1) {
							lightlist[k+1] = lightlist[k]; // shift entries to make space
						} else
							nlight--;
					}
					if (k == maxlight-1) continue;
					lightlist[k+1].plight = em;
					lightlist[k+1].vobj = pv->vobj;
					lightlist[k+1].camdist2 = dst2;
					nlight++;
				}
			}
		}
		for (i = 1; i < nlight; i++)
			if (lightlist[i].plight->GetVisibility() & LightEmitter::VIS_EXTERNAL)
				AddLocalLight (lightlist[i].plight, lightlist[i].vobj, i);
	}

	// render stars on celestial sphere (without z-buffer)
	Renderer::PushBool(Renderer::DEPTH_TEST, false);
	Renderer::PushDepthMask(false);
	Renderer::EnableLighting(false);

	csphere->RenderStars (cam, bgcol);
	//cspheremgr->Render (dev, 8, bglvl);

	// turn on lighting
	Renderer::EnableLighting(true);

	// render solar system celestial objects (planets and moons)
	// we render without z-buffer, so need to distance-sort the objects
	int np;
	const int MAXPLANET = 512; // hard limit; should be fixed
	static PList plist[MAXPLANET];
	for (pv = vobjFirst, np = 0; pv && np < MAXPLANET; pv = pv->next) {
		if (!pv->vobj->IsActive()) continue;
		OBJHANDLE hObj = pv->vobj->Object();
		int objtp = oapiGetObjectType (hObj);
		if (objtp == OBJTP_PLANET || objtp == OBJTP_STAR) {
			plist[np].vo = pv->vobj;
			plist[np].dist = pv->vobj->CamDist();
			np++;
		}
	}
	int distcomp (const void *arg1, const void *arg2);
	qsort ((void*)plist, np, sizeof(PList), distcomp);
	int plnmode = *(int*)g_client->GetConfigParam (CFGPRM_PLANETARIUMFLAG);
	int markermode = *(int*)g_client->GetConfigParam (CFGPRM_SURFMARKERFLAG);
	for (i = 0; i < np; i++) {
		plist[i].vo->Render ();
	}

	// render new-style surface markers
	if ((plnmode & PLN_ENABLE) && (markermode & MKR_LMARK)) {
		oapi::Sketchpad *skp = 0;
		int fontidx = -1;
		for (i = 0; i < np; i++) {
			OBJHANDLE hObj = plist[i].vo->Object();
			if (oapiGetObjectType(hObj) != OBJTP_PLANET) continue;
			if (!surfLabelsActive)
				static_cast<vPlanet*>(plist[i].vo)->ActivateLabels(true);
			int label_format = *(int*)oapiGetObjectParam(hObj, OBJPRM_PLANET_LABELENGINE);
			if (label_format == 2) {
				if (!skp) {
					skp = g_client->GetSketchpad(0);
					skp->SetPen(label_pen);
				}
				((vPlanet*)plist[i].vo)->RenderLabels(skp, label_font, &fontidx);
			}
		}
		surfLabelsActive = true;
		if (skp)
			g_client->clbkReleaseSketchpad(skp);
	} else {
		if (surfLabelsActive) {
			for (i = 0; i < np; i++) {
				OBJHANDLE hObj = plist[i].vo->Object();
				if (oapiGetObjectType(hObj) == OBJTP_PLANET)
					static_cast<vPlanet*>(plist[i].vo)->ActivateLabels(false);
			}
			surfLabelsActive = false;
		}
	}


	// turn z-buffer back on
	Renderer::PopDepthMask();
	Renderer::PopBool();

	// render the vessel objects
	//cam->SetFustrumLimits (1, 1e5);
	OBJHANDLE hFocus = oapiGetFocusObject();
	vVessel *vFocus = NULL;
	for (pv = vobjFirst; pv; pv = pv->next) {
		if (!pv->vobj->IsActive()) continue;
		OBJHANDLE hObj = pv->vobj->Object();
		if (oapiGetObjectType (hObj) == OBJTP_VESSEL) {
			Evidence::Object(hObj);
            pv->vobj->Render ();
            Evidence::Object(nullptr);
			if (hObj == hFocus) vFocus = (vVessel*)pv->vobj; // remember focus visual

			if ((markermode & (MKR_ENABLE|MKR_VMARK)) == (MKR_ENABLE|MKR_VMARK)) {
				VECTOR3 gpos;
				char name[256];
				oapiGetGlobalPos (hObj, &gpos);
				oapiGetObjectName (hObj, name, 256);
				RenderObjectMarker (0, gpos, name, 0, 0, viewH/80);
			}
		}
	}

	// render static engine exhaust
	Renderer::PushBool(Renderer::BLEND, true);

	for (pv = vobjFirst; pv; pv = pv->next) {
		if (!pv->vobj->IsActive()) continue;
		pv->vobj->RenderBeacons ();
		if (oapiGetObjectType (pv->vobj->Object()) == OBJTP_VESSEL) {
			((vVessel*)(pv->vobj))->RenderExhaust ();
		}
	}

	// render exhaust particle system

		if (locallight) {
			for (i = 1; i < nlight; i++) {
				const auto vis = lightlist[i].plight->GetVisibility();
				Renderer::LightEnable (i, (vis & LightEmitter::VIS_EXTERNAL) != 0);
			}
		}



	for (n = 0; n < nstream; n++)
		pstream[n]->Render (cam);


	if (locallight)
		for (i = 1; i < nlight; i++)
			Renderer::LightEnable (i, false);

	glBindTexture(GL_TEXTURE_2D, 0);

	Renderer::PopBool();

	// render the internal parts of the focus object in a separate render pass
	if (oapiCameraInternal() && vFocus) {
		// switch cockpit lights on, external-only lights off

		if (locallight) {
			for (i = 1; i < nlight; i++) {
				const auto vis = lightlist[i].plight->GetVisibility();
				if (vis & LightEmitter::VIS_COCKPIT)
					AddLocalLight (lightlist[i].plight, lightlist[i].vobj, i);
				else
					Renderer::LightEnable (i, false);
			}
		}
		// should also check for internal meshes
		glClear(GL_DEPTH_BUFFER_BIT); // clear z-buffer
		vFocus->Render (true);
	}

	if (locallight)
		for (i = 1; i < nlight; i++)
			Renderer::LightEnable (i, false);

	RenderPlanetarium();

	// render 2D panel and HUD
	if(cockpitOverlay) g_client->Render2DOverlay();

	//dev->EndScene();
}

void Scene::RenderPlanetarium ()
{
	if (!csphere || viewW <= 0 || viewH <= 0) return;
	const int plnmode = *(int*)g_client->GetConfigParam (CFGPRM_PLANETARIUMFLAG);
	const int markermode = *(int*)g_client->GetConfigParam (CFGPRM_SURFMARKERFLAG);
	if (!(plnmode & PLN_ENABLE) && !(markermode & MKR_ENABLE)) return;

	MATRIX3 camRot;
	VECTOR3 camPos;
	oapiCameraRotationMatrix (&camRot);
	oapiCameraGlobalPos (&camPos);
	const double tanAp = std::tan (oapiCameraAperture());
	if (!(tanAp > 0.0)) return;
	const double f = 0.5 * viewH / tanAp;
	const double cx = 0.5 * viewW, cy = 0.5 * viewH;
	constexpr double kPi = 3.14159265358979323846;
	constexpr double kDeg2Rad = kPi / 180.0;

	oapi::Sketchpad *skp = nullptr;
	const auto ensureSkp = [&]() {
		if (!skp) {
			skp = g_client->GetSketchpad(0);
			skp->SetBackgroundMode (oapi::Sketchpad::BK_TRANSPARENT);
			skp->SetTextAlign (oapi::Sketchpad::CENTER, oapi::Sketchpad::BOTTOM);
		}
	};
	const auto drawDirSegment = [&](const VECTOR3 &a, const VECTOR3 &b) {
		VECTOR3 ca = tmul (camRot, a);
		VECTOR3 cb = tmul (camRot, b);
		constexpr double zMin = 0.01;
		if (ca.z <= zMin && cb.z <= zMin) return;
		if (ca.z <= zMin) ca += (cb - ca) * ((zMin - ca.z) / (cb.z - ca.z));
		else if (cb.z <= zMin) cb += (ca - cb) * ((zMin - cb.z) / (ca.z - cb.z));
		double ax = cx + ca.x * f / ca.z, ay = cy - ca.y * f / ca.z;
		double bx = cx + cb.x * f / cb.z, by = cy - cb.y * f / cb.z;
		if (!ClipViewportLine (ax, ay, bx, by, double(viewW - 1), double(viewH - 1))) return;
		skp->Line (int(std::lround(ax)), int(std::lround(ay)), int(std::lround(bx)), int(std::lround(by)));
	};
	const auto drawSegmentPairs = [&](const std::vector<VECTOR3> &pts, oapi::Pen *pen) {
		if (pts.size() < 2) return;
		ensureSkp();
		skp->SetPen (pen);
		for (std::size_t i = 0; i + 1 < pts.size(); i += 2) drawDirSegment (pts[i], pts[i + 1]);
		skp->SetPen (nullptr);
	};
	const auto drawGrid = [&](const MATRIX3 *rot, bool gridLines, bool equator, oapi::Pen *gridPen, oapi::Pen *eqPen) {
		const auto toEcl = [rot](double latRad, double lngRad) {
			const double cl = std::cos (latRad);
			const VECTOR3 v = _V(cl * std::cos (lngRad), std::sin (latRad), cl * std::sin (lngRad));
			return rot ? tmul (*rot, v) : v;
		};
		ensureSkp();
		if (gridLines) {
			skp->SetPen (gridPen);
			constexpr int kSeg = 48;
			for (int latDeg = -75; latDeg <= 75; latDeg += 15) {
				if (equator && latDeg == 0) continue;
				const double lat = latDeg * kDeg2Rad;
				VECTOR3 prev = toEcl (lat, 0.0);
				for (int s = 1; s <= kSeg; ++s) {
					const VECTOR3 cur = toEcl (lat, (2.0 * kPi * s) / kSeg);
					drawDirSegment (prev, cur);
					prev = cur;
				}
			}
			for (int m = 0; m < 24; ++m) {
				const double lng = (m * 15.0) * kDeg2Rad;
				VECTOR3 prev = toEcl (-0.5 * kPi, lng);
				for (int s = 1; s <= kSeg; ++s) {
					const VECTOR3 cur = toEcl ((-0.5 + double(s) / kSeg) * kPi, lng);
					drawDirSegment (prev, cur);
					prev = cur;
				}
			}
			skp->SetPen (nullptr);
		}
		if (equator) {
			skp->SetPen (eqPen);
			constexpr int kEqSeg = 64;
			VECTOR3 prev = toEcl (0.0, 0.0);
			for (int s = 1; s <= kEqSeg; ++s) {
				const VECTOR3 cur = toEcl (0.0, (2.0 * kPi * s) / kEqSeg);
				drawDirSegment (prev, cur);
				prev = cur;
			}
			skp->SetPen (nullptr);
		}
	};

	if (plnmode & PLN_ENABLE) {
		if (plnmode & PLN_EGRID) drawGrid (nullptr, true, true, hPlnPen[0], hPlnPen[1]);
		if (plnmode & (PLN_CGRID | PLN_EQU)) {
			const MATRIX3 celRot = csphere->CelestialRotation();
			drawGrid (&celRot, (plnmode & PLN_CGRID) != 0, (plnmode & PLN_EQU) != 0, hPlnPen[2], hPlnPen[3]);
		}
		if (plnmode & PLN_CONST) drawSegmentPairs (csphere->ConstellationLines(), hPlnPen[4]);
		if (plnmode & PLN_CNSTBND) drawSegmentPairs (csphere->ConstellationBoundaries(), hPlnPen[5]);
		if (plnmode & PLN_CNSTLABEL) csphere->RenderConstellationLabels (&skp, (plnmode & PLN_CNSTLONG) != 0);
		if (plnmode & PLN_CCMARK) csphere->RenderCelestialMarkers (&skp);
	}

	if (markermode & MKR_ENABLE) {
		const int baseScale = std::max (4, viewH / 80);
		const oapi::UInt32 nObj = oapiGetObjectCount();
		for (oapi::UInt32 i = 0; i < nObj; ++i) {
			OBJHANDLE hObj = oapiGetObjectByIndex (i);
			const int objtp = oapiGetObjectType (hObj);
			if ((markermode & MKR_CMARK) && (objtp == OBJTP_PLANET || objtp == OBJTP_STAR)) {
				VECTOR3 pp;
				oapiGetGlobalPos (hObj, &pp);
				const VECTOR3 rel = pp - camPos;
				const double dist = length (rel);
				if (dist > 1.0) {
					char name[256] = {};
					oapiGetObjectName (hObj, name, sizeof (name));
					csphere->EnsureMarkerDrawingContext (&skp, csphere->MarkerFont(),
						csphere->MarkerColor (0), csphere->MarkerPen (0));
					csphere->RenderMarker (skp, rel / dist, name, "", 0, baseScale);
				}
			}
			if ((markermode & MKR_SURFMARK) && objtp == OBJTP_PLANET) {
				const RendererHost::LABELLIST *list = nullptr;
				const int nlist = g_client->GetSurfaceMarkers (hObj, &list);
				if (nlist > 0 && list) {
					VECTOR3 ppos;
					MATRIX3 prot;
					oapiGetGlobalPos (hObj, &ppos);
					oapiGetRotationMatrix (hObj, &prot);
					const VECTOR3 relCam = camPos - ppos;
					const double dist = length (relCam);
					const double apprad = (dist > 1.0) ? oapiGetSize (hObj) / (dist * tanAp) : 0.0;
					const VECTOR3 cpos = tmul (prot, relCam);
					for (int n = 0; n < nlist; ++n) {
						if (!list[n].active || apprad * list[n].distfac <= 0.35) continue;
						const oapi::UInt32 cidx = oapi::UInt32 (list[n].colour) < 7u ? oapi::UInt32 (list[n].colour) : 6u;
						const int sz = std::max (3, int(std::lround (viewH / 80.0 * list[n].size)));
						csphere->EnsureMarkerDrawingContext (&skp, csphere->MarkerFont(),
							csphere->MarkerColor (cidx), csphere->MarkerPen (cidx));
						for (const auto &ls : list[n].marker) {
							if (dotp (ls.pos, cpos - ls.pos) < 0.0) continue;
							const VECTOR3 sp = mul (prot, ls.pos) + ppos;
							const VECTOR3 rel = sp - camPos;
							const double d = length (rel);
							if (d > 1e-3)
								csphere->RenderMarker (skp, rel / d, ls.label[0], ls.label[1], list[n].shape, sz);
						}
					}
				}
			}
		}
	}
	if (skp) g_client->clbkReleaseSketchpad (skp);
}

// ==============================================================

void Scene::RenderVesselShadows (OBJHANDLE hPlanet, float depth) const
{
	// performance note: the device parameters should only be set if
	// any vessels actually want to render their shadows

	// set device parameters
	Renderer::PushBool(Renderer::BLEND, true);
	Renderer::PushBool(Renderer::STENCIL_TEST, true);
	glStencilMask(1);
	glStencilFunc(GL_NOTEQUAL, 1, 1);
	glStencilOp(GL_KEEP, GL_REPLACE, GL_REPLACE);
	Renderer::CheckError("RenderVesselShadows");
/*
	dev->SetTextureStageState (0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
	dev->SetRenderState (D3DRENDERSTATE_TEXTUREFACTOR, D3DRGBA(0,0,0,depth));
	dev->SetTextureStageState (0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState (0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
*/
	// render vessel shadows
	VOBJREC *pv;
	for (pv = vobjFirst; pv; pv = pv->next) {
		if (!pv->vobj->IsActive()) continue;
		if (oapiGetObjectType (pv->vobj->Object()) == OBJTP_VESSEL) {
			((vVessel*)(pv->vobj))->RenderGroundShadow (hPlanet, depth);
			Renderer::CheckError("RenderVesselShadows");
		}
	}

	Renderer::PopBool(2);
	Renderer::CheckError("RenderVesselShadows");

	// render particle shadows
	/*
	LPDIRECTDRAWSURFACE7 tex = 0;
	for (oapi::UInt32 j = 0; j < nstream; j++) {
		pstream[j]->RenderGroundShadow (dev, tex);
	}
*/
//	dev->SetTextureStageState (0, D3DTSS_COLOROP, D3DTOP_MODULATE);
//	dev->SetTextureStageState (0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
}

// ==============================================================

oapi::Sketchpad *Scene::GetLabelSkp (int mode)
{
	oapi::Sketchpad *skp = g_client->GetSketchpad(0);
	skp->SetPen(hLabelPen[mode]);
	skp->SetFont(hLabelFont[0]);
	skp->SetTextAlign(oapi::Sketchpad::CENTER, oapi::Sketchpad::BOTTOM);
	skp->SetTextColor (labelCol[mode]);
	skp->SetBackgroundMode (oapi::Sketchpad::BK_TRANSPARENT);
	return skp;
}

// ==============================================================

void Scene::RenderDirectionMarker (oapi::Sketchpad *skp, const VECTOR3 &rdir, const char *label1, const char *label2, int mode, int scale)
{
	bool local_skp = (skp == nullptr);
	int x, y;

	if(cam->Direction2Viewport(rdir, x, y)) {
		if (local_skp) skp = GetLabelSkp (mode);

		switch (mode) {
		case 0: // box
			skp->Rectangle ( x-scale, y-scale, x+scale+1, y+scale+1);
			break;
		case 1: // circle
			skp->Ellipse ( x-scale, y-scale, x+scale+1, y+scale+1);
			break;
		case 2: // diamond
			skp->MoveTo ( x, y-scale);
			skp->LineTo ( x+scale, y); skp->LineTo ( x, y+scale);
			skp->LineTo ( x-scale, y); skp->LineTo ( x, y-scale);
			break;
		case 3: { // delta
			int scl1 = (int)(scale*1.1547);
			skp->MoveTo ( x, y-scale );
			skp->LineTo ( x+scl1, y+scale); skp->LineTo (x-scl1, y+scale); skp->LineTo (x, y-scale);
			} break;
		case 4: { // nabla
			int scl1 = (int)(scale*1.1547);
			skp->MoveTo ( x, y+scale);
			skp->LineTo ( x+scl1, y-scale); skp->LineTo ( x-scl1, y-scale); skp->LineTo ( x, y+scale);
			} break;
		case 5: { // cross
			int scl1 = scale/4;
			skp->MoveTo ( x, y-scale ); skp->LineTo ( x, y-scl1);
			skp->MoveTo ( x, y+scale ); skp->LineTo ( x, y+scl1);
			skp->MoveTo ( x-scale, y ); skp->LineTo ( x-scl1, y);
			skp->MoveTo ( x+scale, y ); skp->LineTo ( x+scl1, y);
			} break;
		case 6: { // X
			int scl1 = scale/4;
			skp->MoveTo ( x-scale, y-scale ); skp->LineTo ( x-scl1, y-scl1);
			skp->MoveTo ( x-scale, y+scale ); skp->LineTo ( x-scl1, y+scl1);
			skp->MoveTo ( x+scale, y-scale ); skp->LineTo ( x+scl1, y-scl1);
			skp->MoveTo ( x+scale, y+scale ); skp->LineTo ( x+scl1, y+scl1);
			} break;
		}
		if (label1) skp->Text (x, y-scale, label1, strlen (label1));
		if (label2) skp->Text (x, y+scale+labelSize[0], label2, strlen (label2));
		if (local_skp) oapiReleaseSketchpad(skp);
	}
}

void Scene::RenderObjectMarker (oapi::Sketchpad *skp, const VECTOR3 &gpos, const char *label1, const char *label2, int mode, int scale)
{
	VECTOR3 dp (gpos - *cam->GetGPos());
	normalise (dp);
	RenderDirectionMarker (skp, dp, label1, label2, mode, scale);
}

void Scene::NewVessel (OBJHANDLE hVessel)
{
	CheckVisual (hVessel);
	pendingVessels.push_back(hVessel);
}

void Scene::DeleteVessel (OBJHANDLE hVessel)
{
	pendingVessels.erase(std::remove(pendingVessels.begin(),pendingVessels.end(),hVessel),pendingVessels.end());
	VOBJREC *pv = FindVisual (hVessel);
	if (pv) DelVisualRec (pv);
}

void Scene::AddParticleStream (OGLParticleStream *_pstream)
{
	OGLParticleStream **tmp = new OGLParticleStream*[nstream+1];
	if (nstream) {
		memcpy (tmp, pstream, nstream*sizeof(OGLParticleStream*));
		delete []pstream;
	}
	pstream = tmp;
	pstream[nstream++] = _pstream;
}

void Scene::DelParticleStream (int idx)
{
	OGLParticleStream **tmp;
	if (nstream > 1) {
		int i, j;
		tmp = new OGLParticleStream*[nstream-1];
		for (i = j = 0; i < nstream; i++)
			if (i != idx) tmp[j++] = pstream[i];
	} else tmp = 0;
	delete pstream[idx];
	delete []pstream;
	pstream = tmp;
	nstream--;
}

void Scene::InitResources ()
{
	static const oapi::UInt32 plnCol[6] = {0x660000u, 0xCC0000u, 0x590059u, 0xB200B2u, 0x334D66u, 0x444422u};
	for (int i = 0; i < 6; i++) {
		hLabelPen[i] = oapiCreatePen (1, 0, labelCol[i]);
		hPlnPen[i] = oapiCreatePen (1, 1, plnCol[i]);
	}
	labelSize[0] = std::max (viewH/60, 14);
//	hLabelFont[0] = oapiCreateFont (labelSize[0], 0, 0, 0, 400, TRUE, 0, 0, 0, 3, 2, 1, 49, "Arial");
	hLabelFont[0] = oapiCreateFont (labelSize[0], true, "Arial");

	const int fsize[4] = {12, 16, 20, 26};
	for (int i = 0; i < 4; i++)
		label_font[i] = oapiCreateFont(fsize[i], true, "Arial", FONT_BOLD);
	label_pen = oapiCreatePen(1, 0, oapiGetColour(255,255,255));
}

void Scene::ExitResources ()
{
	int i;
	for (i = 0; i < 6; i++) {
		oapiReleasePen (hLabelPen[i]);
		if (hPlnPen[i]) oapiReleasePen (hPlnPen[i]);
	}
	for (i = 0; i < 1; i++)
		oapiReleaseFont (hLabelFont[i]);

	for (int i = 0; i < 4; i++)
		oapiReleaseFont(label_font[i]);
	oapiReleasePen(label_pen);
}

int distcomp (const void *arg1, const void *arg2)
{
	double d1 = ((PList*)arg1)->dist;
	double d2 = ((PList*)arg2)->dist;
	return (d1 > d2 ? -1 : d1 < d2 ? 1 : 0);
}

oapi::UInt32 Scene::labelCol[6] = {0x00FFFF, 0xFFFF00, 0x4040FF, 0xFF00FF, 0x40FF40, 0xFF8080};
