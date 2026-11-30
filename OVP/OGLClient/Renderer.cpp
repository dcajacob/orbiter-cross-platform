#include "glad.h"
#include "Renderer.h"
#include "Texture.h"
#include "Shader.h"
#include <vector>
#include <cassert>
#include <cstring>
#include <stdio.h>
#include <unordered_map>
#include <memory>
#include <stdexcept>
#include <glm/gtc/type_ptr.hpp>
#include "Light.h"

namespace Renderer
{
#ifdef DEBUG
void CheckError(const char *s) {
    GLenum err;
    while((err = glGetError()) != GL_NO_ERROR)
    {
    // Process/log the error.
        printf("GLError: %s - 0x%04X\n", s, err);
        assert(0);
        exit(-1);
    }
}
#endif

OGLLight g_lights[MAX_LIGHTS];

struct FBParamSave {
    OGLTexture *target;
    GLint fb;
    GLint viewport[4];
};

struct BoolParamSave {
    BoolParam param;
    GLenum glparam;
    GLboolean value;
};

std::vector<BoolParamSave> lastBoolParams;
std::vector<FBParamSave> lastFBParams;
bool boolParams[LAST_BOOL_PARAM];
GLint current_fb;
GLint current_viewport[4];
static std::unordered_map<std::string, std::unique_ptr<Shader>> g_shaderCache;

bool current_depthmask;
std::vector<bool> lastDepthmasks;
GLint current_shader;

static Shader *current_shader_obj = nullptr;

void Bind(Shader *shader) {
    if(current_shader != shader->ShaderID) {
        current_shader = shader->ShaderID;
        current_shader_obj = shader;
        glUseProgram(current_shader);
    } else {
        current_shader_obj = shader;
    }
}

void Unbind(Shader *shader) {
    //glUseProgram(0);
    //current_shader = 0;
}

void PushDepthMask(bool value) {
    lastDepthmasks.push_back(current_depthmask);
    if(current_depthmask != value) {
        current_depthmask = value;
        glDepthMask(value ? GL_TRUE : GL_FALSE);
    }
}
void PopDepthMask() {
    bool v = lastDepthmasks.back();
    lastDepthmasks.pop_back();
    if(current_depthmask != v) {
        current_depthmask = v;
        glDepthMask(current_depthmask ? GL_TRUE : GL_FALSE);
    }
}

FrontFace current_frontface;
std::vector<FrontFace> lastFrontFaces;
void PushFrontFace(FrontFace ff) {
    lastFrontFaces.push_back(current_frontface);
    if(ff != current_frontface) {
        current_frontface = ff;
        glFrontFace(ff);
    }
}
void PopFrontFace() {
    FrontFace v = lastFrontFaces.back();
    lastFrontFaces.pop_back();
    if(v != current_frontface) {
        current_frontface = v;
        glFrontFace(current_frontface);
    }
}

struct BlendParamSave {
    GLenum a;
    GLenum b;
};
BlendParamSave current_blendfunc;
std::vector<BlendParamSave> lastblendfunc;

void PushBlendFunc(GLenum a, GLenum b) {
    BlendParamSave save{a, b};
    lastblendfunc.push_back(current_blendfunc);
    if(memcmp(&current_blendfunc, &save, sizeof(save))) {
        current_blendfunc = save;
        glBlendFunc(a, b);
    }
}
void PopBlendFunc() {
    BlendParamSave v = lastblendfunc.back();
    lastblendfunc.pop_back();
    if(memcmp(&current_blendfunc, &v, sizeof(v))) {
        current_blendfunc = v;
        glBlendFunc(current_blendfunc.a, current_blendfunc.b);
    }
}

void GlobalInit(int w, int h) {
    // Cached state and saved stacks belong to one GL context. Reapply the
    // defaults even when the preceding context happened to use the same values.
    lastBoolParams.clear();lastFBParams.clear();lastDepthmasks.clear();
    lastFrontFaces.clear();lastblendfunc.clear();
    boolParams[DEPTH_TEST]=true;boolParams[STENCIL_TEST]=false;
    boolParams[BLEND]=true;boolParams[CULL_FACE]=true;
    current_depthmask=true;current_frontface=CW;
    current_blendfunc={GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA};

    current_fb = 0;
    current_viewport[0] = 0;
    current_viewport[1] = 0;
    current_viewport[2] = w;
    current_viewport[3] = h;
    current_shader = 0;
    current_shader_obj = nullptr;
    Sync();
    glViewport(0,0,w,h);
}

void GlobalExit() {
    current_shader = 0;
    current_shader_obj = nullptr;
    g_shaderCache.clear();
}

Shader *GetShader(std::string name) {
    auto f = g_shaderCache.find(name);
    if(f != g_shaderCache.end()) return f->second.get();

    return (g_shaderCache[name] = std::make_unique<Shader>(name + ".vs", name + ".fs")).get();
}

static GLenum bpToGL(enum BoolParam param) {
    switch(param) {
        case DEPTH_TEST:   return GL_DEPTH_TEST;
        case BLEND:        return GL_BLEND;
        case CULL_FACE:    return GL_CULL_FACE;
        case STENCIL_TEST: return GL_STENCIL_TEST;
        default:
            assert(0);
            break;
    }
}

void Sync() {
    for(int i=0; i<LAST_BOOL_PARAM;i++) {
        GLenum e = bpToGL((BoolParam)i);
        if(boolParams[i]) {
            glEnable(e);
        } else {
            glDisable(e);
        }
    }
    glDepthMask(current_depthmask ? GL_TRUE : GL_FALSE);
    glFrontFace(current_frontface);
    glBlendFunc(current_blendfunc.a, current_blendfunc.b);
    glUseProgram(current_shader);
}

void PushBool(enum BoolParam param, bool value) {
    BoolParamSave save{param, bpToGL(param), boolParams[param]};
    lastBoolParams.push_back(save);
    if(boolParams[param] != value) {
        boolParams[param] = value;
        if(value)
            glEnable(save.glparam);
        else
            glDisable(save.glparam);
    }
}
void PopBool(int num) {
    for(int i = 0; i < num; i++) {
        BoolParamSave save = lastBoolParams.back();
        lastBoolParams.pop_back();
        if(boolParams[save.param] != save.value) {
            boolParams[save.param] = save.value;
            if(save.value) {
                glEnable(save.glparam);
            } else {
                glDisable(save.glparam);
            }
            CheckError("PopBool");
        }
    }
}
void SetViewPort(int w, int h)
{
    assert(lastFBParams.size() == 0);
    current_viewport[2] = w;
    current_viewport[3] = h;
    glViewport(current_viewport[0],current_viewport[1],w,h);
}

void PopRenderTarget(bool written) {
    FBParamSave save = lastFBParams.back();
    lastFBParams.pop_back();
    //printf("PopRenderTarget -> %d - %d %d %d %d\n", save.fb, save.viewport[0],save.viewport[1],save.viewport[2],save.viewport[3]);
    glBindFramebuffer(GL_FRAMEBUFFER, save.fb);
    if (written && save.target->m_RenderMipmaps) {
        GLint previous;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        glBindTexture(GL_TEXTURE_2D, save.target->m_TexId);
        glGenerateMipmap(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, previous);
    }
    glViewport(save.viewport[0],save.viewport[1],save.viewport[2],save.viewport[3]);
    current_fb = save.fb;
    memcpy(current_viewport, save.viewport, sizeof(current_viewport));
}

void PushRenderTarget(OGLTexture *tex) {
//    printf("PushRenderTarget %d - %d %d %d %d sz=%d\n", current_fb, current_viewport[0],current_viewport[1],current_viewport[2],current_viewport[3],lastFBParams.size());
    assert(tex);

    FBParamSave save;
    save.target = tex;
    save.fb = current_fb;
    memcpy(save.viewport, current_viewport, sizeof(current_viewport));
    lastFBParams.push_back(save);

    if(!tex->m_FBO) {
        tex->MakeRenderable();
        glGenFramebuffers(1, &tex->m_FBO);
        CheckError("glGenFramebuffers(1, &m_FBO)");
        glBindFramebuffer(GL_FRAMEBUFFER, tex->m_FBO);
        CheckError("glBindFramebuffer(GL_FRAMEBUFFER, m_FBO)");
        glBindTexture(GL_TEXTURE_2D, tex->m_TexId);
        CheckError("glBindTexture(GL_TEXTURE_2D, m_TexId)");

        // Poor filtering. Needed !
//        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
//      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
//glGenerateMipmap(GL_TEXTURE_2D);
        // Set "renderedTexture" as our colour attachement #0
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex->m_TexId, 0);
        CheckError("SetAsTarget");
        glBindTexture(GL_TEXTURE_2D, 0);
        CheckError("SetAsTarget");
        // Set the list of draw buffers.
        GLenum DrawBuffers[1] = {GL_COLOR_ATTACHMENT0};
        glDrawBuffers(1, DrawBuffers); // "1" is the size of DrawBuffers
        CheckError("SetAsTarget");

        glGenRenderbuffers(1,&tex->m_RBO);
        glBindRenderbuffer(GL_RENDERBUFFER,tex->m_RBO);
        glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,tex->m_Width,tex->m_Height);
        glBindRenderbuffer(GL_RENDERBUFFER,0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,tex->m_RBO);

