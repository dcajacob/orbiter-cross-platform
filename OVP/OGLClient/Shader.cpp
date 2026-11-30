#include "glad.h"
#include "RendererFiles.h"
#include "Shader.h"
#include "Shadinclude.hpp"
#include <stdexcept>
#include <vector>
#include <sstream>
#include <fstream>
#include <glm/gtc/type_ptr.hpp>

#define OGLLOG(...) fprintf (stderr, __VA_ARGS__)

Shader::Shader(const std::string& vertexFile, const std::string& fragmentFile)
{
    /*
    std::string vf = std::string("Modules/OGLClient/") + vertexFile;
    std::ifstream isv(vf);
    std::stringstream bufv;
    bufv << isv.rdbuf();

    std::string ff = std::string("Modules/OGLClient/") + fragmentFile;
    std::ifstream isf(ff);
    std::stringstream buff;
    buff << isf.rdbuf();
*/
    GLuint vertexShader = glCreateShader(GL_VERTEX_SHADER);

    std::string tmp = Shadinclude::load(RendererFilePath(std::string("Modules/OGLClient/") + vertexFile));

//    std::string tmp = bufv.str();
    const GLchar* source = tmp.c_str();

    glShaderSource(vertexShader, 1, &source, 0);
    glCompileShader(vertexShader);

    GLint isCompiled = 0;
    glGetShaderiv(vertexShader, GL_COMPILE_STATUS, &isCompiled);
    if (isCompiled == GL_FALSE)
    {
        GLint maxLength = 0;
        glGetShaderiv(vertexShader, GL_INFO_LOG_LENGTH, &maxLength);

        std::string message;
        if (maxLength > 0) {
            std::vector<GLchar> infoLog(maxLength);
            glGetShaderInfoLog(vertexShader, maxLength, &maxLength, infoLog.data());
            message.assign(infoLog.data());
        }

        glDeleteShader(vertexShader);

        OGLLOG("Vertex shader compilation failure! %s\n", message.empty() ? "<empty log>" : message.c_str());
        throw std::runtime_error("Vertex shader compilation failed: " + vertexFile);
    }

    GLuint fragmentShader = glCreateShader(GL_FRAGMENT_SHADER);
    //tmp = buff.str();
    tmp = Shadinclude::load(RendererFilePath(std::string("Modules/OGLClient/") + fragmentFile));

    source = tmp.c_str();
    glShaderSource(fragmentShader, 1, &source, 0);
    glCompileShader(fragmentShader);

    glGetShaderiv(fragmentShader, GL_COMPILE_STATUS, &isCompiled);
    if (isCompiled == GL_FALSE)
    {
        GLint maxLength = 0;
        glGetShaderiv(fragmentShader, GL_INFO_LOG_LENGTH, &maxLength);

        std::string message;
        if (maxLength > 0) {
            std::vector<GLchar> infoLog(maxLength);
            glGetShaderInfoLog(fragmentShader, maxLength, &maxLength, infoLog.data());
            message.assign(infoLog.data());
        }

        glDeleteShader(fragmentShader);
        glDeleteShader(vertexShader);

        OGLLOG("Fragment shader compilation failure! %s\n", message.empty() ? "<empty log>" : message.c_str());
        throw std::runtime_error("Fragment shader compilation failed: " + fragmentFile);
    }

    ShaderID = glCreateProgram();

    glAttachShader(ShaderID, vertexShader);
    glAttachShader(ShaderID, fragmentShader);

    glLinkProgram(ShaderID);

    GLint isLinked = 0;
    glGetProgramiv(ShaderID, GL_LINK_STATUS, (int*)&isLinked);
    if (isLinked == GL_FALSE)
    {
        GLint maxLength = 0;
        glGetProgramiv(ShaderID, GL_INFO_LOG_LENGTH, &maxLength);

        std::string message;
        if (maxLength > 0) {
            std::vector<GLchar> infoLog(maxLength);
            glGetProgramInfoLog(ShaderID, maxLength, &maxLength, infoLog.data());
            message.assign(infoLog.data());
        }

        glDeleteProgram(ShaderID);
        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);

        OGLLOG("Shader link failure! %s\n", message.empty() ? "<empty log>" : message.c_str());
        throw std::runtime_error("Shader link failed: " + vertexFile + " / " + fragmentFile);
    }

    glDetachShader(ShaderID, vertexShader);
    glDetachShader(ShaderID, fragmentShader);
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);
}

Shader::~Shader()
{
    glDeleteProgram(ShaderID);
}
/*
void Shader::Bind() const
{
    glUseProgram(ShaderID);
    GLenum err;
	while((err = glGetError()) != GL_NO_ERROR)
	{
	// Process/log the error.
		printf("GLError: glUseProgram - 0x%04X\n", err);
        abort();
        exit(-1);
	}
}
void Shader::UnBind() const
{
    glUseProgram(0);
    GLenum err;
	while((err = glGetError()) != GL_NO_ERROR)
	{
	// Process/log the error.
		printf("GLError: glUseProgram(0) - 0x%04X\n", err);
        abort();
        exit(-1);
	}
}
*/

GLint Shader::GetUniformLocation(const std::string& name) const
{
    const auto it = m_UniformCache.find(name);
    if (it != m_UniformCache.end()) return it->second;
    const GLint location = glGetUniformLocation(ShaderID, name.c_str());
    m_UniformCache.emplace(name, location);
#ifdef ORBITER_GL_DEBUG_CHECKS
    for (GLenum err; (err = glGetError()) != GL_NO_ERROR;)
        OGLLOG("GLError: glGetUniformLocation(%s) - 0x%04X\n", name.c_str(), err);
#endif
    return location;
}

static void CheckUniformError(const char* fn, GLint location, const std::string& name)
{
#ifdef ORBITER_GL_DEBUG_CHECKS
    for (GLenum err; (err = glGetError()) != GL_NO_ERROR;)
        OGLLOG("GLError: %s - 0x%04X loc=%d %s\n", fn, err, location, name.c_str());
#else
    (void)fn;
    (void)location;
    (void)name;
#endif
}

void Shader::SetMat4(const std::string& name, const glm::mat4& value) const
{
    const GLint location = GetUniformLocation(name);
    if (location == -1) return;
    glUniformMatrix4fv(location, 1, GL_FALSE, glm::value_ptr(value));
    CheckUniformError("glUniformMatrix4fv", location, name);
}

void Shader::SetVec3(const std::string& name, const glm::vec3& value) const
{
    const GLint location = GetUniformLocation(name);
    if (location == -1) return;
    glUniform3fv(location, 1, glm::value_ptr(value));
    CheckUniformError("glUniform3fv", location, name);
}

void Shader::SetVec4(const std::string& name, const glm::vec4& value) const
{
    const GLint location = GetUniformLocation(name);
    if (location == -1) return;
    glUniform4fv(location, 1, glm::value_ptr(value));
    CheckUniformError("glUniform4fv", location, name);
}

void Shader::SetFloat(const std::string& name, float value) const
{
    const GLint location = GetUniformLocation(name);
    if (location == -1) return;
    glUniform1fv(location, 1, &value);
    CheckUniformError("glUniform1fv", location, name);
}

void Shader::SetInt(const std::string& name, int value)
{
    const GLint location = GetUniformLocation(name);
    if (location == -1) return;
    glUniform1i(location, value);
    CheckUniformError("glUniform1i", location, name);
}
