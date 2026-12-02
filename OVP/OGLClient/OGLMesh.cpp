// Copyright (c) Martin Schweiger
// Licensed under the MIT License

// ==============================================================
//   ORBITER VISUALISATION PROJECT (OVP)
//   OGL Client module
// ==============================================================

// ==============================================================
// Mesh.cpp
// class OGLMesh (implementation)
//
// This class represents a mesh in terms of DX7 interface elements
// (vertex buffers, index lists, materials, textures) which allow
// it to be rendered to the OpenGL device.
// ==============================================================

#include "glad.h"
#include "OGLMesh.h"
#include "Evidence.h"
#include "OGLClient.h"
#include "Scene.h"
#include "OGLCamera.h"
#include "Renderer.h"
#include <cstring>
#include "MaterialConversion.h"

using namespace oapi;

static OGLMaterial defmat = {
	{1,1,1,1},
	{1,1,1,1},
	{0,0,0,1},
	{0,0,0,1},0
};

bool OGLMesh::bEnableSpecular = false;

OGLMesh::OGLMesh ()
{
	bTemplate = false;
	bModulateMatAlpha = false;
	nGrp = 0;
	Grp = nullptr;
	nTex = 1;
	Tex = new OGLTexture *[nTex]();
	nMtrl = 0;
	Mtrl = nullptr;
}

OGLMesh::OGLMesh (int nt, int nm)
{
	bTemplate = false;
	bModulateMatAlpha = false;
	nGrp = 0;
	Grp = nullptr;
	nTex = nt;
	Tex = nTex ? new OGLTexture *[nTex]() : nullptr;
	nMtrl = nm;
	Mtrl = nMtrl ? new OGLMaterial[nMtrl]() : nullptr;
}

OGLMesh::OGLMesh (GROUPREC *grp, bool deepcopy)
{
	bTemplate = false;
	bModulateMatAlpha = false;
	nGrp = 0;
	Grp = nullptr;
	nTex = 1;
	Tex = new OGLTexture *[nTex]();
	nMtrl = 0;
	Mtrl = nullptr;
	grp->MtrlIdx = SPEC_DEFAULT;
	grp->TexIdx = SPEC_DEFAULT;
	for (int n = 0; n < MAXTEX; n++) {
		grp->TexIdxEx[n] = SPEC_DEFAULT;
		grp->TexMixEx[n] = 0.0;
	}
	AddGroup (grp, deepcopy);
}

OGLMesh::OGLMesh (MESHHANDLE hMesh, bool asTemplate)
{
	int i;
	bTemplate = asTemplate;
	bModulateMatAlpha = false;
	nGrp = oapiMeshGroupCount (hMesh);
	Grp = new GROUPREC*[nGrp];
	for (i = 0; i < nGrp; i++) {
		Grp[i] = new GROUPREC;
		MESHGROUPEX *mg = oapiMeshGroupEx (hMesh, i);
		CopyGroup (Grp[i], mg);
	}
	nTex = oapiMeshTextureCount (hMesh)+1;
	Tex = new OGLTexture *[nTex];
	Tex[0] = 0; // 'no texture'
	for (i = 1; i < nTex; i++) {
		Tex[i] = (OGLTexture *)oapiGetTextureHandle (hMesh, i);
		if (Tex[i]) Tex[i]->AddRef();
	}
	nMtrl = oapiMeshMaterialCount (hMesh);
	Mtrl = nMtrl ? new OGLMaterial[nMtrl] : nullptr;
	for (i = 0; i < nMtrl; i++)
		CopyMaterial (Mtrl+i, oapiMeshMaterial (hMesh, i));
}