        const auto status=glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if(status!=GL_FRAMEBUFFER_COMPLETE){
            fprintf(stderr,"OpenGL drawing target incomplete: %s %dx%d status=0x%x\n",tex->m_file.c_str(),tex->m_Width,tex->m_Height,status);
            glBindFramebuffer(GL_FRAMEBUFFER,save.fb);glDeleteFramebuffers(1,&tex->m_FBO);glDeleteRenderbuffers(1,&tex->m_RBO);
            tex->m_FBO=tex->m_RBO=0;lastFBParams.pop_back();throw std::runtime_error("OpenGL drawing target is unavailable");
        }

    } else {
        CheckError("SetAsTarget");
        glBindFramebuffer(GL_FRAMEBUFFER, tex->m_FBO);
        /*
        CheckError("SetAsTarget");
        glBindTexture(GL_TEXTURE_2D, tex->m_TexId);
        CheckError("glBindTexture(GL_TEXTURE_2D, m_TexId)");
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		CheckError("OGLPad glTexParameteri");
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		CheckError("OGLPad glTexParameteri2");*/
    }
    current_fb = tex->m_FBO;
    current_viewport[0] = 0;
    current_viewport[1] = 0;
    current_viewport[2] = tex->m_Width;
    current_viewport[3] = tex->m_Height;
    glViewport(0,0,tex->m_Width,tex->m_Height);
}

