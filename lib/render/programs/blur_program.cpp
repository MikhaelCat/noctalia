#include "render/programs/blur_program.h"

#include "render/core/texture_handle.h"

#include <stdexcept>

namespace {

  constexpr char kVertexShader[] = R"(
precision highp float;
attribute vec2 a_position;
varying vec2 v_texcoord;

void main() {
    v_texcoord = a_position;
    vec2 ndc = a_position * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
}
)";

  // Separable Gaussian blur using bilinear-paired taps (half the texture fetches
  // for mathematically identical results with GL_LINEAR filtering).
  // Constant loop bounds keep this compliant with strict GLSL ES 1.00 compilers.
  constexpr char kFragmentShader[] = R"(
precision highp float;
uniform sampler2D u_texture;
uniform vec2 u_texelSize;
uniform vec2 u_direction;
uniform float u_radius;
varying vec2 v_texcoord;

void main() {
    float sigma = max(u_radius * 0.5, 0.0001);
    float invTwoSigmaSq = 1.0 / (2.0 * sigma * sigma);
    vec2 stepVec = u_direction * u_texelSize;

    vec4 color = texture2D(u_texture, v_texcoord);
    float total = 1.0;

    for (int k = 1; k <= 39; k += 2) {
        float fk = float(k);
        if (fk > u_radius) {
            break;
        }
        float fk1 = fk + 1.0;
        float w1 = exp(-fk * fk * invTwoSigmaSq);
        float w2 = (fk1 <= u_radius) ? exp(-fk1 * fk1 * invTwoSigmaSq) : 0.0;
        float pairW = w1 + w2;
        if (pairW <= 0.0) {
            continue;
        }
        float offset = (fk * w1 + fk1 * w2) / pairW;
        vec2 delta = stepVec * offset;
        color += (texture2D(u_texture, v_texcoord + delta) + texture2D(u_texture, v_texcoord - delta)) * pairW;
        total += 2.0 * pairW;
    }
    gl_FragColor = color / total;
}
)";

} // namespace

void BlurProgram::ensureInitialized() {
  if (m_program.isValid()) {
    return;
  }

  m_program.create(kVertexShader, kFragmentShader);

  const auto id = m_program.id();
  m_posLoc = glGetAttribLocation(id, "a_position");
  m_texLoc = glGetUniformLocation(id, "u_texture");
  m_texelSzLoc = glGetUniformLocation(id, "u_texelSize");
  m_directionLoc = glGetUniformLocation(id, "u_direction");
  m_radiusLoc = glGetUniformLocation(id, "u_radius");

  if (m_posLoc < 0 || m_texLoc < 0 || m_texelSzLoc < 0 || m_directionLoc < 0 || m_radiusLoc < 0) {
    throw std::runtime_error("failed to query blur shader locations");
  }
}

void BlurProgram::destroy() { m_program.destroy(); }

void BlurProgram::abandon() noexcept { m_program.abandon(); }

void BlurProgram::draw(
    TextureId srcTex, std::uint32_t width, std::uint32_t height, float dirX, float dirY, float radius
) const {
  if (!m_program.isValid() || srcTex == 0) {
    return;
  }

  static constexpr float kQuad[] = {
      0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 1.0F, 1.0F, 0.0F, 1.0F, 1.0F,
  };

  glUseProgram(m_program.id());

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(srcTex.value()));
  glUniform1i(m_texLoc, 0);

  glUniform2f(m_texelSzLoc, 1.0F / static_cast<float>(width), 1.0F / static_cast<float>(height));
  glUniform2f(m_directionLoc, dirX, dirY);
  glUniform1f(m_radiusLoc, radius);

  auto posAttr = static_cast<GLuint>(m_posLoc);
  glVertexAttribPointer(posAttr, 2, GL_FLOAT, GL_FALSE, 0, kQuad);
  glEnableVertexAttribArray(posAttr);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glDisableVertexAttribArray(posAttr);

  glActiveTexture(GL_TEXTURE0);
}