OGLMesh::OGLMesh (const OGLMesh &mesh)
{
	// note: 'mesh' must be a template mesh, because we may not be able to
	// access vertex data in video memory
	int i;
	bTemplate = false;
	bModulateMatAlpha = mesh.bModulateMatAlpha;
	nGrp = mesh.nGrp;
	Grp = nGrp ? new GROUPREC*[nGrp] : nullptr;
	for (i = 0; i < nGrp; i++) {
		Grp[i] = new GROUPREC;
		CopyGroup (Grp[i], mesh.Grp[i]);
	}
	nTex = mesh.nTex;
	Tex = nTex ? new OGLTexture *[nTex] : nullptr;
	for (i = 0; i < nTex; i++) {
		Tex[i] = mesh.Tex[i];
		if (Tex[i]) Tex[i]->AddRef();
	}
	nMtrl = mesh.nMtrl;
	if (nMtrl) {
		Mtrl = new OGLMaterial[nMtrl];
		memcpy (Mtrl, mesh.Mtrl, nMtrl*sizeof(OGLMaterial));
	} else {
		Mtrl = nullptr;
	}
}

OGLMesh::~OGLMesh ()
{
	ClearGroups();
	if (nTex) {
		for (int i = 0; i < nTex; i++)
			if (Tex[i]) Tex[i]->Release();
		delete []Tex;
	}
	delete []Mtrl;
}

void OGLMesh::GlobalInit()
{
	meshShader = Renderer::GetShader("Mesh");
}

void OGLMesh::GlobalEnableSpecular (bool enable)
{
	bEnableSpecular = enable;
}

int OGLMesh::AddGroup (GROUPREC *grp, bool deepcopy)
{
	GROUPREC **tmp = new GROUPREC*[nGrp+1];
	if (nGrp) {
		memcpy (tmp, Grp, nGrp*sizeof(GROUPREC*));
	}
	delete []Grp;
	Grp = tmp;
	if (deepcopy) {
		Grp[nGrp] = new GROUPREC;
		CopyGroup (Grp[nGrp], grp);
	} else {
		Grp[nGrp] = grp;
	}

	return nGrp++;
}

int OGLMesh::AddGroup (const MESHGROUPEX *mg)
{
	GROUPREC *tmp = new GROUPREC;
	CopyGroup (tmp, mg);
	return AddGroup (tmp, false);
}

bool OGLMesh::CopyGroup (GROUPREC *tgt, const GROUPREC *src)
{
	tgt->nVtx = src->nVtx;
	tgt->Vtx = new NTTVERTEX[tgt->nVtx];
    memcpy (tgt->Vtx, src->Vtx, src->nVtx*sizeof(NTTVERTEX));
	tgt->nIdx = src->nIdx;
	tgt->Idx = new uint16_t[tgt->nIdx];
	memcpy (tgt->Idx, src->Idx, tgt->nIdx*sizeof(uint16_t));
	tgt->TexIdx = src->TexIdx;
	memcpy (tgt->TexIdxEx, src->TexIdxEx, MAXTEX*sizeof(int));
	memcpy (tgt->TexMixEx, src->TexMixEx, MAXTEX*sizeof(float));
	tgt->MtrlIdx = src->MtrlIdx;
	tgt->UsrFlag = src->UsrFlag;
	tgt->zBias   = src->zBias;
	tgt->IntFlag = src->IntFlag;

    tgt->VBA = std::make_unique<VertexArray>();
    tgt->VBA->Bind();
    tgt->VBO = std::make_unique<VertexBuffer>(tgt->Vtx, tgt->nVtx * sizeof(NTTVERTEX));
    tgt->VBO->Bind();

    glVertexAttribPointer(
    0,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    3,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)0            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer0");
    glEnableVertexAttribArray(0);

    glVertexAttribPointer(
    1,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    3,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)12            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer");
    glEnableVertexAttribArray(1);
    Renderer::CheckError("glEnableVertexAttribArray1");

    glVertexAttribPointer(
    2,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    3,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)24            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer");
    glEnableVertexAttribArray(2);
    Renderer::CheckError("glEnableVertexAttribArray1");

    glVertexAttribPointer(
    3,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    2,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)36            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer");
    glEnableVertexAttribArray(3);
    Renderer::CheckError("glEnableVertexAttribArray2");

    tgt->IBO = std::make_unique<IndexBuffer>(tgt->Idx, tgt->nIdx);
    tgt->IBO->Bind();
    tgt->VBA->UnBind();

	return true;
}

