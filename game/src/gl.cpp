#include "gl.h"

#include "shaders.h"
#include "ui.h"

#include <emscripten.h>
#include <emscripten/html5.h>

#include <cstdlib>

void fail(const std::string& why) {
    ui::fail(why.c_str());
    emscripten_cancel_main_loop();
    std::abort();
}

bool graphics_lost() { return emscripten_is_webgl_context_lost(emscripten_webgl_get_current_context()); }

namespace {

GLuint compile(GLenum kind, const char* source) {
    const GLuint shader = glCreateShader(kind);
    const char* parts[] = {shaders::kStart, source};
    glShaderSource(shader, 2, parts, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok && !graphics_lost()) {
        char log[2048] = {};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        fail(std::string("The graphics driver refused a shader: ") + log);
    }
    return shader;
}

}  // namespace

Program::Program(const char* vertex, const char* fragment) : id_(glCreateProgram()) {
    glAttachShader(id_, compile(GL_VERTEX_SHADER, vertex));
    glAttachShader(id_, compile(GL_FRAGMENT_SHADER, fragment));
    glLinkProgram(id_);
    GLint ok = 0;
    glGetProgramiv(id_, GL_LINK_STATUS, &ok);
    if (!ok && !graphics_lost()) {
        char log[2048] = {};
        glGetProgramInfoLog(id_, sizeof log, nullptr, log);
        fail(std::string("The graphics driver refused a program: ") + log);
    }
}

GLuint make_buffer(GLenum target, const void* data, GLsizeiptr size, GLenum usage) {
    GLuint id = 0;
    glGenBuffers(1, &id);
    glBindBuffer(target, id);
    glBufferData(target, size, data, usage);
    return id;
}

GLuint make_texture(GLenum internal, int width, int height, GLenum format, GLenum type, const void* data, GLint min, GLint mag, GLint wrap) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internal), width, height, 0, format, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    return id;
}