static bool g_lighting = false;
// Lights
void SetLight(const OGLLight *light) {
    g_lights[light->idx] = *light;
}
void GetLight(int idx, OGLLight *light) {
    *light = g_lights[idx];
}

void LightEnable(int idx, bool en) {
    g_lights[idx].light.enabled = en;
}

void EnableLighting(bool en) {
    g_lighting = en;
}

namespace {
struct LightUniformNames {
    std::string lighting = "u_lighting";
    std::string enabled[MAX_LIGHTS];
    std::string dltType[MAX_LIGHTS];
    std::string dcvDiffuse[MAX_LIGHTS];
    std::string dcvSpecular[MAX_LIGHTS];
    std::string dcvAmbient[MAX_LIGHTS];
    std::string dvPosition[MAX_LIGHTS];
    std::string dvDirection[MAX_LIGHTS];
    std::string dvAttenuation0[MAX_LIGHTS];
    std::string dvAttenuation1[MAX_LIGHTS];
    std::string dvAttenuation2[MAX_LIGHTS];
    std::string dvRange[MAX_LIGHTS];
    std::string dvFalloff[MAX_LIGHTS];
    std::string dvTheta[MAX_LIGHTS];
    std::string dvPhi[MAX_LIGHTS];

    LightUniformNames() {
        for (int i = 0; i < MAX_LIGHTS; ++i) {
            const std::string p = "lights[" + std::to_string(i) + "].";
            enabled[i]        = p + "enabled";
            dltType[i]        = p + "dltType";
            dcvDiffuse[i]     = p + "dcvDiffuse";
            dcvSpecular[i]    = p + "dcvSpecular";
            dcvAmbient[i]     = p + "dcvAmbient";
            dvPosition[i]     = p + "dvPosition";
            dvDirection[i]    = p + "dvDirection";
            dvAttenuation0[i] = p + "dvAttenuation0";
            dvAttenuation1[i] = p + "dvAttenuation1";
            dvAttenuation2[i] = p + "dvAttenuation2";
            dvRange[i]        = p + "dvRange";
            dvFalloff[i]      = p + "dvFalloff";
            dvTheta[i]        = p + "dvTheta";
            dvPhi[i]          = p + "dvPhi";
        }
    }
};

GLint GetCachedUniform(const std::string &name) {
    if (current_shader_obj) return current_shader_obj->GetUniformLocation(name);
    return glGetUniformLocation(current_shader, name.c_str());
}
}

