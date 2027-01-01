#pragma once

#include "math.h"

#include <GLES3/gl3.h>

#include <initializer_list>
#include <string>

// Stops the game with a message for the player.
[[noreturn]] void fail(const std::string& why);
// Whether the computer has taken the graphics away, as it may do after sleep or when it runs short.
// Nothing works then, until they come back empty.
bool graphics_lost();

class Program {
public:
    Program() = default;
    // The shared part of every shader, then these. `fragment` may be empty for shadows.
    Program(const char* vertex, const char* fragment);
    void use() const { glUseProgram(id_); }
    GLint at(const char* name) const { return glGetUniformLocation(id_, name); }
    void set(const char* name, float v) const { glUniform1f(at(name), v); }
    void set(const char* name, int v) const { glUniform1i(at(name), v); }
    void set(const char* name, float a, float b) const { glUniform2f(at(name), a, b); }
    void set(const char* name, Vec3 v) const { glUniform3f(at(name), v.x, v.y, v.z); }
    void set(const char* name, float a, float b, float c, float d) const { glUniform4f(at(name), a, b, c, d); }
    void set(const char* name, const Mat4& m) const { glUniformMatrix4fv(at(name), 1, GL_FALSE, m.m); }

private:
    GLuint id_ = 0;
};

GLuint make_buffer(GLenum target, const void* data, GLsizeiptr size, GLenum usage = GL_STATIC_DRAW);
GLuint make_texture(GLenum internal, int width, int height, GLenum format, GLenum type, const void* data, GLint min, GLint mag, GLint wrap);