void RecomputeTangents(NTTVERTEX *vtx, uint16_t *idx, int nVtx, int nIdx, bool bTextured) {
	if(bTextured) {
		for (int i = 0 ; i < nVtx ; i++) {
			vtx[i].tx = 0.0;
			vtx[i].ty = 0.0;
			vtx[i].tz = 0.001;
		}

		for (int i = 0 ; i < nIdx ; i += 3) {
			NTTVERTEX& v0 = vtx[idx[i]];
			NTTVERTEX& v1 = vtx[idx[i+1]];
			NTTVERTEX& v2 = vtx[idx[i+2]];

			glm::vec3 Edge1{v1.x - v0.x, v1.y - v0.y, v1.z - v0.z};
			glm::vec3 Edge2{v2.x - v0.x, v2.y - v0.y, v2.z - v0.z};

			float DeltaU1 = v1.tu - v0.tu;
			float DeltaV1 = v1.tv - v0.tv;
			float DeltaU2 = v2.tu - v0.tu;
			float DeltaV2 = v2.tv - v0.tv;

			float q = (DeltaU1 * DeltaV2 - DeltaU2 * DeltaV1);
			if(q == 0.0) q = 1.0;
			float f = 1.0f / q;

			glm::vec3 Tangent;//, Bitangent;

			Tangent.x = f * (DeltaV2 * Edge1.x - DeltaV1 * Edge2.x);
			Tangent.y = f * (DeltaV2 * Edge1.y - DeltaV1 * Edge2.y);
			Tangent.z = f * (DeltaV2 * Edge1.z - DeltaV1 * Edge2.z);

	//		Bitangent.x = f * (-DeltaU2 * Edge1.x + DeltaU1 * Edge2.x);
	//		Bitangent.y = f * (-DeltaU2 * Edge1.y + DeltaU1 * Edge2.y);
	//		Bitangent.z = f * (-DeltaU2 * Edge1.z + DeltaU1 * Edge2.z);

			v0.tx += Tangent.x;
			v0.ty += Tangent.y;
			v0.tz += Tangent.z;
			v1.tx += Tangent.x;
			v1.ty += Tangent.y;
			v1.tz += Tangent.z;
			v2.tx += Tangent.x;
			v2.ty += Tangent.y;
			v2.tz += Tangent.z;
		}

		for (unsigned int i = 0 ; i < nVtx ; i++) {
			glm::vec3 tangent{vtx[i].tx,vtx[i].ty,vtx[i].tz};
			const float len = glm::length(tangent);
			tangent = len > 1e-6f ? tangent / len : glm::vec3(0.0f, 0.0f, 1.0f);
			vtx[i].tx = tangent.x;
			vtx[i].ty = tangent.y;
			vtx[i].tz = tangent.z;
		}
	} else {
		for (unsigned int i = 0 ; i < nVtx ; i++) {
			vtx[i].tx = 0.0;
			vtx[i].ty = 0.0;
			vtx[i].tz = 1.0;
		}
	}
}

