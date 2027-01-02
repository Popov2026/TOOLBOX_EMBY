// gpu3d.hpp — rendu 3D HD sur la carte graphique (OpenGL 3.3) : même liste de polygones que le rendu
// logiciel (Renderer3D), mêmes textures procédurales, ciel, ombres et fumée, lissage (FXAA) ; l'image
// est relue pour que le cockpit et les sprites HD soient posés dessus comme avant. Contexte OpenGL dans
// une fenêtre cachée : l'affichage du jeu ne change pas. En cas d'échec, le jeu dessine sur le processeur.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "render3d.hpp"

struct SDL_Window;

namespace scr {

class Gpu3D : public GpuBackend {
 public:
  ~Gpu3D() override;
  bool init(std::string &err);       // fenêtre cachée, contexte, programmes ; faux + raison si impossible
  bool ok() const { return ok_; }
  const std::string &name() const { return name_; }   // carte graphique (GL_RENDERER)
  bool render(const Renderer3D &r, uint32_t *out) override;

 private:
  bool build(std::string &err);
  void resize(int W, int H);
  SDL_Window *win_ = nullptr;
  void *ctx_ = nullptr;
  bool ok_ = false, failed_ = false;
  std::string name_;
  int webCtx_ = 0;   // navigateur : contexte WebGL2
  unsigned progSwz_ = 0, progShadow_ = 0, shadowFbo_ = 0, shadowTex_ = 0;
  static constexpr int SHADOW_N = 4096;   // carte des ombres du soleil (pixels de côté)
  unsigned progPoly_ = 0, progSky_ = 0, progFxaa_ = 0, vao_ = 0, vaoFull_ = 0, vbo_ = 0, ibo_ = 0;
  unsigned tex_[5] = {}, fbo_[2] = {}, color_[2] = {}, depth_ = 0;
  unsigned msFbo_ = 0, msColor_ = 0, msDepth_ = 0;   // anticrénelage matériel (MSAA) : scène rendue ici puis résolue
  int msaa_ = 0;
  bool aniso_ = false;   // filtrage anisotrope des textures
  // post-traitement : profondeur lisible, halo lumineux au quart de la résolution, caméra précédente
  unsigned progBright_ = 0, progBlur_ = 0, progPost_ = 0, bloomFbo_[2] = {}, bloomTex_[2] = {};
  int BW_ = 0, BH_ = 0;
  float prevM_[9] = {}, prevPos_[3] = {};
  float fogRGB_[3] = {0.7f, 0.75f, 0.8f};
  float lightV_[32 * 4] = {}; int nLight_ = 0; float scatK_ = 0;   // lampes de la passe des polygones, réutilisées pour la diffusion
  bool havePrev_ = false;
  unsigned progGrass_ = 0, vaoGrass_ = 0, vboGrass_ = 0, grassTex_ = 0, grassVer_ = ~0u;   // herbe instanciée
  int W_ = 0, H_ = 0;
  std::vector<float> vtx_;
  std::vector<unsigned> idx_;
  struct Run { size_t first, count; bool fixed; };
  std::vector<Run> runs_;
};

}  // namespace scr
