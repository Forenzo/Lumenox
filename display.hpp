// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define GL_GLEXT_PROTOTYPES
#include "core.hpp"
#include <GL/gl.h>
#include <SDL2/SDL.h>
struct Display {
  SDL_Window *w = nullptr;
  SDL_GLContext ctx = nullptr;
  GLuint tex[3]{}, program = 0;
  bool full = true, limited = false, hd = false, cubic = false;
  Mode m{};
  ~Display() {
    if (ctx) {
      glDeleteTextures(3, tex);
      glDeleteProgram(program);
      SDL_GL_DeleteContext(ctx);
    }
    if (w)
      SDL_DestroyWindow(w);
    SDL_Quit();
  }
  GLint loc(const char *n) { return glGetUniformLocation(program, n); }
  void init(Mode mode, int vsync) {
    m = mode;
    if (SDL_Init(SDL_INIT_VIDEO))
      throw std::runtime_error(SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    w = SDL_CreateWindow("Lumenox", SDL_WINDOWPOS_CENTERED,
                         SDL_WINDOWPOS_CENTERED, 960, 540,
                         SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                             (full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!w || !(ctx = SDL_GL_CreateContext(w)))
      throw std::runtime_error(SDL_GetError());
    SDL_ShowCursor(!full);
    // SDL may query GL_MAJOR_VERSION on 2.1, leaving GL_INVALID_ENUM.
    while (glGetError() != GL_NO_ERROR) {
    }
    if (SDL_GL_SetSwapInterval(vsync))
      fprintf(stderr, "Swap interval unavailable: %s\n", SDL_GetError());
    fprintf(stderr, "GL %s / %s\n", glGetString(GL_VERSION),
            glGetString(GL_RENDERER));
    // Fixed-function vertices supply gl_TexCoord[0] on compatibility contexts.
    const char *src = R"GL(#version 120
uniform sampler2D Y,U,V;
uniform vec2 size;
uniform vec3 scale;
uniform vec4 matrixUV;
uniform bool smoothY;
vec4 weights(float t){
 float s=1.0-t;
 return vec4(s*s*s,4.0-6.0*t*t+3.0*t*t*t,4.0-6.0*s*s+3.0*s*s*s,t*t*t)/6.0;
}
float spline(vec2 uv){
 vec2 p=uv*size-0.5;
 vec4 a=weights(fract(p.x)),b=weights(fract(p.y));
 vec2 g=vec2(a.x+a.y,b.x+b.y);
 vec2 lo=(floor(p)-0.5+vec2(a.y,b.y)/g)/size;
 vec2 hi=(floor(p)+1.5+vec2(a.w,b.w)/(1.0-g))/size;
 return mix(mix(texture2D(Y,hi).r,texture2D(Y,vec2(lo.x,hi.y)).r,g.x),
 mix(texture2D(Y,vec2(hi.x,lo.y)).r,texture2D(Y,lo).r,g.x),g.y);
}
void main(){
 vec2 uv=gl_TexCoord[0].xy;
 float y=((smoothY?spline(uv):texture2D(Y,uv).r)-scale.x)*scale.y;
 vec2 c=(vec2(texture2D(U,uv).r,texture2D(V,uv).r)-128.0/255.0)*scale.z;
 gl_FragColor=vec4(vec3(y)+vec3(matrixUV.x*c.y,dot(matrixUV.yz,c),matrixUV.w*c.x),1.0);
}
)GL";
    GLuint shader = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok;
    char log[4096]{};
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
      throw std::runtime_error(log);
    }
    program = glCreateProgram();
    glAttachShader(program, shader);
    glLinkProgram(program);
    glDeleteShader(shader);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
      glGetProgramInfoLog(program, sizeof(log), nullptr, log);
      throw std::runtime_error(log);
    }
    glUseProgram(program);
    glUniform2f(loc("size"), m.w, m.h);
    glGenTextures(3, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const char *names[] = {"Y", "U", "V"};
    for (int i = 0; i < 3; i++) {
      glUniform1i(loc(names[i]), i);
      glActiveTexture(GL_TEXTURE0 + i);
      glBindTexture(GL_TEXTURE_2D, tex[i]);
      for (auto p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER})
        glTexParameteri(GL_TEXTURE_2D, p, GL_LINEAR);
      for (auto p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T})
        glTexParameteri(GL_TEXTURE_2D, p, GL_CLAMP_TO_EDGE);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE8, i ? m.w / 2 : m.w, m.h, 0,
                   GL_LUMINANCE, GL_UNSIGNED_BYTE, nullptr);
    }
    check(glGetError() == GL_NO_ERROR, "Texture initialization failed");
  }
  void draw(const Frame &f, bool verify) {
    auto p = f.yuv.data();
    for (int i = 0; i < 3; i++) {
      int width = i ? m.w / 2 : m.w;
      glActiveTexture(GL_TEXTURE0 + i);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, m.h, GL_LUMINANCE,
                      GL_UNSIGNED_BYTE, p);
      p += width * m.h;
    }
    if (limited)
      glUniform3f(loc("scale"), 16.f / 255, 255.f / 219, 255.f / 224);
    else
      glUniform3f(loc("scale"), 0, 1, 1);
    if (hd)
      glUniform4f(loc("matrixUV"), 1.5748, -.187324, -.468124, 1.8556);
    else
      glUniform4f(loc("matrixUV"), 1.402, -.344136, -.714136, 1.772);
    glUniform1i(loc("smoothY"), cubic);
    int x, y;
    SDL_GL_GetDrawableSize(w, &x, &y);
    int a = std::min(x, y * 16 / 9), b = std::min(y, x * 9 / 16);
    glViewport((x - a) / 2, (y - b) / 2, a, b);
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 1);
    glVertex2f(-1, -1);
    glTexCoord2f(1, 1);
    glVertex2f(1, -1);
    glTexCoord2f(1, 0);
    glVertex2f(1, 1);
    glTexCoord2f(0, 0);
    glVertex2f(-1, 1);
    glEnd();
    if (verify) {
      for (int i = 0; i < 8; i++) {
        unsigned char px[4];
        glReadPixels((x - a) / 2 + (2 * i + 1) * a / 16, y / 2, 1, 1, GL_RGBA,
                     GL_UNSIGNED_BYTE, px);
        for (int j = 0; j < 3; j++)
          check(abs(int(px[j]) - ((i & (4 >> j)) ? 255 : 0)) < 10,
                "Bar colour check failed");
      }
    }
    check(glGetError() == GL_NO_ERROR, "OpenGL draw error");
    SDL_GL_SwapWindow(w);
  }
};