bool OGLMesh::CopyGroup (GROUPREC *grp, const MESHGROUPEX *mg)
{
	grp->nVtx = mg->nVtx;
    grp->Vtx = new NTTVERTEX[mg->nVtx];
//    memcpy (grp->Vtx, mg->Vtx, grp->nVtx*sizeof(NTTVERTEX));
	for(int i = 0; i < grp->nVtx; i++) {
		grp->Vtx[i].x = mg->Vtx[i].x;
		grp->Vtx[i].y = mg->Vtx[i].y;
		grp->Vtx[i].z = mg->Vtx[i].z;
		grp->Vtx[i].nx = mg->Vtx[i].nx;
		grp->Vtx[i].ny = mg->Vtx[i].ny;
		grp->Vtx[i].nz = mg->Vtx[i].nz;
		grp->Vtx[i].tu = mg->Vtx[i].tu;
		grp->Vtx[i].tv = mg->Vtx[i].tv;
	}
	// RecomputeTangents
	grp->nIdx = mg->nIdx;
	grp->Idx = new uint16_t[grp->nIdx];
	memcpy (grp->Idx, mg->Idx, grp->nIdx*sizeof(uint16_t));
	grp->TexIdx = mg->TexIdx;
	memcpy (grp->TexIdxEx, mg->TexIdxEx, MAXTEX*sizeof(int));
	memcpy (grp->TexMixEx, mg->TexMixEx, MAXTEX*sizeof(float));
	if (grp->TexIdx != SPEC_DEFAULT && grp->TexIdx != SPEC_INHERIT) grp->TexIdx++;
	for (int n = 0; n < MAXTEX; n++)
		if (grp->TexIdxEx[n] != SPEC_DEFAULT) grp->TexIdxEx[n]++;
	grp->MtrlIdx = mg->MtrlIdx;
	grp->UsrFlag = mg->UsrFlag;
	grp->zBias   = mg->zBias;
	grp->IntFlag = mg->Flags;

	RecomputeTangents(grp->Vtx, grp->Idx, grp->nVtx, grp->nIdx, grp->TexIdx!=0);

    grp->VBA = std::make_unique<VertexArray>();
    grp->VBA->Bind();
    grp->VBO = std::make_unique<VertexBuffer>(grp->Vtx, grp->nVtx * sizeof(NTTVERTEX));
    grp->VBO->Bind();

    glVertexAttribPointer(
    0,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    3,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)0            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer0");
    glEnableVertexAttribArray(0);

    glVertexAttribPointer(
    1,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    3,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)12            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer");
    glEnableVertexAttribArray(1);
    Renderer::CheckError("glEnableVertexAttribArray1");

    glVertexAttribPointer(
    2,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    3,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)24            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer");
    glEnableVertexAttribArray(2);
    Renderer::CheckError("glEnableVertexAttribArray1");

    glVertexAttribPointer(
    3,                  // attribute 0. No particular reason for 0, but must match the layout in the shader.
    2,                  // size
    GL_FLOAT,           // type
    GL_FALSE,           // normalized?
    sizeof(NTTVERTEX),                  // stride
    (void*)36            // array buffer offset
    );
    Renderer::CheckError("glVertexAttribPointer");
    glEnableVertexAttribArray(3);
    Renderer::CheckError("glEnableVertexAttribArray2");

    grp->IBO = std::make_unique<IndexBuffer>(mg->Idx, mg->nIdx);
    grp->IBO->Bind();
    grp->VBA->UnBind();

	return true;
}

bool OGLMesh::CopyMaterial (OGLMaterial *mat7, MATERIAL *mat)
{
    if (!mat7 || !mat) return false;
    *mat7 = ToRendererMaterial(*mat);
    return true;
}


void OGLMesh::DeleteGroup (GROUPREC *grp)
{
	delete []grp->Idx;
	delete[] grp->Vtx;
	delete grp;
}

