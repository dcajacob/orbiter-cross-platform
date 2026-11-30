#pragma once

#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include "glad.h"

class  Shader
{
    using location = GLint;
public:
    Shader(const std::string& vertexFile, const std::string& fragmentFile);
    ~Shader();

    GLint GetUniformLocation(const std::string& name) const;

    void SetMat4(const std::string& name, const glm::mat4& value) const;
    void SetVec3(const std::string& name, const glm::vec3& value) const;
    void SetVec4(const std::string& name, const glm::vec4& value) const;
    void SetFloat(const std::string& name, float value) const;
    void SetInt(const std::string& name, int value);
    GLuint ShaderID;

private:
    mutable std::unordered_map<std::string, GLint> m_UniformCache;
};