void PushLights() {
    static const LightUniformNames names;
    GLint location = GetCachedUniform(names.lighting);
    if(g_lighting) {
        if (location >= 0) glUniform1i(location, 1);
        for(int i=0;i<MAX_LIGHTS;i++) {
            if ((location = GetCachedUniform(names.enabled[i])) >= 0) glUniform1iv(location, 1, &g_lights[i].light.enabled);
            if ((location = GetCachedUniform(names.dltType[i])) >= 0) glUniform1iv(location, 1, (int *)&g_lights[i].light.dltType);

            if ((location = GetCachedUniform(names.dcvDiffuse[i])) >= 0) glUniform4fv(location, 1, glm::value_ptr(g_lights[i].light.dcvDiffuse));
            if ((location = GetCachedUniform(names.dcvSpecular[i])) >= 0) glUniform4fv(location, 1, glm::value_ptr(g_lights[i].light.dcvSpecular));
            if ((location = GetCachedUniform(names.dcvAmbient[i])) >= 0) glUniform4fv(location, 1, glm::value_ptr(g_lights[i].light.dcvAmbient));

            if ((location = GetCachedUniform(names.dvPosition[i])) >= 0) glUniform3fv(location, 1, glm::value_ptr(g_lights[i].light.dvPosition));
            if ((location = GetCachedUniform(names.dvDirection[i])) >= 0) glUniform3fv(location, 1, glm::value_ptr(g_lights[i].light.dvDirection));

            if ((location = GetCachedUniform(names.dvAttenuation0[i])) >= 0) glUniform1fv(location, 1, &g_lights[i].light.dvAttenuation0);
            if ((location = GetCachedUniform(names.dvAttenuation1[i])) >= 0) glUniform1fv(location, 1, &g_lights[i].light.dvAttenuation1);
            if ((location = GetCachedUniform(names.dvAttenuation2[i])) >= 0) glUniform1fv(location, 1, &g_lights[i].light.dvAttenuation2);

            if ((location = GetCachedUniform(names.dvRange[i])) >= 0) glUniform1fv(location, 1, &g_lights[i].light.dvRange);
            if ((location = GetCachedUniform(names.dvFalloff[i])) >= 0) glUniform1fv(location, 1, &g_lights[i].light.dvFalloff);
            if ((location = GetCachedUniform(names.dvTheta[i])) >= 0) glUniform1fv(location, 1, &g_lights[i].light.dvTheta);
            if ((location = GetCachedUniform(names.dvPhi[i])) >= 0) glUniform1fv(location, 1, &g_lights[i].light.dvPhi);
        }
    } else {
        if (location >= 0) glUniform1i(location, 0);
    }
}

};