int OGLMesh::GetGroup (int grp, GROUPREQUESTSPEC *grs)
{
	static NTVERTEX zero = {0,0,0, 0,0,0, 0,0};
	if (grp < 0 || grp >= nGrp) return 1;
	GROUPREC *g = Grp[grp];
	int nv = g->nVtx;
	uint32_t ni = g->nIdx;
	int i, vi;
	int ret = 0;

	if (grs->nVtx && grs->Vtx) { // vertex data requested
        if (grs->VtxPerm) { // random access data request
            for (i = 0; i < grs->nVtx; i++) {
                vi = grs->VtxPerm[i];
                if (vi < nv) {
                    grs->Vtx[i].x = g->Vtx[vi].x;
                    grs->Vtx[i].y = g->Vtx[vi].y;
                    grs->Vtx[i].z = g->Vtx[vi].z;
                    grs->Vtx[i].nx = g->Vtx[vi].nx;
                    grs->Vtx[i].ny = g->Vtx[vi].ny;
                    grs->Vtx[i].nz = g->Vtx[vi].nz;
                    grs->Vtx[i].tu = g->Vtx[vi].tu;
                    grs->Vtx[i].tv = g->Vtx[vi].tv;
                } else {
                    grs->Vtx[i] = zero;
                    ret = 1;
                }
            }
        } else {
            if (grs->nVtx > nv) grs->nVtx = nv;
//			memcpy (grs->Vtx, g->Vtx, grs->nVtx * sizeof(NTTVERTEX));
            for (i = 0; i < grs->nVtx; i++) {
				grs->Vtx[i].x = g->Vtx[i].x;
				grs->Vtx[i].y = g->Vtx[i].y;
				grs->Vtx[i].z = g->Vtx[i].z;
				grs->Vtx[i].nx = g->Vtx[i].nx;
				grs->Vtx[i].ny = g->Vtx[i].ny;
				grs->Vtx[i].nz = g->Vtx[i].nz;
				grs->Vtx[i].tu = g->Vtx[i].tu;
				grs->Vtx[i].tv = g->Vtx[i].tv;
			}
        }
	}

	if (grs->nIdx && grs->Idx) { // index data requested
		if (grs->IdxPerm) { // random access data request
			for (i = 0; i < grs->nIdx; i++) {
				vi = grs->IdxPerm[i];
				if (vi < ni) {
					grs->Idx[i] = g->Idx[vi];
				} else {
					grs->Idx[i] = 0;
					ret = 1;
				}
			}
		} else {
			if (grs->nIdx > ni) grs->nIdx = ni;
			memcpy (grs->Idx, g->Idx, grs->nIdx * sizeof(uint16_t));
		}
	}

	grs->MtrlIdx = g->MtrlIdx;
	grs->TexIdx = g->TexIdx;
	return ret;
}

int OGLMesh::EditGroup (int grp, GROUPEDITSPEC *ges)
{
	if (grp < 0 || grp >= nGrp) return 1;
	GROUPREC *g = Grp[grp];
	int i, vi;

	int flag = ges->flags;
	if (flag & GRPEDIT_SETUSERFLAG)
		g->UsrFlag = ges->UsrFlag;
	else if (flag & GRPEDIT_ADDUSERFLAG)
		g->UsrFlag |= ges->UsrFlag;
	else if (flag & GRPEDIT_DELUSERFLAG)
		g->UsrFlag &= ~ges->UsrFlag;

	if (flag & GRPEDIT_VTXMOD) {
		NTTVERTEX *vtx = g->Vtx;
        for (i = 0; i < ges->nVtx; i++) {
            vi = (ges->vIdx ? ges->vIdx[i] : i);
            if (vi < g->nVtx) {
                if      (flag & GRPEDIT_VTXCRDX)    vtx[vi].x   = ges->Vtx[i].x;
                else if (flag & GRPEDIT_VTXCRDADDX) vtx[vi].x  += ges->Vtx[i].x;
                if      (flag & GRPEDIT_VTXCRDY)    vtx[vi].y   = ges->Vtx[i].y;
                else if (flag & GRPEDIT_VTXCRDADDY) vtx[vi].y  += ges->Vtx[i].y;
                if      (flag & GRPEDIT_VTXCRDZ)    vtx[vi].z   = ges->Vtx[i].z;
                else if (flag & GRPEDIT_VTXCRDADDZ) vtx[vi].z  += ges->Vtx[i].z;
                if      (flag & GRPEDIT_VTXNMLX)    vtx[vi].nx  = ges->Vtx[i].nx;
                else if (flag & GRPEDIT_VTXNMLADDX) vtx[vi].nx += ges->Vtx[i].nx;
                if      (flag & GRPEDIT_VTXNMLY)    vtx[vi].ny  = ges->Vtx[i].ny;
                else if (flag & GRPEDIT_VTXNMLADDY) vtx[vi].ny += ges->Vtx[i].ny;
                if      (flag & GRPEDIT_VTXNMLZ)    vtx[vi].nz  = ges->Vtx[i].nz;
                else if (flag & GRPEDIT_VTXNMLADDZ) vtx[vi].nz += ges->Vtx[i].nz;
                if      (flag & GRPEDIT_VTXTEXU)    vtx[vi].tu  = ges->Vtx[i].tu;
                else if (flag & GRPEDIT_VTXTEXADDU) vtx[vi].tu += ges->Vtx[i].tu;
                if      (flag & GRPEDIT_VTXTEXV)    vtx[vi].tv  = ges->Vtx[i].tv;
                else if (flag & GRPEDIT_VTXTEXADDV) vtx[vi].tv += ges->Vtx[i].tv;
            }
        }

		RecomputeTangents(g->Vtx, g->Idx, g->nVtx, g->nIdx, g->TexIdx!=0);

		g->VBO->Bind();
        g->VBO->Update(g->Vtx, g->nVtx * sizeof(NTTVERTEX));
		g->VBO->UnBind();
	}
	return 0;
}

