// The software rasteriser: perspective-correct textured triangles with a
// depth buffer, Gouraud lighting and per-vertex linear fog. The pixels
// are the rebuild's own; the original draws through OpenGL (or Torque's
// Direct3D wrapper) and no pixel match is claimed.
#pragma once

#include "math.hpp"
#include "texture.hpp"

#include <vector>

namespace graal3d::render {

// The camera: where it is, how it is turned (its own +y is forward, +x
// right, +z up) and its horizontal field of view.
struct View {
  M4 cameraToWorld;
  float fovDegrees = 90.0f;
  float nearPlane = 0.1f;
  float farPlane = 1000.0f;  // nothing past it is drawn
};

inline float horizontalHalfFovTangent(float fov) {
  if (!(fov > 1.0f)) fov = 1.0f;
  if (fov > 179.0f) fov = 179.0f;
  return std::tan(fov * 3.14159265358979f / 360.0f);
}

struct RasterVertex {
  V3 position;           // world space
  float u = 0, v = 0;    // texture coordinates
  float light[3] = {1, 1, 1};
  float fog = 0;         // 0 = none, 1 = all fog colour
};

struct RasterState {
  const Texture* texture = nullptr;  // null: untextured
  float color[3] = {1, 1, 1};         // multiplies the texel
  uint32_t fogColor = 0;
  bool depthTest = true;
  bool depthWrite = true;
  // Texels with alpha under 128 are not drawn (cut-out leaves and fences).
  // Off for a Torque material that is not translucent, whose alpha is the
  // environment-map amount instead.
  bool alphaTest = true;
  // Blend the four nearest texels (the clients draw through OpenGL with
  // linear filtering); off: the nearest texel. `clampTexture` holds the
  // texture at its edges instead of wrapping (sky-box faces).
  bool bilinear = true;
  bool clampTexture = false;
  // Below 1, the pixel is blended over what is there (water).
  float opacity = 1;
  // An additive layer: the pixel adds its colour times its weight to what
  // is there, wherever the depth is no nearer than what is stored (the
  // same triangle drawn again passes), writing no depth. The weight is
  // read from `weightMap`, weightSize by weightSize values, at
  // (u, v) * weightScale, blending the four nearest values bilinearly
  // (value (i, j) sits exactly at (i, j)) and wrapping. Terrain materials:
  // a black base, then one layer per material, the weights summing to 1.
  bool additive = false;
  bool writesDepth() const { return depthWrite && !additive; }
  const float* weightMap = nullptr;
  int weightSize = 0;
  float weightScale = 1;
};

// Where a world point lands on a width by height frame seen through
// `view`, as the rasterizer places it; false when it is behind the near
// plane. `depth` is its distance along the view.
bool projectPoint(const View& view, int width, int height, const V3& world, float& sx, float& sy, float& depth);

class Rasterizer {
 public:
  explicit Rasterizer(Frame frame);

  void setView(const View& view);
  const View& view() const { return view_; }
  const M4& worldToCamera() const { return worldToCamera_; }

  void clear(uint32_t color);
  void clearDepth();
  void drawTriangle(const RasterVertex& a, const RasterVertex& b, const RasterVertex& c, const RasterState& s);

  // For tests: how many pixels the last frame wrote.
  long pixelsWritten() const { return written_; }

 private:
  // A triangle clipped by six planes has at most nine corners.
  static constexpr int kMaxClipVertices = 9;
  struct ClipVertex {
    float x, y, d;  // camera space: right, up, forward (depth)
    float u, v, l[3], fog;
  };
  void drawClipped(const ClipVertex* poly, int count, const RasterState& s);

  Frame frame_;
  std::vector<float> depth_;  // 1 / depth; 0 = empty
  View view_;
  M4 worldToCamera_;
  float focal_ = 1;  // pixels per unit at depth 1
  long written_ = 0;
};

}  // namespace graal3d::render