void OGLMesh::ClearGroups ()
{
	if (nGrp) {
		for (int g = 0; g < nGrp; g++)
			DeleteGroup (Grp[g]);
	}
	delete []Grp;
	Grp = nullptr;
	nGrp = 0;
}

bool OGLMesh::SetTexture (int texidx, SURFHANDLE tex)
{
	if (texidx < 0 || texidx >= nTex) return false;
	if (tex) static_cast<OGLTexture *>(tex)->AddRef();
	if (Tex[texidx]) Tex[texidx]->Release();
	Tex[texidx] = (OGLTexture *)tex;
	return true;
}

void OGLMesh::SetTexMixture (int ntex, float mix)
{
	ntex--;
	for (int g = 0; g < nGrp; g++) {
		if (Grp[g]->TexIdxEx[ntex] != SPEC_DEFAULT)
			Grp[g]->TexMixEx[ntex] = mix;
	}
}

void OGLMesh::RenderGroup (GROUPREC *grp)
{
	if (grp->nVtx && grp->nIdx) {
        grp->VBA->Bind();
        glDrawElements(GL_TRIANGLES, grp->IBO->GetCount(), GL_UNSIGNED_SHORT, 0);
        Evidence::Draw(grp->nVtx,grp->IBO->GetCount());
	    Renderer::CheckError("glDrawElements");
        grp->VBA->UnBind();
	}
}

void OGLMesh::Render (OGLCamera *c, glm::fmat4 &model)
{
	Renderer::PushBool(Renderer::BLEND, true);
	Renderer::PushBool(Renderer::CULL_FACE, true);
	Renderer::PushFrontFace(Renderer::CW);
	Renderer::PushBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
/*
	const VECTOR3 &sd = g_client->GetScene()->GetSunDir();
    glm::vec3 sundir;
	sundir.x = sd.x;
	sundir.y = sd.y;
	sundir.z = sd.z;
*/
    Renderer::Bind(meshShader);
	const uint32_t amb = g_client->mRenderContext.ambient;
	meshShader->SetVec3("u_GlobalAmbient", glm::vec3(
		(amb & 0xff) / 255.0f, ((amb >> 8) & 0xff) / 255.0f, ((amb >> 16) & 0xff) / 255.0f));
	Renderer::PushLights();

	auto vp = c->GetViewProjectionMatrix();
	meshShader->SetMat4("u_ViewProjection", *vp);
	meshShader->SetMat4("u_Model", model);
	meshShader->SetFloat("u_DepthPull", g_client->mRenderContext.depthPull);
//	meshShader->SetVec3("u_SunDir", sundir);

	if (bModulateMatAlpha) {
		meshShader->SetFloat("u_ModulateAlpha", 1.0);
	} else {
		meshShader->SetFloat("u_ModulateAlpha", 0.0);
	}

	int g, j, n, mi = SPEC_INHERIT, pmi = -1, ti = SPEC_INHERIT, pti = -1, uflag, wrap, zb = 0, owrap = 0;
	bool skipped = false;
	bool texstage[MAXTEX] = {false};
//	bool specular = false;
	bool lighting = true;
	bool textured = false;

	OGLMaterial *mat = &defmat;
	for (g = 0; g < nGrp; g++) {

		uflag = Grp[g]->UsrFlag;
		if (uflag & 2) { // user skip
			skipped = true;
			continue;
		}

		// set material
		if ((mi = Grp[g]->MtrlIdx) == SPEC_INHERIT && skipped) // find last valid material
			for (j = g-1; j >= 0; j--)
				if ((mi = Grp[j]->MtrlIdx) != SPEC_INHERIT) break;


		if (mi != SPEC_INHERIT && (!g || mi != pmi)) {
			mat = ((uint32_t)mi != SPEC_DEFAULT && mi >= 0 && mi < nMtrl ? Mtrl+mi : &defmat);

/*
			if (bEnableSpecular) {
				if (mat->specular_power) {
					if (!specular) dev->SetRenderState (D3DRENDERSTATE_SPECULARENABLE, specular = TRUE);
				} else {
					if (specular) dev->SetRenderState (D3DRENDERSTATE_SPECULARENABLE, specular = FALSE);
				}
			}*/
			pmi = mi;
		}

		const bool allowSpecular = *static_cast<const bool*>(g_client->GetConfigParam(CFGPRM_OBJECTSPECULAR));
		meshShader->SetVec4("u_Material.ambient", mat->ambient);
		meshShader->SetVec4("u_Material.diffuse", mat->diffuse);
		meshShader->SetVec4("u_Material.specular", mat->specular);
		meshShader->SetVec4("u_Material.emissive", mat->emissive);
		meshShader->SetFloat("u_Material.specular_power", allowSpecular ? mat->specular_power : 0.0f);

		// set primary texture
		if ((ti = Grp[g]->TexIdx) == SPEC_INHERIT && skipped) // find last valid texture
			for (j = g-1; j >= 0; j--)
				if ((ti = Grp[j]->TexIdx) != SPEC_INHERIT) break;
		if ((uint32_t)ti != SPEC_INHERIT && (!g || (ti != pti))) {
			OGLTexture * tx = nullptr;
			if ((uint32_t)ti != SPEC_DEFAULT) {
				if (ti >= TEXIDX_MFD0)
					tx = (OGLTexture *)g_client->GetMFDSurface(ti-TEXIDX_MFD0);
				else if (ti >= 0 && ti < nTex)
					tx = Tex[ti];
			}
            if(tx == nullptr) {
                glBindTexture(GL_TEXTURE_2D,  0);
                meshShader->SetFloat("u_Textured", 0.0);
                textured = false;
            } else {

				if(tx->m_NormTexId) {
					// Bind our normal texture in Texture Unit 1
					glActiveTexture(GL_TEXTURE1);
					glBindTexture(GL_TEXTURE_2D, tx->m_NormTexId);
					meshShader->SetInt("normalMap", 1);
	                meshShader->SetFloat("u_NormalMap", 1.0);
				} else {
	                meshShader->SetFloat("u_NormalMap", 0.0);
				}


				glActiveTexture(GL_TEXTURE0);
				glBindTexture(GL_TEXTURE_2D, tx->m_TexId);
				meshShader->SetInt("colorTexture", 0);
				// Set our "DiffuseTextureSampler" sampler to user Texture Unit 0
				//glUniform1i(DiffuseTextureID, 0);

				Renderer::CheckError("glBindTexture");
                meshShader->SetFloat("u_Textured", 1.0);
                textured = true;
            }
			pti = ti;
		}
		meshShader->SetFloat("u_MatAlpha", textured ? 1.0f : mat->diffuse.a);

		// set additional textures
        /*
		for (n = 0; n < MAXTEX; n++) {
			if (Grp[g]->TexMixEx[n] && (ti = Grp[g]->TexIdxEx[n]) != SPEC_DEFAULT) {
				dev->SetTexture (n+1, Tex[ti]);
				dev->SetTextureStageState (n+1, D3DTSS_COLOROP, D3DTOP_ADD);
				dev->SetTextureStageState (n+1, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
				texstage[n] = true;
			} else if (texstage[n]) {
				dev->SetTextureStageState (n+1, D3DTSS_COLOROP, D3DTOP_DISABLE);
				texstage[n] = false;
			}
		}

		if (zb != Grp[g]->zBias)
			dev->SetRenderState (D3DRENDERSTATE_ZBIAS, zb = Grp[g]->zBias);

		wrap = 0;
		if (Grp[g]->IntFlag & 0x03) { // wrap flag
			if (Grp[g]->IntFlag & 0x01) wrap |= D3DWRAP_U;
			if (Grp[g]->IntFlag & 0x02) wrap |= D3DWRAP_V;
		}
		if (wrap != owrap)
			dev->SetRenderState (D3DRENDERSTATE_WRAP0, owrap = wrap);
*/

		if (!(uflag & 0x4) != lighting) {
			Renderer::EnableLighting (lighting = !lighting);
			Renderer::PushLights();
		}
/*
		if(Grp[g]->zBias) {
			glEnable( GL_POLYGON_OFFSET_FILL );
			printf("%f\n", Grp[g]->zBias);
			glPolygonOffset( Grp[g]->zBias, Grp[g]->zBias );
		}
*/
		if (uflag & 0x8) { // brighten
			Renderer::PushBlendFunc(GL_SRC_ALPHA, GL_ONE);
		}

		if (uflag &0x10) { // skip texture color information
		//printf("skip\n");
		//	mShader.SetFloat("u_Textured", 0.0);
//			dev->SetTextureStageState (0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
		}


		RenderGroup (Grp[g]);
		/*
		if(Grp[g]->zBias) {
			glDisable( GL_POLYGON_OFFSET_FILL );
		}*/

		if (uflag & 0x8) { // reset brighten
			Renderer::PopBlendFunc();
		}

		if (uflag & 0x10) {
//			dev->SetTextureStageState (0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		}

		skipped = false;
	}
/*
	if (owrap)     dev->SetRenderState (D3DRENDERSTATE_WRAP0, 0);
	if (zb)        dev->SetRenderState (D3DRENDERSTATE_ZBIAS, 0);
	if (specular)  dev->SetRenderState (D3DRENDERSTATE_SPECULARENABLE, FALSE);
*/
	if (!lighting) {
		Renderer::EnableLighting(true);
		Renderer::PushLights();
	}
/*
	for (n = 0; n < MAXTEX; n++) {
		if (texstage[n])
			dev->SetTextureStageState (n+1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	}
	if (bModulateMatAlpha)
		dev->SetTextureStageState (0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        */
    Renderer::PopBlendFunc();
	Renderer::PopFrontFace();
	Renderer::PopBool(2);

	Renderer::Unbind(meshShader);
}

void OGLMesh::TransformGroup (int n, const glm::fmat4 *mm)
{
	GROUPREC *grp = Grp[n];
	int i, nv = grp->nVtx;
	float x, y, z, w;
    const glm::fmat4 &m=*mm;

	for (i = 0; i < nv; i++) {
		NTTVERTEX &v = grp->Vtx[i];
		x = v.x*m[0][0] + v.y*m[1][0] + v.z* m[2][0] + m[3][0];
		y = v.x*m[0][1] + v.y*m[1][1] + v.z* m[2][1] + m[3][1];
		z = v.x*m[0][2] + v.y*m[1][2] + v.z* m[2][2] + m[3][2];
		w = v.x*m[0][3] + v.y*m[1][3] + v.z* m[2][3] + m[3][3];
    	v.x = x/w;
		v.y = y/w;
		v.z = z/w;

		x = v.nx*m[0][0] + v.ny*m[1][0] + v.nz* m[2][0];
		y = v.nx*m[0][1] + v.ny*m[1][1] + v.nz* m[2][1];
		z = v.nx*m[0][2] + v.ny*m[1][2] + v.nz* m[2][2];
		float len = (float)sqrt (x*x + y*y + z*z);
		if(len != 0.0)
			w = 1.0f/len;
		else
			w = 1.0;

		v.nx = x*w;
		v.ny = y*w;
		v.nz = z*w;
	}

	RecomputeTangents(grp->Vtx, grp->Idx, grp->nVtx, grp->nIdx, grp->TexIdx!=0);


	grp->VBO->Bind();
    grp->VBO->Update(grp->Vtx, nv * sizeof(NTTVERTEX));
	grp->VBO->UnBind();
	//if (GrpSetup) SetupGroup (grp);
}
