// hdview.cpp — voir hdview.hpp
#include "hdview.hpp"

#include <array>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <thread>
#include <cstdio>
#include <cstdlib>

namespace scr {
namespace {

constexpr uint32_t A_POS = 0x10ac2, A_PITCH = 0x10ace, A_YAW = 0x10ad0, A_ROLL = 0x10ad2, A_TRACK = 0x1112d;
constexpr double PI = 3.14159265358979323846;
constexpr double ANG = 2 * PI / 65536;
constexpr double GROUND_RAW = 512;    // niveau du sol (hauteur brute)
constexpr double START_LINE_W = 40;   // épaisseur de la ligne de départ (unités du monde)

double wrapPi(double a) {
  while (a > PI) a -= 2 * PI;
  while (a < -PI) a += 2 * PI;
  return a;
}

uint32_t shadeARGB(uint32_t c, double k) {
  auto ch = [&](int s) { return uint32_t(std::clamp(int(((c >> s) & 255) * k + 0.5), 0, 255)) << s; };
  return 0xff000000u | ch(16) | ch(8) | ch(0);
}

// collines de l'horizon : deux couches déterministes
struct Hills {
  double h[2][65];
  Hills() {
    uint32_t r = 12345;
    auto rnd = [&] { r = r * 1103515245u + 12345u; return ((r >> 8) & 0xffff) / 65535.0; };
    for (int l = 0; l < 2; l++) {
      double v = 0.03;
      for (int i = 0; i <= 64; i++) {
        v += (rnd() - 0.5) * (l ? 0.02 : 0.035);
        v = std::clamp(v, 0.004, l ? 0.045 : 0.07);
        h[l][i] = v;
      }
      h[l][64] = h[l][0];
    }
  }
};
const Hills HILLS;

}  // namespace

HdView::HdView(const Machine &m) : tracks_(decodeTracks(m.image(), m.trackSet())) { Renderer3D::warmTextures(); }

// flamme du boost en haute définition, tirée pixel pour pixel du sprite d'origine : même silhouette
// (les 4 flammes de chaque côté), même place, mêmes couleurs (bord jaune, cœur blanc) ; les contours
// en escalier sont lissés par un agrandissement filtré, avec un léger halo autour.
const HdView::FlameImg &HdView::flameFor(int id, double s, const Machine &m) {
  FlameImg &F = flames_[id];
  if (F.scale == s && !F.px.empty()) return F;
  F = FlameImg{};
  F.scale = s;
  std::vector<int> px;
  int w, h;
  if (!m.spritePixels(id, px, w, h)) return F;
  // champs à la résolution d'origine : présence de flamme et cœur blanc, avec un pixel de marge
  const int M = 4, sw = w + 2 * M, sh = h + 2 * M;
  std::vector<float> fire(size_t(sw) * sh, 0.f), core(fire.size(), 0.f);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      int v = px[size_t(y) * w + x];
      if (v < 0) continue;
      uint32_t c = m.paletteARGB(v);
      int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
      size_t k = size_t(y + M) * sw + x + M;
      fire[k] = 1.f;
      core[k] = (b > 128 && r > 128 && g > 128) ? 1.f : 0.f;
    }
  // flou gaussien séparable (sigma en pixels d'origine)
  auto blur = [&](const std::vector<float> &in, double sigma) {
    int rad = std::max(1, int(std::ceil(sigma * 3)));
    std::vector<float> k(2 * rad + 1), tmp(in.size()), out(in.size());
    float sum = 0;
    for (int i = -rad; i <= rad; i++) sum += k[i + rad] = float(std::exp(-i * i / (2 * sigma * sigma)));
    for (auto &v : k) v /= sum;
    for (int y = 0; y < sh; y++)
      for (int x = 0; x < sw; x++) {
        float a = 0;
        for (int i = -rad; i <= rad; i++) a += k[i + rad] * in[size_t(y) * sw + std::clamp(x + i, 0, sw - 1)];
        tmp[size_t(y) * sw + x] = a;
      }
    for (int y = 0; y < sh; y++)
      for (int x = 0; x < sw; x++) {
        float a = 0;
        for (int i = -rad; i <= rad; i++) a += k[i + rad] * tmp[size_t(std::clamp(y + i, 0, sh - 1)) * sw + x];
        out[size_t(y) * sw + x] = a;
      }
    return out;
  };
  std::vector<float> fireS = blur(fire, 0.6), coreS = blur(core, 0.7), halo = blur(fire, 2.0);
  auto sample = [&](const std::vector<float> &f, double u, double v) {   // bilinéaire, u/v en pixels d'origine
    u -= 0.5; v -= 0.5;
    int x0 = int(std::floor(u)), y0 = int(std::floor(v));
    double tx = u - x0, ty = v - y0;
    auto at = [&](int x, int y) { return (x < 0 || y < 0 || x >= sw || y >= sh) ? 0.f : f[size_t(y) * sw + x]; };
    return (at(x0, y0) * (1 - tx) + at(x0 + 1, y0) * tx) * (1 - ty) + (at(x0, y0 + 1) * (1 - tx) + at(x0 + 1, y0 + 1) * tx) * ty;
  };
  auto smooth = [](double a, double b, double x) { double t = std::clamp((x - a) / (b - a), 0.0, 1.0); return t * t * (3 - 2 * t); };
  // couleurs du jeu : jaune (bord) et blanc (cœur)
  uint32_t yel = 0xffffff00u, wht = 0xffffffffu;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      int v = px[size_t(y) * w + x];
      if (v < 0) continue;
      uint32_t c = m.paletteARGB(v);
      if ((c & 255) > 128) wht = c; else yel = c;
    }
  F.ox = -M * s; F.oy = -M * s;
  F.w = int(std::ceil(sw * s)); F.h = int(std::ceil(sh * s));
  F.px.assign(size_t(F.w) * F.h * 4, 0.f);
  for (int Y = 0; Y < F.h; Y++)
    for (int X = 0; X < F.w; X++) {
      double u = (X + 0.5) / s, v = (Y + 0.5) / s;
      double a = smooth(0.38, 0.62, sample(fireS, u, v));          // contour lissé de la silhouette d'origine
      double wc = smooth(0.30, 0.65, sample(coreS, u, v));         // cœur blanc
      double g = sample(halo, u, v) * 0.35 * (1 - a);               // halo (lumière ajoutée)
      auto ch = [&](int sh8) {
        double cy = (yel >> sh8) & 255, cw = (wht >> sh8) & 255;
        return float((cy + (cw - cy) * wc) / 255.0);
      };
      float *o = &F.px[(size_t(Y) * F.w + X) * 4];
      o[0] = float(a);                                   // couverture
      o[1] = float(a) * ch(16); o[2] = float(a) * ch(8); o[3] = float(a) * ch(0);   // couleur prémultipliée
      // halo : jaune orangé additif
      o[1] += float(g * 1.0); o[2] += float(g * 0.75); o[3] += float(g * 0.15);
    }
  return F;
}

void HdView::drawFlame(int id, double x0, double y0, double s, const Machine &m, uint32_t *out, int W, int H) {
  const FlameImg &F = flameFor(id, s, m);
  if (F.px.empty()) return;
  int bx = int(std::lround(x0 + F.ox)), by = int(std::lround(y0 + F.oy));
  for (int Y = std::max(0, -by); Y < F.h && by + Y < H; Y++) {
    uint32_t *o = out + size_t(by + Y) * W;
    for (int X = std::max(0, -bx); X < F.w && bx + X < W; X++) {
      const float *f = &F.px[(size_t(Y) * F.w + X) * 4];
      if (f[0] <= 0.f && f[1] <= 0.f) continue;
      uint32_t c = o[bx + X];
      auto mix = [&](int sh8, float add) {
        return uint32_t(std::clamp(int(((c >> sh8) & 255) * (1 - f[0]) + add * 255 + 0.5f), 0, 255)) << sh8;
      };
      o[bx + X] = 0xff000000u | mix(16, f[1]) | mix(8, f[2]) | mix(0, f[3]);
    }
  }
}

// le jeu réécrit une partie des données des circuits pendant la course (pont-levis de DRAW BRIDGE :
// hauteurs des pièces du pont, $13E75-$13EB8 et quelques autres) ; la géométrie HD suit la mémoire
void HdView::followLiveTrack(const Machine &m) {
  constexpr uint32_t BASE = 0x10100, LO = 0x13670, HI = 0x16000;
  const Bytes &img = m.image();
  if (img.size() < HI - BASE) return;
  bool changed = liveTrack_.size() != HI - LO;
  for (uint32_t a = LO; !changed && a < HI; a++) changed = liveTrack_[a - LO] != m.b(a);
  if (!changed) return;
  liveTrack_.resize(HI - LO);
  for (uint32_t a = LO; a < HI; a++) liveTrack_[a - LO] = m.b(a);
  if (liveImage_.size() != img.size()) liveImage_ = img;
  std::copy(liveTrack_.begin(), liveTrack_.end(), liveImage_.begin() + (LO - BASE));
  try { tracks_ = decodeTracks(liveImage_, m.trackSet()); }
  catch (std::exception &) { tracks_ = decodeTracks(img, m.trackSet()); }   // données en cours d'écriture : celles du disque
}

void HdView::afterFrame(const Machine &m) {
  frame_++;
  followLiveTrack(m);
  {   // dégâts de la voiture du joueur : une hausse = choc ou réception brutale (étincelles, fumée)
    int d = m.b(0x10939) + m.b(0x1093a) + m.b(0x1093b);
    if (ownDamage_ >= 0 && d > ownDamage_) ownImpact_ = std::min(63, ownImpact_ + (d - ownDamage_) * 4);
    ownDamage_ = d;
  }
  {   // vent relatif : vitesse au sol de la voiture ($10AD4 / $10AD8)
    double vx = int16_t(m.w(0x10ad4)), vz = int16_t(m.w(0x10ad8));
    windTarget_ = std::clamp(std::sqrt(vx * vx + vz * vz) / 20000.0, 0.0, 1.0);
  }
  if (m.ticks() != lastTicks_) {
    lastTicks_ = m.ticks();
    if (lastTickFrame_) {
      intervals_.push_back(double(frame_ - lastTickFrame_));
      while (intervals_.size() > 8) intervals_.pop_front();
      // retard = plus long intervalle récent (+1 trame : l'état est relevé une trame après le tick)
      double mx = 0;
      for (double d : intervals_) mx = std::max(mx, std::min(d, 30.0));
      double target = mx + 1;
      // le retard s'adapte vite à la hausse, lentement à la baisse (pas d'à-coups)
      tickPeriod_ = target > tickPeriod_ ? target : 0.95 * tickPeriod_ + 0.05 * target;
    }
    lastTickFrame_ = frame_;
    // la physique est terminée bien avant la fin de la trame suivante : on lit l'état alors
    pendingSnap_ = true;
    return;
  }
  if (pendingSnap_) {
    pendingSnap_ = false;
    Snap s;
    s.t = frame_;
    s.p.x = int32_t(m.l(A_POS)) / 65536.0 * 16;
    s.p.y = int32_t(m.l(A_POS + 4)) / 65536.0 * 16;
    s.p.z = int32_t(m.l(A_POS + 8)) / 65536.0 * 16;
    s.p.pitch = int16_t(m.w(A_PITCH)) * ANG;
    s.p.yaw = m.w(A_YAW) * ANG;
    s.p.roll = int16_t(m.w(A_ROLL)) * ANG;
    s.track = m.b(A_TRACK) & 7;
    s.opp = opponentFromGame(m, s.track);
    s.oppImpact = oppImpact_;
    snaps_.push_back(s);
    while (snaps_.size() > 32) snaps_.pop_front();
  }
}

Pose HdView::poseFromState(const uint8_t *b) {
  auto L = [&](int o) { return int32_t((uint32_t(b[o]) << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]); };
  auto W = [&](int o) { return uint16_t((b[o] << 8) | b[o + 1]); };
  Pose p;
  p.x = L(0) / 65536.0 * 16; p.y = L(4) / 65536.0 * 16; p.z = L(8) / 65536.0 * 16;
  p.pitch = int16_t(W(12)) * ANG; p.yaw = W(14) * ANG; p.roll = int16_t(W(16)) * ANG;
  return p;
}

double HdView::playTime(double t) {
  double target = t - delay();
  double dt = t - lastT_;
  lastT_ = t;
  if (dt < 0 || dt > 25 || std::fabs(target - playT_) > 25) playT_ = target;          // reprise / saut
  else playT_ += dt * std::clamp(1 + 0.08 * (target - playT_), 0.75, 1.25);
  return playT_;
}

static const int FLAME_IDS[] = {6, 7, 49, 8, 9, 50};   // flammes du boost (gauche / droite)

int HdView::loadAssets(Machine &m, const std::string &dir) {
  // dossier vide : images HD désactivées (sprites et cockpit du jeu, agrandis)
  for (int id = 0; id < 256; id++) m.watchSprite(id, false);
  int n = assets.load(dir);
  // images du cockpit à l'échelle de l'écran : recalculées (textures coupées : plus rien de HD)
  ckScaled_.clear(); ckFront_.clear(); ckBack_.clear(); ckData_ = ckFrontData_ = ckBackData_ = nullptr; ckW_ = 0;
  ckRef_.clear(); ckRefFrames_ = 0; tubeTop_.clear(); crackHash_ = 0;
  crowdWav = !dir.empty() && crowd_.loadWav(dir + "/foule.wav");
  for (auto &[id, spr] : assets.sprites()) m.watchSprite(id);
  if (params.builtinFlames)
    for (int id : FLAME_IDS) m.watchSprite(id);
  return n;
}

// image HD d'un sprite : celle du dossier hd/ (les flammes sans image sont dessinées par drawFlame)
const HdSprite *HdView::spriteFor(int id, const Machine &) { return assets.sprite(id); }

void HdView::setTracks(const Machine &m) {
  tracks_ = decodeTracks(m.image(), m.trackSet());
  liveTrack_.clear();   // relu depuis la mémoire à la prochaine trame
  scenery_.clear(); crowdTrack_ = -1; hint_ = -1;
}

void HdView::mixCrowd(int16_t *pcm, size_t n, int rate, double volume) {
  if (!params.scenery || !racing() || snaps_.size() < 2) return;
  const int track = snaps_.back().track & 7;
  if (track != crowdTrack_) {   // tribunes du circuit (même décor que celui qui est dessiné)
    auto it = scenery_.find(track);
    if (it == scenery_.end()) it = scenery_.emplace(track, buildScenery(tracks_[track], params.density)).first;
    crowdSrc_.clear();
    for (const SceneObj &o : it->second)
      if (o.kind == SCENE_STAND) crowdSrc_.push_back({o.x - o.fx * 350, o.z - o.fz * 350, o.len / 2, o.fx, o.fz});   // public : milieu des gradins
    crowdTrack_ = track; crowd_.reset();
  }
  // auditeur : la voiture ; vitesse sur la dernière demi-seconde (50 trames / s)
  const Snap &b = snaps_.back();
  const Snap *a = &snaps_.front();
  for (const Snap &s : snaps_) if (b.t - s.t >= 12) a = &s;
  double vx = 0, vz = 0;
  if (b.t > a->t && std::fabs(b.p.x - a->p.x) + std::fabs(b.p.z - a->p.z) < 3000 && a->track == b.track) {
    vx = (b.p.x - a->p.x) / (b.t - a->t) * 50; vz = (b.p.z - a->p.z) / (b.t - a->t) * 50;
  }
  crowd_.mix(pcm, n, rate, volume, crowdSrc_, b.p.x, b.p.z, vx, vz);
}

bool HdView::snowing() const { return params.ultra && params.weather == 4 && Renderer3D::gpu() && racing(); }
// vent de neige : bruit filtré par deux résonances dont la hauteur suit les rafales (hurlement sourd),
// plus fort et plus aigu avec la vitesse
void HdView::mixWind(int16_t *pcm, size_t n, int rate, double volume) {
  const double target = snowing() ? 1.0 : 0.0;
  if (target == 0 && windGain_ < 1e-4) { windGain_ = 0; return; }
  auto rnd = [&] { windSeed_ = windSeed_ * 1664525u + 1013904223u; return double(int32_t(windSeed_)) / 2147483648.0; };
  const double sp = std::clamp(wind_, 0.0, 1.0);
  for (size_t i = 0; i < n; i++) {
    windGain_ += (target - windGain_) * 0.00004;
    if ((i & 255) == 0) {   // rafales : marche aléatoire lente
      if (std::fabs(windGust_ - windGustT_) < 0.02) windGustT_ = 0.15 + 0.85 * std::fabs(rnd());
      windGust_ += (windGustT_ - windGust_) * (256.0 / rate) * 0.35;
    }
    const double w = rnd();
    const double g = windGust_ * (0.6 + 0.6 * sp);
    for (int b = 0; b < 2; b++) {   // deux filtres passe-bande (variables d'état) dont la hauteur suit la rafale
      const double fc = (220.0 + 650.0 * g) * (b ? 2.1 : 1.0);
      const double f = 2 * std::sin(PI * fc / rate), q = b ? 0.18 : 0.12;
      windLow_[b] += f * windBand_[b];
      const double high = w - windLow_[b] - q * windBand_[b];
      windBand_[b] += f * high;
    }
    windBand2_[0] += (w - windBand2_[0]) * (2 * PI * 180.0 / rate);   // souffle grave
    const double v = (windBand_[0] * 0.09 + windBand_[1] * 0.045 * (0.4 + sp)) * (0.35 + 0.9 * g) + windBand2_[0] * 0.5 * (0.3 + 0.7 * g);
    const int out = int(pcm[i] + v * windGain_ * volume * 32767.0 * 1.7);
    pcm[i] = int16_t(std::clamp(out, -32768, 32767));
  }
}
bool HdView::raining() const { return params.ultra && (params.weather == 1 || params.weather == 2) && Renderer3D::gpu() && racing(); }

void HdView::mixFireworks(int16_t *pcm, size_t n, int rate, double volume) {
  const unsigned w = fwEvW_.load(std::memory_order_acquire);
  for (; fwEvR_ != w; fwEvR_++) {   // nouveaux sons : une voix libre (ou la plus avancée)
    const FwEv e = fwEv_[fwEvR_ & 31];
    int best = 0;
    for (int i = 0; i < 8; i++) if (fwV_[i].type < 0 || fwV_[i].t > fwV_[best].t) { best = i; if (fwV_[i].type < 0) break; }
    fwV_[best] = FwVoice{}; fwV_[best].type = e.type; fwV_[best].delay = e.delay * rate; fwV_[best].gain = e.gain;
  }
  auto rnd = [&] { fwSeed_ = fwSeed_ * 1664525u + 1013904223u; return double(int32_t(fwSeed_)) / 2147483648.0; };
  bool any = false;
  for (auto &v : fwV_) if (v.type >= 0) any = true;
  if (!any) return;
  for (size_t i = 0; i < n; i++) {
    double out = 0;
    const double nz = rnd();
    for (auto &v : fwV_) {
      if (v.type < 0) continue;
      if (v.delay > 0) { v.delay -= 1; continue; }
      const double t = v.t / rate;
      if (v.type == 0) {   // sifflement qui monte (1,1 s)
        if (t > 1.15) { v.type = -1; continue; }
        const double f = 900 + 1700 * t;
        v.ph += 2 * PI * f / rate;
        const double env = std::min(1.0, t * 8) * (1.0 - t / 1.15);
        v.lp += (nz - v.lp) * 0.3;
        out += (std::sin(v.ph) * 0.6 + v.lp * 0.5) * env * v.gain * 0.12;
      } else {   // détonation : coup sourd, puis crépitement des étincelles
        if (t > 2.6) { v.type = -1; continue; }
        v.lp += (nz - v.lp) * (2 * PI * 140.0 / rate); v.lp2 += (nz - v.lp2) * (2 * PI * 900.0 / rate);
        const double boom = std::exp(-t * 7.0) * (v.lp * 5.0 + v.lp2 * 1.2) + (t < 0.01 ? nz * 0.6 : 0.0);
        double crk = 0;
        if (t > 0.25 && rnd() > 1.0 - 180.0 / rate * std::exp(-(t - 0.25) * 1.2)) crk = nz * 0.9;   // petits claquements
        out += (boom * 0.32 + crk * 0.25) * v.gain;
      }
      v.t += 1;
    }
    const int x = int(pcm[i] + out * volume * 32767.0 * 0.5);
    pcm[i] = int16_t(std::clamp(x, -32768, 32767));
  }
}

void HdView::mixRain(int16_t *pcm, size_t n, int rate, double volume) {
  const double target = raining() ? 1.0 : 0.0;
  if (target == 0 && rainGain_ < 1e-4) { rainGain_ = 0; return; }
  auto rnd = [&] { rainSeed_ = rainSeed_ * 1664525u + 1013904223u; return double(int32_t(rainSeed_)) / 2147483648.0; };
  const double kLp = 1 - std::exp(-2 * PI * 2600.0 / rate), kLp2 = 1 - std::exp(-2 * PI * 700.0 / rate);
  const double kHp = std::exp(-2 * PI * 250.0 / rate);
  const double kT = 1 - std::exp(-2 * PI * 3800.0 / rate);
  const double tyre = std::pow(std::clamp(wind_, 0.0, 1.0), 1.3);
  for (size_t i = 0; i < n; i++) {
    rainGain_ += (target - rainGain_) * 0.00005;   // fondu d'une seconde environ
    const double w = rnd();
    // averse : bruit large, aigus adoucis, graves coupés (pas de grondement)
    rainLp_ += (w - rainLp_) * kLp; rainLp2_ += (w - rainLp2_) * kLp2;
    const double band = rainLp_ * 0.7 + rainLp2_ * 0.5;
    rainHp_ = kHp * (rainHp_ + band - rainHpIn_); rainHpIn_ = band;
    double v = rainHp_ * 0.24;
    // gouttes qui claquent sur la carrosserie : petits tintements aléatoires
    if (dropEnv_ < 0.02 && rnd() > 1 - 40.0 / rate) { dropEnv_ = 0.3 + 0.7 * std::fabs(rnd()); dropF_ = 2 * PI * (1800 + 2400 * std::fabs(rnd())) / rate; dropPh_ = 0; }
    if (dropEnv_ > 0.001) { v += std::sin(dropPh_) * dropEnv_ * 0.05; dropPh_ += dropF_; dropEnv_ *= 0.9985; }
    // tonnerre : craquement si l'éclair est proche, puis grondement grave qui roule et s'éteint
    if (thunderPending_ == 1) { thunderPending_ = 2; thunderDelay_ *= rate; }
    if (thunderPending_ == 2 && --thunderDelay_ <= 0) { thunderPending_ = 0; thunderEnv_ = thunderGain_; thunderCrack_ = thunderGain_ > 0.75 ? thunderGain_ : 0; }
    if (thunderEnv_ > 1e-4) {
      thunderLp_ += (w - thunderLp_) * (2 * PI * 90.0 / rate); thunderLp2_ += (w - thunderLp2_) * (2 * PI * 320.0 / rate);
      const double grumble = 0.6 + 0.4 * std::sin(thunderEnv_ * 40);   // roulements
      v += (thunderLp_ * 2.6 + thunderLp2_ * 0.5) * thunderEnv_ * grumble * 0.5 + w * thunderCrack_ * 0.35;
      thunderEnv_ *= 1 - 1.0 / (rate * 1.6);
      thunderCrack_ *= 1 - 1.0 / (rate * 0.08);
    }
    // pneus sur l'eau : chuintement qui monte avec la vitesse
    tyreLp_ += (w - tyreLp_) * kT; tyreBp_ += ((w - tyreLp_) - tyreBp_) * 0.5;
    v += (tyreLp_ * 0.5 + tyreBp_ * 0.4) * tyre * 0.22;
    const int x = int(pcm[i] + v * rainGain_ * volume * 32767.0);
    pcm[i] = int16_t(std::clamp(x, -32768, 32767));
  }
}

bool HdView::racing() const { return !snaps_.empty() && frame_ - lastTickFrame_ < 40; }

Pose HdView::poseAt(double t) const {
  if (snaps_.empty()) return {};
  if (t <= snaps_.front().t) return snaps_.front().p;
  for (size_t i = 0; i + 1 < snaps_.size(); i++) {
    const Snap &a = snaps_[i], &b = snaps_[i + 1];
    // au-delà du dernier état connu (retard court) : trajectoire prolongée d'au plus 0,6 intervalle
    const bool last = i + 2 == snaps_.size();
    if (t < b.t || last) {
      double k = std::min((t - a.t) / (b.t - a.t), 1.6);
      double d = std::fabs(b.p.x - a.p.x) + std::fabs(b.p.y - a.p.y) + std::fabs(b.p.z - a.p.z);
      if (d > 3000 || a.track != b.track) return k < 0.5 ? a.p : b.p;   // grue / changement de circuit
      Pose p;
      p.x = a.p.x + (b.p.x - a.p.x) * k; p.y = a.p.y + (b.p.y - a.p.y) * k; p.z = a.p.z + (b.p.z - a.p.z) * k;
      p.yaw = a.p.yaw + wrapPi(b.p.yaw - a.p.yaw) * k;
      p.pitch = a.p.pitch + wrapPi(b.p.pitch - a.p.pitch) * k;
      p.roll = a.p.roll + wrapPi(b.p.roll - a.p.roll) * k;
      return p;
    }
  }
  return snaps_.back().p;
}

bool HdView::surfaceRaw(const Track &t, double x, double z, double yRef, double &y) {
  const int n = int(t.secs.size());
  if (!n) return false;
  int from = 0, to = n - 1;
  if (hint_ >= 0 && hint_ < n) { from = hint_ - 24; to = hint_ + 24; }
  double best = 1e30;
  bool found = false;
  for (int k = from; k <= to; k++) {
    int i = ((k % n) + n) % n;
    const Section &A = t.secs[i], &B = t.secs[(i + 1) % n];
    const double P[4][3] = {{A.lx, A.ly, A.lz}, {A.rx, A.ry, A.rz}, {B.rx, B.ry, B.rz}, {B.lx, B.ly, B.lz}};
    static const int tri[2][3] = {{0, 1, 2}, {0, 2, 3}};
    for (const auto &T : tri) {
      const double *a = P[T[0]], *b = P[T[1]], *c = P[T[2]];
      double v0x = b[0] - a[0], v0z = b[2] - a[2], v1x = c[0] - a[0], v1z = c[2] - a[2], v2x = x - a[0], v2z = z - a[2];
      double den = v0x * v1z - v1x * v0z;
      if (std::fabs(den) < 1e-9) continue;
      double u = (v2x * v1z - v1x * v2z) / den, v = (v0x * v2z - v2x * v0z) / den;
      if (u < -1e-6 || v < -1e-6 || u + v > 1 + 1e-6) continue;
      double h = a[1] + u * (b[1] - a[1]) + v * (c[1] - a[1]);
      double score = std::fabs(h - yRef) + (h > yRef + 400 ? 1e6 : 0);   // pas une route bien au-dessus (croisements)
      if (score < best) { best = score; y = h; hint_ = i; found = true; }
    }
  }
  if (!found && hint_ >= 0) { hint_ = -1; return surfaceRaw(t, x, z, yRef, y); }   // recherche complète
  return found;
}

// position de l'adversaire : pièce $10907, section $108F6 + fraction $108F7/256, position en travers
// de la route $109D6 (0 = bord gauche, 255 = bord droit). Hauteur : surface de la route, avec une
// trajectoire balistique au-dessus des sauts (la route s'y dérobe plus vite que la gravité).
OppPose HdView::opponentFromGame(const Machine &m, int track) {
  OppPose o;
  if (!m.opponentInRace() || !params.opponent3D) { oppHave_ = false; return o; }
  const Track &t = tracks_[track & 7];
  const int n = int(t.secs.size());
  int piece = m.b(0x10907), sec = m.b(0x108f6), first = -1;
  double fr = m.b(0x108f7) / 256.0, u = std::clamp(m.w(0x109d6) / 256.0, 0.0, 1.0);
  for (int i = 0; i < n; i++)
    if (t.secs[i].piece == piece) { first = i; break; }
  if (first < 0) { oppHave_ = false; return o; }
  int g0 = ((first - 1 + sec) % n + n) % n, g1 = (g0 + 1) % n;
  const Section &A = t.secs[g0], &B = t.secs[g1];
  auto L = [&](double a, double b) { return a + (b - a) * fr; };
  double lx = L(A.lx, B.lx), lz = L(A.lz, B.lz), rx = L(A.rx, B.rx), rz = L(A.rz, B.rz), hl = L(A.ly, B.ly), hr = L(A.ry, B.ry);
  o.x = lx + (rx - lx) * u; o.z = lz + (rz - lz) * u;
  double surf = hl + (hr - hl) * u;
  // repère : avant = sens de la section, droite = bord gauche -> bord droit (hauteurs en unités monde)
  const double hs = params.hScale;
  double fx = (B.lx + B.rx - A.lx - A.rx) / 2, fz = (B.lz + B.rz - A.lz - A.rz) / 2;
  double fy = ((B.ly + B.ry - A.ly - A.ry) / 2) * hs;
  double fl = std::sqrt(fx * fx + fy * fy + fz * fz);
  if (fl < 1e-6) { fx = 0; fy = 0; fz = 1; fl = 1; }   // section verticale (saut) : garder un repère plat
  if (std::hypot(fx, fz) < 1) { fy = 0; fl = std::hypot(fx, fz) > 1e-6 ? std::hypot(fx, fz) : 1; }
  o.fwd = {fx / fl, fy / fl, fz / fl};
  double ry = (hr - hl) * hs, rl = std::sqrt((rx - lx) * (rx - lx) + ry * ry + (rz - lz) * (rz - lz));
  o.right = {(rx - lx) / rl, ry / rl, (rz - lz) / rl};
  // hauteur : celle que le jeu calcule pour l'adversaire, au sol comme en vol ($10B50 gauche,
  // $10B52 droite, $10B54 milieu ; même échelle que la route) — trajectoire en cloche pendant les sauts
  double y = int16_t(m.w(0x10b54));
  if (std::fabs(y - surf) > 20000) y = surf;   // valeur absente : sur la route
  {   // valeur figée alors que l'adversaire roule (non calculée par le jeu) : sur la route
    const bool moved = std::hypot(o.x - oppPx_, o.z - oppPz_) > 1;
    oppStale_ = oppHave_ && moved && y == oppRaw_ ? oppStale_ + 1 : 0;
    oppRaw_ = y;
    if (oppStale_ > 8 && std::fabs(y - surf) > 100) y = surf;
  }
  oppImpact_ = 0;
  const double air = y - surf;
  if (!oppHave_ || std::fabs(y - oppY_) > 3000) { oppVy_ = 0; oppAir_ = air; oppHave_ = true; oppPx_ = o.x; oppPz_ = o.z; }
  else {
    const double vy = y - oppY_;
    // atterrissage : en l'air au dernier état, sur la route maintenant, en descendant vite
    if (oppAir_ > 40 && air < 40 && oppVy_ < -30) oppImpact_ = std::clamp(int(-oppVy_ / 5), 4, 50);
    // en vol : la voiture suit sa trajectoire (nez vers le haut à la montée, vers le bas à la descente)
    const double step = std::hypot(o.x - oppPx_, o.z - oppPz_);
    if (air > 40 && step > 1) {
      const double hx = o.fwd.x, hz = o.fwd.z, hl = std::hypot(hx, hz);
      if (hl > 1e-6) {
        const double slope = std::clamp(vy * hs / step, -1.5, 1.5);
        const double l = std::sqrt(1 + slope * slope);
        o.fwd = {hx / hl / l, slope / l, hz / hl / l};
      }
    }
    oppVy_ = vy; oppAir_ = air; oppPx_ = o.x; oppPz_ = o.z;
  }
  oppY_ = y;
  o.yRaw = oppY_;
  o.valid = true;
  return o;
}

// flammes du boost : comme vu du cockpit, le moteur V8 sur le capot crache 8 petites flammes
// (4 échappements de chaque côté) qui montent et partent vers l'arrière ; repère et échelle de addCar
void HdView::addFlames(const OppPose &o, double hs, int seed) {
  const Vec3 r = o.right, f = o.fwd;
  Vec3 u{f.y * r.z - f.z * r.y, f.z * r.x - f.x * r.z, f.x * r.y - f.y * r.x};
  if (u.y < 0) u = {-u.x, -u.y, -u.z};
  const double base = o.yRaw * hs, K = 0.55;
  auto W = [&](double x, double y, double z) {
    x *= K; y *= K; z *= K;
    y -= o.squat * K;
    return Vec3{o.x + r.x * x + u.x * y + f.x * z, base + r.y * x + u.y * y + f.y * z, o.z + r.z * x + u.z * y + f.z * z};
  };
  uint32_t h = (flameTick_++ + uint32_t(seed) * 7919u) * 2654435761u;
  for (int side = -1; side <= 1; side += 2)
    for (int k = 0; k < 4; k++) {
      h = h * 1103515245u + 12345u;
      // échappements le long du moteur, sortant du toit de la cabine (pente : y 45 à l'avant z 150,
      // 99 à l'arrière z -95, demi-largeur 37) ; pied légèrement enfoncé, caché par la carrosserie
      const double z0 = 128 - k * 22, x0 = side * 24, y0 = 45 + 54 * (150 - z0) / 245 - 3;
      double up = 34 + double((h >> 16) % 26), back = 14 + double((h >> 10) % 12), w = 6 + double((h >> 8) % 3);
      // jet en dégradé : jaune à la sortie de l'échappement, orange au milieu, rouge à la pointe
      // (tranches successives d'une pyramide qui s'affine vers le haut, l'arrière et l'extérieur)
      auto grad = [](double s, double flick) {
        static const double C[3][3] = {{255, 230, 70}, {255, 140, 25}, {225, 35, 15}};   // jaune, orange, rouge
        double t = std::min(std::max(s, 0.0), 1.0) * 2;
        int i = t >= 1 ? 1 : 0; double k = t - i;
        uint32_t col = 0xff000000u;
        for (int c = 0; c < 3; c++) {
          double v = (C[i][c] + (C[i + 1][c] - C[i][c]) * k) * flick;
          col |= uint32_t(std::min(255.0, std::max(0.0, v))) << (16 - 8 * c);
        }
        return col;
      };
      const double flick = 0.88 + 0.12 * double((h >> 3) % 8) / 7;   // vacillement de la luminosité
      const double tx = side * up * 0.8, ty = up, tz = -back;           // pointe : inclinée vers l'extérieur (en V)
      const int bands = 8;
      auto ring = [&](double s, Vec3 out[4]) {
        double wd = w * (1 - s), cx = x0 + tx * s, cy = y0 + ty * s, cz = z0 + tz * s;
        out[0] = W(cx - wd, cy, cz - wd); out[1] = W(cx + wd, cy, cz - wd);
        out[2] = W(cx + wd, cy, cz + wd); out[3] = W(cx - wd, cy, cz + wd);
      };
      Vec3 lo[4], hi[4];
      ring(0, lo);
      for (int bnd = 0; bnd < bands; bnd++) {
        double s0 = double(bnd) / bands, s1 = double(bnd + 1) / bands;
        uint32_t col = grad((s0 + s1) / 2, flick);
        if (bnd == bands - 1) {   // dernière tranche : pointe
          Vec3 tip = W(x0 + tx, y0 + ty, z0 + tz);
          for (int e = 0; e < 4; e++) { Vec3 t[3] = {lo[e], lo[(e + 1) % 4], tip}; r3d_.poly(t, 3, col); }
        } else {
          ring(s1, hi);
          for (int e = 0; e < 4; e++) { Vec3 q[4] = {lo[e], lo[(e + 1) % 4], hi[(e + 1) % 4], hi[e]}; r3d_.poly(q, 4, col); }
          std::copy(hi, hi + 4, lo);
        }
      }
    }
}

OppPose HdView::ghostFromPose(const Pose &p) const {
  // même convention que la caméra : avant horizontal (sin lacet, cos lacet), droite (cos lacet, -sin lacet)
  OppPose o;
  double sy = std::sin(p.yaw), cy = std::cos(p.yaw);
  double pitch = params.pitchSign * p.pitch, roll = params.rollSign * p.roll;
  double cp = std::cos(pitch), sp = std::sin(pitch), cr = std::cos(roll), sr = std::sin(roll);
  o.fwd = {sy * cp, sp, cy * cp};
  o.right = {cy * cr, -sr, -sy * cr};
  o.x = p.x; o.z = p.z;
  o.yRaw = p.y * 2;   // la caméra utilise p.y × hScale / 0,5 : hauteur brute = 2 × p.y
  o.valid = true;
  return o;
}

OppPose HdView::opponentAt(double t) const {
  if (snaps_.empty()) return {};
  if (t <= snaps_.front().t) return snaps_.front().opp;
  for (size_t i = 0; i + 1 < snaps_.size(); i++) {
    const OppPose &a = snaps_[i].opp, &b = snaps_[i + 1].opp;
    // au-delà du dernier état : trajectoire prolongée comme celle de la voiture du joueur (poseAt),
    // sinon l'adversaire s'arrête un instant pendant que la caméra avance (tremblement avant-arrière)
    const bool last = i + 2 == snaps_.size();
    if (t >= snaps_[i + 1].t && !last) continue;
    if (!a.valid || !b.valid) return b.valid ? b : a;
    double k = std::min((t - snaps_[i].t) / (snaps_[i + 1].t - snaps_[i].t), 1.6);
    if (std::fabs(b.x - a.x) + std::fabs(b.z - a.z) > 3000) return k < 0.5 ? a : b;
    auto lv = [&](const Vec3 &p, const Vec3 &q) {
      Vec3 v{p.x + (q.x - p.x) * k, p.y + (q.y - p.y) * k, p.z + (q.z - p.z) * k};
      double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
      return l > 1e-9 ? Vec3{v.x / l, v.y / l, v.z / l} : q;
    };
    OppPose o;
    o.valid = true;
    o.x = a.x + (b.x - a.x) * k; o.z = a.z + (b.z - a.z) * k; o.yRaw = a.yRaw + (b.yRaw - a.yRaw) * k;
    o.right = lv(a.right, b.right); o.fwd = lv(a.fwd, b.fwd);
    return o;
  }
  return snaps_.back().opp;
}

// voiture adverse en polygones : châssis, nez, arceau, moteur et 4 roues (couleurs de la palette du jeu)
void HdView::addCar(const OppPose &o, double hs, const Machine &m, bool closed) {
  const Vec3 r = o.right, f = o.fwd;
  Vec3 u{f.y * r.z - f.z * r.y, f.z * r.x - f.x * r.z, f.x * r.y - f.y * r.x};   // haut = avant × droite
  if (u.y < 0) u = {-u.x, -u.y, -u.z};
  const double base = o.yRaw * hs;
  const double K = 0.55;   // échelle calée sur la voiture d'origine (≈ 22 pixels de large à 1450 unités)
  auto W = [&](double x, double y, double z) {   // repère voiture -> monde
    x *= K; y *= K; z *= K;
    return Vec3{o.x + r.x * x + u.x * y + f.x * z, base + r.y * x + u.y * y + f.y * z, o.z + r.z * x + u.z * y + f.z * z};
  };
  // caisse (châssis, cabine) : abaissée de la compression des suspensions, roues posées
  auto WB = [&](double x, double y, double z) { return W(x, y - o.squat, z); };
  auto pal = [&](int i) { return palOf(m, i); };
  const uint32_t red = pal(10), redLight = pal(11), pink = pal(12), black = pal(0), grey = pal(14), dark = pal(9);
  // boîte : 6 faces, couleurs dessus / côtés / avant-arrière
  auto box = [&](double x0, double x1, double y0, double y1, double z0, double z1, uint32_t top, uint32_t side, uint32_t end) {
    Vec3 c[8] = {WB(x0, y0, z0), WB(x1, y0, z0), WB(x1, y0, z1), WB(x0, y0, z1), WB(x0, y1, z0), WB(x1, y1, z0), WB(x1, y1, z1), WB(x0, y1, z1)};
    Vec3 q[6][4] = {{c[4], c[5], c[6], c[7]}, {c[0], c[3], c[7], c[4]}, {c[1], c[5], c[6], c[2]},
                    {c[0], c[4], c[5], c[1]}, {c[3], c[2], c[6], c[7]}, {c[0], c[1], c[2], c[3]}};
    uint32_t col[6] = {top, side, side, end, end, black};
    for (int k = 0; k < 6; k++) r3d_.poly(q[k], 4, col[k]);
  };
  const bool hd = params.highDetail;
  // roue : prisme d'axe latéral (octogonal comme l'original, rond et texturé en détails élevés)
  auto wheel = [&](double xc, double zc, double rad, double wid) {
    const int N = hd ? 28 : 8;
    Vec3 a[32], b[32];
    for (int k = 0; k < N; k++) {
      double ang = (k + 0.5) * 2 * 3.14159265 / N, yy = rad + std::sin(ang) * rad, zz = zc + std::cos(ang) * rad;
      a[k] = W(xc - wid / 2, yy, zz); b[k] = W(xc + wid / 2, yy, zz);
    }
    // rotation : angle = distance parcourue / rayon ; le haut de la roue avance
    // oppRoll_ : angle affiché d'une roue arrière (rayon 25) ; les roues avant, plus petites, tournent plus vite
    const double phi = oppRoll_ * 25 / rad, cp = std::cos(phi), sp = std::sin(phi);
    TexInfo tire; tire.kind = TEX_TIRE; tire.o = W(xc, rad, zc); tire.r = rad * K;
    tire.u = {f.x * cp - u.x * sp, f.y * cp - u.y * sp, f.z * cp - u.z * sp};
    tire.v = {f.x * sp + u.x * cp, f.y * sp + u.y * cp, f.z * sp + u.z * cp};
    // flou de mouvement : angle parcouru pendant l'image (le motif est moyenné sur cet angle)
    tire.blur = 0.5 * oppRollStep_ * 25 / rad; tire.contrast = oppRollContrast_;   // obturateur à 180°
    for (int k = 0; k < N; k++) {
      Vec3 q[4] = {a[k], a[(k + 1) % N], b[(k + 1) % N], b[k]};
      if (hd) r3d_.polyTex(q, 4, black, tire); else r3d_.poly(q, 4, black);
    }
    if (hd) {   // flancs : pneu, jante et moyeu
      TexInfo rim = tire; rim.kind = TEX_RIM;
      rim.o = W(xc - wid / 2, rad, zc); r3d_.polyTex(a, N, black, rim);
      rim.o = W(xc + wid / 2, rad, zc); r3d_.polyTex(b, N, black, rim);
    } else {
      r3d_.poly(a, N, black);   // roues noires, comme l'original
      r3d_.poly(b, N, black);
    }
  };
  // face peinte (détails élevés) : repère local o + s·ax + w·ay, étendue [s0,s1]×[w0,w1] en unités voiture
  auto paint = [&](const Vec3 *q, int n, uint32_t col, Vec3 ax, Vec3 ay, double s0, double s1, double w0, double w1) {
    if (!hd) { r3d_.poly(q, n, col); return; }
    TexInfo t; t.kind = TEX_PAINT; t.o = WB(0, 0, 0); t.u = ax; t.v = ay;
    t.s0 = s0 * K; t.s1 = s1 * K; t.w0 = w0 * K; t.w1 = w1 * K;
    r3d_.polyTex(q, n, col, t);
  };
  // proportions mesurées sur la voiture d'origine vue de derrière : roues carrées aussi larges que
  // hautes, cabine aussi large que deux roues et deux fois plus haute qu'elles, dont le toit (rose)
  // descend vers l'avant
  wheel(-69, -85, 25, 50); wheel(69, -85, 25, 50);
  wheel(-66, 105, 23, 44); wheel(66, 105, 23, 44);
  box(-44, 44, 12, 28, -110, 140, black, black, black);        // châssis sous la cabine
  {   // cabine en coin : arrière haut en trapèze (plus étroit en haut et incliné vers l'avant), avant bas
    const double x0 = -44, x1 = 44, xt = 37, yb = 28, zr = -120, zrt = -95, zf = 150, yr = 99, yf = 45;
    Vec3 rb0 = WB(x0, yb, zr), rb1 = WB(x1, yb, zr), rt0 = WB(-xt, yr, zrt), rt1 = WB(xt, yr, zrt);
    Vec3 fb0 = WB(x0, yb, zf), fb1 = WB(x1, yb, zf), ft0 = WB(-xt, yf, zf), ft1 = WB(xt, yf, zf);
    Vec3 rear[4] = {rb0, rb1, rt1, rt0}, front[4] = {fb0, ft0, ft1, fb1}, top[4] = {rt0, rt1, ft1, ft0};
    Vec3 left[4] = {rb0, rt0, ft0, fb0}, right[4] = {rb1, fb1, ft1, rt1}, bottom[4] = {rb0, fb0, fb1, rb1};
    paint(rear, 4, red, r, u, x0, x1, yb, yr); r3d_.poly(front, 4, red);
    if (!hd) paint(top, 4, pink, r, f, x0, x1, zrt, zf);
    else {   // détails élevés : toit rose à l'arrière, pare-brise, compartiment moteur à l'avant (sous les flammes)
      auto slope = [&](double x, double z) { return WB(x, yr + (yf - yr) * (z - zrt) / (zf - zrt), z); };
      const double zg0 = -50, zg1 = 46;   // pare-brise ; moteur de zg1 à l'avant (échappements z 62 à 128)
      Vec3 roof[4] = {rt0, rt1, slope(xt, zg0), slope(-xt, zg0)};
      Vec3 glass[4] = {slope(-xt, zg0), slope(xt, zg0), slope(xt, zg1), slope(-xt, zg1)};
      Vec3 eng[4] = {slope(-xt, zg1), slope(xt, zg1), ft1, ft0};
      paint(roof, 4, pink, r, f, x0, x1, zrt, zg0);
      TexInfo tg; tg.kind = TEX_GLASS; tg.o = WB(0, 0, 0); tg.u = r; tg.v = f; tg.r = K;
      tg.s0 = -xt * K; tg.s1 = xt * K; tg.w0 = zg0 * K; tg.w1 = zg1 * K;
      r3d_.polyTex(glass, 4, pink, tg);
      TexInfo te = tg; te.kind = TEX_ENGINE; te.w0 = zg1 * K; te.w1 = zf * K;
      r3d_.polyTex(eng, 4, 0xff26262au, te);
    }
    // affichage d'origine : seul le flanc droit (rose) est dessiné, jamais le gauche, comme l'original
    // (sauf voitures des autres joueurs : carrosserie fermée). Détails élevés : les deux flancs, toujours,
    // avec une vitre latérale de chaque côté (on ne voit plus le moteur ni le pare-brise à travers)
    paint(right, 4, pink, f, u, zr, zf, yb, yr); r3d_.poly(bottom, 4, black);
    if (closed || hd) paint(left, 4, pink, f, u, zr, zf, yb, yr);
    if (hd) {
      // point du flanc : s de l'arrière (0) à l'avant (1), t du bas (0) au haut (1) ; side = -1 gauche, +1 droite
      auto onSide = [&](double side, double sp, double tp) {
        const double zb = zr + (zf - zr) * sp, zt = zrt + (zf - zrt) * sp, yt = yr + (yf - yr) * sp;
        const double x = side * (x1 + (xt - x1) * tp) + side * 0.8;   // un peu en avant du flanc
        return std::array<double, 3>{x, yb + (yt - yb) * tp, zb + (zt - zb) * tp};
      };
      const double S0 = 0.27, S1 = 0.60, T0 = 0.52, T1 = 0.88;   // vitre : milieu de la cabine, partie haute
      for (double side : {-1.0, 1.0}) {
        std::array<double, 3> c[4] = {onSide(side, S0, T0), onSide(side, S1, T0), onSide(side, S1, T1), onSide(side, S0, T1)};
        if (side < 0) std::swap(c[1], c[3]);   // même sens de rotation que le flanc
        Vec3 win[4];
        double zmin = 1e9, zmax = -1e9, ymin = 1e9, ymax = -1e9;
        for (int k = 0; k < 4; k++) {
          win[k] = WB(c[k][0], c[k][1], c[k][2]);
          zmin = std::min(zmin, c[k][2]); zmax = std::max(zmax, c[k][2]); ymin = std::min(ymin, c[k][1]); ymax = std::max(ymax, c[k][1]);
        }
        // vitre teintée avec le casque du pilote derrière (pilote vers z = -34 dans la voiture)
        TexInfo ts; ts.kind = TEX_GLASS; ts.o = WB(0, 0, -34); ts.u = f; ts.v = u; ts.r = K;
        ts.s0 = (zmin + 34) * K; ts.s1 = (zmax + 34) * K; ts.w0 = ymin * K; ts.w1 = ymax * K;
        r3d_.polyTex(win, 4, pink, ts);
      }
    }
  }
  if (params.ultra) {
    // Ultra : aileron arrière sur deux montants, arceau chromé sur le toit, bande bleue et pastilles
    // blanches sur les flancs, deux pots d'échappement chromés à l'arrière
    const uint32_t chrome = 0xffc8ccd2u, wingC = 0xff1c1e22u, stripe = 0xff2456b8u, disc = 0xfff2f2f2u;
    box(-26, -22, 66, 126, -110, -104, chrome, chrome, chrome);   // montants de l'aileron, fixés sur l'arrière de la cabine
    box(22, 26, 66, 126, -110, -104, chrome, chrome, chrome);
    box(-56, 56, 126, 132, -130, -100, wingC, wingC, wingC);        // aile
    box(-58, -55, 114, 138, -132, -98, stripe, stripe, stripe);     // dérives
    box(55, 58, 114, 138, -132, -98, stripe, stripe, stripe);
    for (int sg = -1; sg <= 1; sg += 2) box(sg * 20 - 6, sg * 20 + 6, 18, 28, -128, -110, 0xff3a3a3eu, chrome, 0xff0c0c0cu);   // échappements
    // flancs : bande bleue en bas, pastille blanche avec un cercle bleu au milieu
    const double zr = -120, zf = 150, yb = 28;
    for (double side : {-1.0, 1.0}) {
      const double x = side * 45.2;
      Vec3 band[4] = {WB(x, yb + 6, zr + 4), WB(x, yb + 6, zf - 4), WB(x, yb + 16, zf - 4), WB(x, yb + 16, zr + 4)};
      if (side > 0) { std::swap(band[1], band[3]); }
      r3d_.poly(band, 4, stripe);
      const double cz = 10, cy = 46;
      Vec3 dsk[12], inner[12];
      for (int k = 0; k < 12; k++) {
        const double a = (side > 0 ? -1 : 1) * k * 2 * 3.14159265 / 12;
        dsk[k] = WB(x + side * 0.4, cy + std::sin(a) * 13, cz + std::cos(a) * 13);
        inner[k] = WB(x + side * 0.8, cy + std::sin(a) * 7, cz + std::cos(a) * 7);
      }
      r3d_.poly(dsk, 12, disc);
      r3d_.poly(inner, 12, stripe);
    }
  }
  (void)dark; (void)grey;
}

// ------------------------------------------------------------------ décor autour du circuit
void HdView::drawScenery(const Camera &c, int track, double hs) {
  auto it = scenery_.find(track & 7);
  if (it == scenery_.end()) it = scenery_.emplace(track & 7, buildScenery(tracks_[track & 7], params.density)).first;
  const double gy = GROUND_RAW * hs;
  const double fwx = std::sin(c.yaw), fwz = std::cos(c.yaw);
  const double Lx = 0.5, Ly = 0.7, Lz = 0.55, Ll = std::sqrt(Lx * Lx + Ly * Ly + Lz * Lz);   // lumière (côté du soleil)
  auto lit = [&](uint32_t col, const Vec3 &nrm) {
    const double nl = std::sqrt(nrm.x * nrm.x + nrm.y * nrm.y + nrm.z * nrm.z);
    const double d = nl > 1e-9 ? (nrm.x * Lx + nrm.y * Ly + nrm.z * Lz) / (nl * Ll) : 0;
    return shadeARGB(col, 0.58 + 0.5 * std::max(0.0, d));
  };
  auto normal = [](const Vec3 *p, int n) {
    Vec3 r{0, 0, 0};
    for (int i = 0; i < n; i++) {
      const Vec3 &a = p[i], &b = p[(i + 1) % n];
      r.x += (a.y - b.y) * (a.z + b.z); r.y += (a.z - b.z) * (a.x + b.x); r.z += (a.x - b.x) * (a.y + b.y);
    }
    return r;
  };
  // face vue de devant seulement (sommets dans le sens qui donne une normale vers l'extérieur)
  auto face = [&](const Vec3 *p, int n, uint32_t col, const TexInfo *tex = nullptr) {
    Vec3 nr = normal(p, n);
    if (nr.x * (c.pos.x - p[0].x) + nr.y * (c.pos.y - p[0].y) + nr.z * (c.pos.z - p[0].z) <= 0) return;
    if (tex) r3d_.polyTex(p, n, lit(col, nr), *tex);
    else r3d_.poly(p, n, lit(col, nr));
  };
  // pavé orienté : centre du bas (x, z), axes horizontaux a (longueur) et b (profondeur), hauteurs y0..y1
  auto box = [&](double x, double z, double ax, double az, double hl, double hd, double y0, double y1, uint32_t col) {
    const double bx = -az, bz = ax;
    Vec3 q[8];
    for (int i = 0; i < 8; i++) {
      const double sa = (i & 1) ? hl : -hl, sb = (i & 2) ? hd : -hd;
      q[i] = {x + ax * sa + bx * sb, (i & 4) ? y1 : y0, z + az * sa + bz * sb};
    }
    const int F[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
    for (auto &fc : F) { Vec3 p[4] = {q[fc[0]], q[fc[1]], q[fc[2]], q[fc[3]]}; face(p, 4, col); }
  };
  for (const SceneObj &o : it->second) {
    const double dx = o.x - c.pos.x, dz = o.z - c.pos.z, dist = std::hypot(dx, dz);
    const double rad = o.kind == SCENE_STAND ? 1100 : o.kind == SCENE_BOARD ? 400 : o.kind == SCENE_CAR ? 160 : 260 * o.size;
    if (dist > (o.kind == SCENE_CAR ? 22000 : 42000)) continue;
    const double along = dx * fwx + dz * fwz, side = std::fabs(dx * fwz - dz * fwx);
    if (along < -rad || side > along * 1.9 + rad * 1.5) continue;   // derrière la caméra ou hors du champ
    const uint32_t sd = o.seed;
#ifdef __EMSCRIPTEN__
    constexpr double HDCAR_DIST = 4500;
#else
    constexpr double HDCAR_DIST = 8000;
#endif
    if (o.kind == SCENE_CAR) {   // voiture garée : caisse, habitacle vitré, 4 roues, ombre
      static const uint32_t BODY[8] = {0xffc0262au, 0xff2050b0u, 0xffe8e8e4u, 0xffe0b020u, 0xff2a7a3cu, 0xffa8acb0u, 0xff26282cu, 0xffd86018u};
      const double k = o.size, hx = o.fx, hz = o.fz, sx = hz, sz = -hx;   // avant, côté
      const uint32_t body = BODY[sd % 8], glass = 0xff34404cu;
      const double L = 190 * k, Wd = 86 * k;
      if (params.shadows && dist < 12000) {
        Vec3 sh[4];
        const double l2 = L * 0.55, w2 = Wd * 0.62;
        for (int i = 0; i < 4; i++) {
          const double a = (i == 0 || i == 3) ? l2 : -l2, b = (i < 2) ? w2 : -w2;
          sh[i] = {o.x + hx * a + sx * b + 18 * k, gy + 1.5, o.z + hz * a + sz * b + 14 * k};
        }
        r3d_.polyAlpha(sh, 4, 0xff000000u, 0.3f);
      }
      if (dist < 14000 && !(params.ultra && Renderer3D::gpu() && dist < HDCAR_DIST))
        for (int i = 0; i < 4; i++) {   // roues
          const double a = (i & 1 ? 1 : -1) * L * 0.32, b = (i & 2 ? 1 : -1) * Wd * 0.44;
          box(o.x + hx * a + sx * b, o.z + hz * a + sz * b, hx, hz, 17 * k, 9 * k, gy, gy + 34 * k, 0xff141414u);
        }
      // tronc de pyramide : bas (hl0, hd0) centré en d0 le long de la voiture, haut (hl1, hd1) en d1
      auto prism = [&](double d0, double hl0, double hd0, double d1, double hl1, double hd1, double y0, double y1, uint32_t side, uint32_t top) {
        Vec3 q[8];
        for (int i = 0; i < 8; i++) {
          const bool up = i & 4;
          const double d = up ? d1 : d0, hl = up ? hl1 : hl0, hd = up ? hd1 : hd0;
          const double sa = d + ((i & 1) ? hl : -hl), sb = (i & 2) ? hd : -hd;
          q[i] = {o.x + hx * sa - hz * sb, up ? y1 : y0, o.z + hz * sa + hx * sb};
        }
        const int F[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
        for (int f = 0; f < 6; f++) { Vec3 pp[4] = {q[F[f][0]], q[F[f][1]], q[F[f][2]], q[F[f][3]]}; face(pp, 4, f == 1 ? top : side); }
      };
#ifdef __EMSCRIPTEN__
      const bool hdCar = params.ultra && Renderer3D::gpu() && dist < HDCAR_DIST;
#else
      const bool hdCar = params.ultra && Renderer3D::gpu() && dist < HDCAR_DIST;
#endif
      if (hdCar) {   // Ultra de près : voiture détaillée (modèle maison)
        auto W = [&](double a, double b, double y) { return Vec3{o.x + hx * a - hz * b, y, o.z + hz * a + hx * b}; };   // a : vers l'avant, b : côté
        auto F = [&](Vec3 *q, int n, uint32_t col) { face(q, n, col); };
        const double yS = gy + 13 * k, yB = gy + 44 * k, yW = gy + 50 * k, yR = gy + 80 * k;
        const double aF = L / 2, aR = -L / 2, hb = Wd / 2;
        // caisse basse : profil en 6 points (pare-chocs arrondis, capot plongeant)
        struct PP { double a, y; };
        const PP prof[8] = {{aR + 2 * k, yS}, {aF - 2 * k, yS}, {aF, yS + 14 * k}, {aF - 4 * k, yB - 6 * k}, {aF - 46 * k, yB},
                            {aR + 24 * k, yB + 2 * k}, {aR + 2 * k, yB - 2 * k}, {aR, yS + 14 * k}};
        for (int i = 0; i < 8; i++) {   // panneaux qui font le tour du profil
          const PP &p0 = prof[i], &p1 = prof[(i + 1) % 8];
          const double ny = p1.a - p0.a, na = -(p1.y - p0.y);   // normale du segment dans le plan (a, y)
          const double lit = std::clamp(0.82 + 0.25 * (ny / std::max(1e-6, std::hypot(na, ny))), 0.7, 1.12);
          Vec3 q[4] = {W(p0.a, -hb + 3 * k, p0.y), W(p1.a, -hb + 3 * k, p1.y), W(p1.a, hb - 3 * k, p1.y), W(p0.a, hb - 3 * k, p0.y)};
          F(q, 4, shadeARGB(body, lit));
        }
        for (int sg = -1; sg <= 1; sg += 2) {   // flancs : polygone du profil, légèrement rentré en haut
          Vec3 q[8];
          for (int i = 0; i < 8; i++) q[i] = W(prof[i].a, sg * (prof[i].y > yS + 20 * k ? hb - 3 * k : hb), prof[i].y);
          if (sg < 0) std::reverse(q, q + 8);
          F(q, 8, shadeARGB(body, 0.9));
          // baguette de bas de caisse et passages de roues sombres
          Vec3 r[4] = {W(aR + 20 * k, sg * (hb + 0.5), yS + 2 * k), W(aF - 20 * k, sg * (hb + 0.5), yS + 2 * k), W(aF - 20 * k, sg * (hb + 0.5), yS + 7 * k), W(aR + 20 * k, sg * (hb + 0.5), yS + 7 * k)};
          if (sg < 0) std::reverse(r, r + 4);
          F(r, 4, 0xff26282au);
        }
        // habitacle : pare-brise incliné, lunette, vitres latérales, toit ; montants couleur caisse
        const double wf0 = aF - 46 * k, wf1 = aF - 80 * k, wr1 = aR + 46 * k, wr0 = aR + 24 * k, hc = hb - 7 * k, hr = hb - 11 * k;
        { Vec3 q[4] = {W(wf0, -hc, yB), W(wf0, hc, yB), W(wf1, hr, yR), W(wf1, -hr, yR)}; F(q, 4, 0xff3c4a58u); }   // pare-brise
        { Vec3 q[4] = {W(wr0, hc, yB + 2 * k), W(wr0, -hc, yB + 2 * k), W(wr1, -hr, yR), W(wr1, hr, yR)}; F(q, 4, 0xff34404cu); }   // lunette
        { Vec3 q[4] = {W(wf1, -hr, yR), W(wf1, hr, yR), W(wr1, hr, yR), W(wr1, -hr, yR)}; std::reverse(q, q + 4); F(q, 4, shadeARGB(body, 1.1)); }   // toit
        for (int sg = -1; sg <= 1; sg += 2) {
          Vec3 q[4] = {W(wr0, sg * hc, yB + 2 * k), W(wf0, sg * hc, yB), W(wf1, sg * hr, yR), W(wr1, sg * hr, yR)};
          if (sg < 0) std::reverse(q, q + 4);
          F(q, 4, 0xff2c3640u);   // vitres latérales
          const double am = (wf0 + wr0) * 0.5 - 4 * k, amT = (wf1 + wr1) * 0.5;   // montant central
          Vec3 bp[4] = {W(am - 3 * k, sg * (hc + 0.6), yB + 1 * k), W(am + 3 * k, sg * (hc + 0.6), yB + 1 * k), W(amT + 3 * k, sg * (hr + 0.6), yR), W(amT - 3 * k, sg * (hr + 0.6), yR)};
          if (sg < 0) std::reverse(bp, bp + 4);
          F(bp, 4, shadeARGB(body, 0.85));
          // rétroviseur
          const Vec3 m = W(wf0 - 4 * k, sg * (hb + 5 * k), yB + 6 * k);
          box(m.x, m.z, hx, hz, 4 * k, 5 * k, m.y - 4 * k, m.y + 4 * k, shadeARGB(body, 0.8));
        }
        // calandre, pare-chocs, plaques
        { Vec3 q[4] = {W(aF + 0.6, hb * 0.5, yS + 16 * k), W(aF + 0.6, -hb * 0.5, yS + 16 * k), W(aF - 2 * k, -hb * 0.5, yS + 24 * k), W(aF - 2 * k, hb * 0.5, yS + 24 * k)}; F(q, 4, 0xff1c1e22u); }
        for (int sg = -1; sg <= 1; sg += 2) {
          const double ab = sg > 0 ? aF + 1 : aR - 1;
          const Vec3 b = W(ab, 0, 0); box(b.x, b.z, hx, hz, 3 * k, hb - 2 * k, yS - 1 * k, yS + 7 * k, 0xff2a2c30u);
          Vec3 pl[4] = {W(ab + sg * 3.5 * k, hb * 0.28, yS + 8 * k), W(ab + sg * 3.5 * k, -hb * 0.28, yS + 8 * k), W(ab + sg * 3.5 * k, -hb * 0.28, yS + 15 * k), W(ab + sg * 3.5 * k, hb * 0.28, yS + 15 * k)};
          if (sg < 0) std::reverse(pl, pl + 4);
          F(pl, 4, sg > 0 ? 0xfff0f0ecu : 0xfff0d040u);
        }
        // roues rondes : pneu (10 facettes), flanc, jante claire
        for (int i = 0; i < 4; i++) {
          const double wa = (i & 1 ? 1 : -1) * L * 0.31, sg = (i & 2) ? 1 : -1, rw = 17 * k, yc = gy + rw;
          const double b0 = sg * (hb - 9 * k), b1 = sg * (hb + 1 * k);
          Vec3 ro[10], ri[10];
          for (int e = 0; e < 10; e++) { const double t = e * 2 * PI / 10; ro[e] = W(wa + std::cos(t) * rw, b1, yc + std::sin(t) * rw); ri[e] = W(wa + std::cos(t) * rw, b0, yc + std::sin(t) * rw); }
          for (int e = 0; e < 10; e++) { Vec3 q[4] = {ri[e], ro[e], ro[(e + 1) % 10], ri[(e + 1) % 10]}; if (sg < 0) std::reverse(q, q + 4); F(q, 4, 0xff18181au); }
          Vec3 fl[10]; for (int e = 0; e < 10; e++) fl[e] = sg > 0 ? ro[e] : ro[9 - e];
          F(fl, 10, 0xff202022u);
          Vec3 jr[8];
          for (int e = 0; e < 8; e++) { const double t = e * 2 * PI / 8; jr[sg > 0 ? e : 7 - e] = W(wa + std::cos(t) * rw * 0.6, b1 + sg * 0.8, yc + std::sin(t) * rw * 0.6); }
          F(jr, 8, 0xffb8bcc2u);
        }
        // phares et feux
        for (int sg = -1; sg <= 1; sg += 2)
          for (int e = -1; e <= 1; e += 2) {
            const double a = sg > 0 ? aF + 0.8 : aR - 0.8;
            Vec3 lq[4] = {W(a, e * hb * 0.55 - 7 * k, yS + 17 * k), W(a, e * hb * 0.55 + 7 * k, yS + 17 * k), W(a - sg * 2 * k, e * hb * 0.55 + 7 * k, yS + 24 * k), W(a - sg * 2 * k, e * hb * 0.55 - 7 * k, yS + 24 * k)};
            if (e * sg < 0) std::reverse(lq, lq + 4);
            Vec3 nr = normal(lq, 4);
            if (nr.x * hx * sg + nr.z * hz * sg < 0) std::reverse(lq, lq + 4);
            F(lq, 4, sg > 0 ? 0xfff4f0d8u : 0xffc01818u);
          }
        continue;
      }
      prism(0, L / 2, Wd / 2, 0, L / 2 - 4 * k, Wd / 2 - 2 * k, gy + 14 * k, gy + 46 * k, body, body);   // caisse
      prism(-L * 0.06, L * 0.27, Wd * 0.45, -L * 0.1, L * 0.17, Wd * 0.4, gy + 46 * k, gy + 82 * k, glass, body);   // habitacle vitré, toit
      if (dist < 9000)
        for (int sgn = -1; sgn <= 1; sgn += 2) {   // phares (avant) et feux (arrière)
          for (int e = -1; e <= 1; e += 2) {
            const double a = sgn * (L / 2 + 0.5), b = e * Wd * 0.33, w = Wd * 0.1;
            const double px = o.x + hx * a - hz * b, pz = o.z + hz * a + hx * b;
            Vec3 lq[4] = {{px - hz * w, gy + 32 * k, pz + hx * w}, {px + hz * w, gy + 32 * k, pz - hx * w},
                          {px + hz * w, gy + 41 * k, pz - hx * w}, {px - hz * w, gy + 41 * k, pz + hx * w}};
            if (sgn < 0) { std::swap(lq[0], lq[1]); std::swap(lq[2], lq[3]); }
            face(lq, 4, sgn > 0 ? 0xfff4f0d8u : 0xffc01818u);
          }
        }
      continue;
    }
    if (o.kind == SCENE_PINE || o.kind == SCENE_TREE) {
      const double k = o.size;
      static const uint32_t GREENS[4] = {0xff2f6a2cu, 0xff3a7a30u, 0xff2a5c34u, 0xff4a8236u};
      const uint32_t leaf = GREENS[sd % 4], trunk = 0xff5a3e26u;
      const bool farLod = dist > 15000;
#ifdef __EMSCRIPTEN__
      const bool hdTree = params.ultra && Renderer3D::gpu() && dist < 6000;    // navigateur : moins loin (fluidité)
#else
      const bool hdTree = params.ultra && Renderer3D::gpu() && dist < 10000;
#endif
      if (dist < 9000 && params.shadows) {   // ombre au pied
        Vec3 sh[8];
        for (int i = 0; i < 8; i++) { double a = i * 0.785398; sh[i] = {o.x + std::cos(a) * 125 * k + 40 * k, gy + 1.5, o.z + std::sin(a) * 125 * k + 30 * k}; }
        r3d_.polyAlpha(sh, 8, 0xff000000u, 0.28f);
      }
      if (!farLod && !hdTree) box(o.x, o.z, 1, 0, 9 * k, 9 * k, gy, gy + (o.kind == SCENE_PINE ? 70 : 115) * k, trunk);
      const int N = farLod ? 5 : 7;
      auto ring = [&](double y, double r, Vec3 *v, double rot) {
        for (int i = 0; i < N; i++) { double a = rot + i * 6.2831853 / N; v[i] = {o.x + std::cos(a) * r, y, o.z + std::sin(a) * r}; }
      };
      const double rot = (sd >> 8) % 100 * 0.06;
      if (hdTree) {   // Ultra, de près : arbre détaillé (modèle maison)
        uint32_t hs = sd * 2654435761u + 12345u;
        auto rnd = [&]() { hs ^= hs << 13; hs ^= hs >> 17; hs ^= hs << 5; return (hs & 0xffffff) / 16777215.0; };
        // face orientée vers l'extérieur d'un point de référence (ordre des sommets corrigé si besoin)
        auto outFace = [&](Vec3 *p, int n, uint32_t col, const Vec3 &ref) {
          Vec3 nr = normal(p, n), m{0, 0, 0};
          for (int i = 0; i < n; i++) { m.x += p[i].x / n; m.y += p[i].y / n; m.z += p[i].z / n; }
          if (nr.x * (m.x - ref.x) + nr.y * (m.y - ref.y) + nr.z * (m.z - ref.z) < 0) std::reverse(p, p + n);
          face(p, n, col);
        };
        // cylindre effilé entre deux points (tronc, branches)
        auto limb = [&](Vec3 a, Vec3 b, double ra, double rb, int sides, uint32_t col) {
          Vec3 d{b.x - a.x, b.y - a.y, b.z - a.z};
          const double dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z); d.x /= dl; d.y /= dl; d.z /= dl;
          Vec3 u = std::fabs(d.y) < 0.9 ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
          Vec3 e1{d.y * u.z - d.z * u.y, d.z * u.x - d.x * u.z, d.x * u.y - d.y * u.x};
          double l1 = std::sqrt(e1.x * e1.x + e1.y * e1.y + e1.z * e1.z); e1.x /= l1; e1.y /= l1; e1.z /= l1;
          Vec3 e2{d.y * e1.z - d.z * e1.y, d.z * e1.x - d.x * e1.z, d.x * e1.y - d.y * e1.x};
          Vec3 A[8], B[8];
          for (int i = 0; i < sides; i++) {
            const double t = i * 6.2831853 / sides, cs = std::cos(t), sn = std::sin(t);
            A[i] = {a.x + (e1.x * cs + e2.x * sn) * ra, a.y + (e1.y * cs + e2.y * sn) * ra, a.z + (e1.z * cs + e2.z * sn) * ra};
            B[i] = {b.x + (e1.x * cs + e2.x * sn) * rb, b.y + (e1.y * cs + e2.y * sn) * rb, b.z + (e1.z * cs + e2.z * sn) * rb};
          }
          const Vec3 mid{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
          for (int i = 0; i < sides; i++) { const int j = (i + 1) % sides; Vec3 q[4] = {A[i], A[j], B[j], B[i]}; outFace(q, 4, shadeARGB(col, 0.85 + 0.2 * (i & 1)), mid); }
        };
        // touffe de feuillage : boule irrégulière (6 méridiens, 4 parallèles, rayon bosselé)
        auto clump = [&](Vec3 c0, double r, uint32_t col) {
          Vec3 v[3][6];
          const double lat[3] = {-0.55, 0.15, 0.75};
          for (int a = 0; a < 3; a++)
            for (int i = 0; i < 6; i++) {
              const double t = i * 1.0471976 + a * 0.5 + rot, rr = r * (0.78 + 0.4 * rnd());
              const double cl = std::cos(lat[a]);
              v[a][i] = {c0.x + std::cos(t) * cl * rr, c0.y + std::sin(lat[a]) * rr * 0.85, c0.z + std::sin(t) * cl * rr};
            }
          const Vec3 bot{c0.x, c0.y - r * 0.8, c0.z}, top{c0.x + (rnd() - 0.5) * r * 0.3, c0.y + r * (0.85 + 0.2 * rnd()), c0.z};
          const uint32_t cb = shadeARGB(col, 0.72), cm = col, ct = shadeARGB(col, 1.12);
          for (int i = 0; i < 6; i++) {
            const int j = (i + 1) % 6;
            Vec3 f0[3] = {v[0][i], v[0][j], bot}; outFace(f0, 3, cb, c0);
            Vec3 f1[4] = {v[0][i], v[0][j], v[1][j], v[1][i]}; outFace(f1, 4, shadeARGB(col, 0.86), c0);
            Vec3 f2[4] = {v[1][i], v[1][j], v[2][j], v[2][i]}; outFace(f2, 4, cm, c0);
            Vec3 f3[3] = {v[2][i], v[2][j], top}; outFace(f3, 3, ct, c0);
          }
        };
        if (o.kind == SCENE_PINE) {   // sapin : étages de branches en étoile, pointes qui retombent
          limb({o.x, gy, o.z}, {o.x, gy + 300 * k, o.z}, 9 * k, 3 * k, 6, trunk);
          const int LV = 7;
          for (int l = 0; l < LV; l++) {
            const double f = double(l) / (LV - 1);
            const double y = gy + (55 + 235 * f) * k, R = (128 - 98 * f) * k * (0.9 + 0.2 * rnd());
            const int M = 9;
            Vec3 rim[18];
            for (int i = 0; i < 2 * M; i++) {
              const double t = rot + l * 0.37 + i * 3.14159265 / M;
              const bool tip = !(i & 1);
              const double rr = tip ? R * (0.9 + 0.2 * rnd()) : R * 0.55;
              rim[i] = {o.x + std::cos(t) * rr, y - (tip ? 0.38 : 0.12) * R, o.z + std::sin(t) * rr};
            }
            const Vec3 apex{o.x, y + 0.5 * R, o.z}, under{o.x, y - 0.05 * R, o.z};
            const uint32_t lc = shadeARGB(leaf, 0.82 + 0.25 * f);
            for (int i = 0; i < 2 * M; i++) {
              const int j = (i + 1) % (2 * M);
              Vec3 t1[3] = {rim[i], rim[j], apex}; outFace(t1, 3, shadeARGB(lc, (i & 1) ? 0.9 : 1.05), under);
              Vec3 t2[3] = {rim[i], rim[j], under}; outFace(t2, 3, shadeARGB(lc, 0.55), apex);
            }
          }
          Vec3 tipTop[3] = {{o.x - 8 * k, gy + 300 * k, o.z}, {o.x + 8 * k, gy + 300 * k, o.z}, {o.x, gy + 345 * k, o.z}};
          face(tipTop, 3, shadeARGB(leaf, 1.05));
        } else {   // feuillu : tronc effilé, branches maîtresses, houppier de touffes
          const double hTop = (185 + 30 * rnd()) * k;
          limb({o.x, gy, o.z}, {o.x, gy + hTop, o.z}, 13 * k, 7 * k, 7, trunk);
          const Vec3 crown{o.x, gy + 255 * k, o.z};
          const int NB = 4;
          for (int b = 0; b < NB; b++) {
            const double t = rot + b * 6.2831853 / NB + rnd() * 0.6, y0 = gy + (110 + 60 * rnd()) * k;
            limb({o.x, y0, o.z}, {o.x + std::cos(t) * 80 * k, y0 + 95 * k, o.z + std::sin(t) * 80 * k}, 6 * k, 3 * k, 5, trunk);
          }
          clump(crown, 108 * k, shadeARGB(leaf, 0.9));
          const int NC = 13 + int(rnd() * 3);
          for (int i = 0; i < NC; i++) {
            const double t = rot + i * 2.3999632, el = -0.6 + 1.5 * rnd();
            const double cr = std::cos(el);
            Vec3 cc{crown.x + std::cos(t) * cr * 96 * k, crown.y + std::sin(el) * 105 * k, crown.z + std::sin(t) * cr * 96 * k};
            const double lite = 0.88 + 0.28 * (std::sin(el) * 0.5 + 0.5) + 0.08 * (rnd() - 0.5);   // dessus plus éclairé
            clump(cc, (58 + 28 * rnd()) * k, shadeARGB(leaf, lite));
          }
        }
      } else if (o.kind == SCENE_PINE) {   // sapin : cônes empilés
        const double L[3][3] = {{55, 125, 160}, {150, 98, 145}, {240, 68, 140}};
        for (int l = farLod ? 1 : 0; l < 3; l++) {
          Vec3 v[8]; ring(gy + L[l][0] * k, L[l][1] * k * (farLod ? 1.25 : 1), v, rot + l * 0.4);
          const Vec3 top{o.x, gy + (L[l][0] + L[l][2]) * k, o.z};
          for (int i = 0; i < N; i++) { Vec3 t[3] = {v[(i + 1) % N], v[i], top}; face(t, 3, shadeARGB(leaf, 0.92 + 0.06 * l)); }
          if (!farLod) { Vec3 b[8]; for (int i = 0; i < N; i++) b[i] = v[i]; face(b, N, shadeARGB(leaf, 0.7)); }
        }
      } else {   // feuillu : boule à facettes
        Vec3 r0[8], r1[8], r2[8];
        ring(gy + 135 * k, 85 * k, r0, rot); ring(gy + 215 * k, 135 * k, r1, rot + 0.3); ring(gy + 305 * k, 115 * k, r2, rot);
        const Vec3 bot{o.x, gy + 105 * k, o.z}, top{o.x, gy + 375 * k, o.z};
        const uint32_t lf = shadeARGB(leaf, 1.08);
        for (int i = 0; i < N; i++) {
          const int j = (i + 1) % N;
          Vec3 a[3] = {r0[i], r0[j], bot}; face(a, 3, lf);
          Vec3 b[4] = {r0[j], r0[i], r1[i], r1[j]}; face(b, 4, lf);
          Vec3 cq[4] = {r1[j], r1[i], r2[i], r2[j]}; face(cq, 4, lf);
          Vec3 d[3] = {r2[j], r2[i], top}; face(d, 3, lf);
        }
      }
    } else if (o.kind == SCENE_BOARD) {   // panneau publicitaire sur deux poteaux, face au circuit
      static const uint32_t COLS[6] = {0xffc82020u, 0xff1f4fb8u, 0xff1d8a3au, 0xfff0b818u, 0xff202020u, 0xffe0601cu};
      const double ax = o.fz, az = -o.fx;   // le long du panneau
      const double L = o.len, y0 = gy + 85, y1 = y0 + 150;
      for (int sgn = -1; sgn <= 1; sgn += 2)
        box(o.x + ax * sgn * L * 0.36, o.z + az * sgn * L * 0.36, ax, az, 7, 7, gy, y0 + 20, 0xff8a8a8au);
      const double hx = ax * L / 2, hz = az * L / 2, bx = -o.fx * 10, bz = -o.fz * 10;
      Vec3 fr[4] = {{o.x + hx, y0, o.z + hz}, {o.x - hx, y0, o.z - hz}, {o.x - hx, y1, o.z - hz}, {o.x + hx, y1, o.z + hz}};
      TexInfo t; t.kind = TEX_BOARD; t.o = {o.x + hx, y0, o.z + hz}; t.u = {-ax, 0, -az}; t.v = {0, 1, 0};
      t.s0 = 0; t.s1 = L; t.w0 = 0; t.w1 = 150; t.r = double(sd % 1000);
      Vec3 nr = normal(fr, 4);
      if (nr.x * (c.pos.x - fr[0].x) + nr.z * (c.pos.z - fr[0].z) > 0) r3d_.polyTex(fr, 4, COLS[sd % 6], t);
      else {   // dos et tranche
        Vec3 bk[4] = {{o.x - hx + bx, y0, o.z - hz + bz}, {o.x + hx + bx, y0, o.z + hz + bz}, {o.x + hx + bx, y1, o.z + hz + bz}, {o.x - hx + bx, y1, o.z - hz + bz}};
        face(bk, 4, 0xff9a9a9au);
      }
      Vec3 tp[4] = {{o.x + hx, y1, o.z + hz}, {o.x - hx, y1, o.z - hz}, {o.x - hx + bx, y1, o.z - hz + bz}, {o.x + hx + bx, y1, o.z + hz + bz}};
      face(tp, 4, 0xffbdbdbdu);
#ifdef __EMSCRIPTEN__
      const bool hdBoard = params.ultra && Renderer3D::gpu() && dist < 11000;
#else
      const bool hdBoard = params.ultra && Renderer3D::gpu() && dist < 22000;
#endif
      if (hdBoard) {   // Ultra de près : charpente au dos, passerelle, projecteurs sur potences (modèle maison)
        const uint32_t steel = 0xff4a4f56u, metal = 0xffa2a8b0u;
        const double sF = (nr.x * o.fx + nr.z * o.fz) >= 0 ? 1.0 : -1.0;   // côté de l'affiche
        auto Q = [&](double a, double dep, double y) { return Vec3{o.x + ax * a + o.fx * dep * sF, y, o.z + az * a + o.fz * dep * sF}; };   // a : le long, dep : côté affiche
        auto bar = [&](Vec3 p0, Vec3 p1, double w, uint32_t col) {   // barre fine vue des deux côtés (deux plans croisés)
          const Vec3 q1[4] = {{p0.x, p0.y - w, p0.z}, {p1.x, p1.y - w, p1.z}, {p1.x, p1.y + w, p1.z}, {p0.x, p0.y + w, p0.z}};
          Vec3 t[4] = {q1[0], q1[1], q1[2], q1[3]}; r3d_.poly(t, 4, col);
          Vec3 t2[4] = {{p0.x - o.fx * w, p0.y, p0.z - o.fz * w}, {p1.x - o.fx * w, p1.y, p1.z - o.fz * w}, {p1.x + o.fx * w, p1.y, p1.z + o.fz * w}, {p0.x + o.fx * w, p0.y, p0.z + o.fz * w}};
          r3d_.poly(t2, 4, shadeARGB(col, 0.8));
        };
        const double db = -14;   // plan de la charpente, derrière le dos du panneau
        for (int k = 0; k < 3; k++) { const double y = y0 + 15 + k * 60; bar(Q(-L / 2 + 6, db, y), Q(L / 2 - 6, db, y), 4, steel); }   // traverses
        for (int k = 0; k < 5; k++) { const double a = -L / 2 + 10 + k * (L - 20) / 4; bar(Q(a, db, y0 + 4), Q(a, db, y1 - 4), 3, steel); }   // montants
        // passerelle d'entretien devant le bas du panneau, avec garde-corps
        const double yw = y0 - 6;
        { Vec3 q[4] = {Q(-L / 2, 0, yw), Q(L / 2, 0, yw), Q(L / 2, 34, yw), Q(-L / 2, 34, yw)}; r3d_.poly(q, 4, 0xff5a5f66u); }
        for (double a = -L / 2 + 4; a <= L / 2 - 4; a += 40) bar(Q(a, 32, yw), Q(a, 32, yw + 30), 1.5, metal);
        bar(Q(-L / 2, 32, yw + 30), Q(L / 2, 32, yw + 30), 1.8, metal);
        bar(Q(-L / 2, 32, yw + 15), Q(L / 2, 32, yw + 15), 1.2, metal);
        // projecteurs : potence au-dessus du panneau, tête tournée vers l'affiche
        const bool night = elevNow_ < -3;
        const int NLp = std::max(2, int(L / 180));
        for (int i = 0; i < NLp; i++) {
          const double a = -L / 2 + L * (i + 0.5) / NLp;
          bar(Q(a, -4, y1), Q(a, 70, y1 + 22), 2.2, steel);
          const Vec3 hc = Q(a, 72, y1 + 18);
          box(hc.x, hc.z, ax, az, 11, 8, hc.y - 7, hc.y + 7, 0xff2e3238u);
          Vec3 lens[4] = {Q(a - 9, 66, y1 + 10), Q(a + 9, 66, y1 + 10), Q(a + 9, 64, y1 + 24), Q(a - 9, 64, y1 + 24)};
          if (night) r3d_.setEmissive(true);
          r3d_.poly(lens, 4, night ? 0xfffff4dcu : 0xffaab2bau);
          if (night) r3d_.setEmissive(false);
        }
        if (night) r3d_.addLight(Q(0, 90, y0 + 110), 420);   // l'affiche éclairée la nuit
      }
    } else {   // tribune : gradins garnis de public, murs, toit sur poteaux
      static const uint32_t ROOF[4] = {0xffb82828u, 0xff2a4ea8u, 0xffe8e8e8u, 0xff2f7a3au};
      const double ax = o.fz, az = -o.fx;   // le long de la tribune
      const double fx = o.fx, fz = o.fz, L = o.len, hl = L / 2;
      const int R = params.ultra ? 12 : 7;   // Ultra : tribunes plus hautes (12 rangs)
      const double D = 95, RISE = 55, base = gy + 40;
      const double T = frame_ / 50.0;
      auto P = [&](double a, double depth, double y) { return Vec3{o.x + ax * a - fx * depth, y, o.z + az * a - fz * depth}; };
      static const uint32_t SEATS[4] = {0xff2456b8u, 0xffd8d8d4u, 0xffd06a1cu, 0xff2f8a46u};   // Ultra : sièges colorés
      const uint32_t concrete = params.ultra ? 0xffb4aea2u : 0xffa6a39cu, dark = params.ultra ? SEATS[sd % 4] : 0xff74716cu;
#ifdef __EMSCRIPTEN__
      const bool hdStand = params.ultra && Renderer3D::gpu() && dist < 9000;   // Ultra de près : escaliers, charpente, balustrade
#else
      const bool hdStand = params.ultra && Renderer3D::gpu() && dist < 15000;
#endif
      const int NA = !hdStand ? 0 : L > 900 ? 3 : 1;
      const double AW = 40;   // demi-largeur d'un escalier
      auto aisleAt = [&](int k) { return -hl + L * (k + 1) / (NA + 1); };
      { Vec3 q[4] = {P(-hl, 0, gy), P(hl, 0, gy), P(hl, 0, base), P(-hl, 0, base)}; face(q, 4, dark); }   // muret avant
      for (int r = 0; r < R; r++) {
        const double y = base + r * RISE, d0 = r * D, d1 = d0 + D;
        { Vec3 q[4] = {P(-hl, d0, y), P(-hl, d1, y), P(hl, d1, y), P(hl, d0, y)}; face(q, 4, concrete); }   // marche
        if (r + 1 < R) { Vec3 q[4] = {P(-hl, d1, y), P(hl, d1, y), P(hl, d1, y + RISE), P(-hl, d1, y + RISE)}; face(q, 4, dark); }
        if (dist < 26000 && params.ultra) {   // Ultra : la « ola » parcourt chaque rangée (tronçons soulevés en vague)
          const int NS = std::max(2, int(L / 240));
          for (int k = 0; k < NS; k++) {
            const double a0 = -hl + 10 + (L - 20) * k / NS, a1 = -hl + 10 + (L - 20) * (k + 1) / NS;
            const double ph = std::fmod(T * 0.6 + (sd % 7) * 0.13, 1.0) * (L + 900) - 450 - hl;   // front de vague
            const double lift = 26 * std::exp(-std::pow(((a0 + a1) * 0.5 - ph) / 260, 2));
            double s0 = a0, s1 = a1;   // escaliers : le public s'interrompt
            bool skip = false;
            for (int q = 0; q < NA; q++) {
              const double ac = aisleAt(q);
              if (s1 <= ac - AW || s0 >= ac + AW) continue;
              if (s0 >= ac - AW && s1 <= ac + AW) { skip = true; break; }
              if (s0 < ac - AW) s1 = ac - AW; else s0 = ac + AW;
            }
            if (skip || s1 - s0 < 8) continue;
            Vec3 q[4] = {P(s0, d0 + 40, y + lift), P(s1, d0 + 40, y + lift), P(s1, d0 + 40, y + 58 + lift), P(s0, d0 + 40, y + 58 + lift)};
            TexInfo t; t.kind = TEX_CROWD; t.o = P(-hl + 10, d0 + 40, y + lift); t.u = {ax, 0, az}; t.v = {0, 1, 0};
            t.r = double(r * 131 + sd % 997);
            Vec3 nr = normal(q, 4);
            if (nr.x * (c.pos.x - q[0].x) + nr.y * (c.pos.y - q[0].y) + nr.z * (c.pos.z - q[0].z) > 0) r3d_.polyTex(q, 4, 0xff8a7c74u, t);
          }
        } else if (dist < 26000) {   // rangée de spectateurs
          Vec3 q[4] = {P(-hl + 10, d0 + 40, y), P(hl - 10, d0 + 40, y), P(hl - 10, d0 + 40, y + 58), P(-hl + 10, d0 + 40, y + 58)};
          TexInfo t; t.kind = TEX_CROWD; t.o = P(-hl + 10, d0 + 40, y); t.u = {ax, 0, az}; t.v = {0, 1, 0};
          t.r = double(r * 131 + sd % 997);
          Vec3 nr = normal(q, 4);
          if (nr.x * (c.pos.x - q[0].x) + nr.y * (c.pos.y - q[0].y) + nr.z * (c.pos.z - q[0].z) > 0) r3d_.polyTex(q, 4, 0xff8a7c74u, t);
        }
      }
      const double dB = R * D, yTop = base + (R - 1) * RISE, yRoof = yTop + 190;
      { Vec3 q[4] = {P(hl, dB, gy), P(-hl, dB, gy), P(-hl, dB, yRoof), P(hl, dB, yRoof)}; face(q, 4, concrete); }   // mur du fond
      if (params.ultra) {   // Ultra : bandes de couleur au dos et sur les flancs (couleur du toit), un peu en saillie
        const uint32_t band = ROOF[sd % 4];
        const double b0 = yRoof - 120, b1 = yRoof - 60;
        { Vec3 q[4] = {P(hl, dB + 3, b0), P(-hl, dB + 3, b0), P(-hl, dB + 3, b1), P(hl, dB + 3, b1)}; face(q, 4, band); }
        { Vec3 q[4] = {P(hl, dB + 3, gy), P(-hl, dB + 3, gy), P(-hl, dB + 3, gy + 50), P(hl, dB + 3, gy + 50)}; face(q, 4, 0xff6c6860u); }
        for (int sg = -1; sg <= 1; sg += 2) {
          const double e = sg * (hl + 3);
          Vec3 q[4] = {P(e, dB * 0.55, b0 - 40), P(e, dB, b0), P(e, dB, b1), P(e, dB * 0.55, b1 - 40)};
          if (sg > 0) face(q, 4, band);
          else { Vec3 w[4] = {q[3], q[2], q[1], q[0]}; face(w, 4, band); }
        }
      }
      for (int sgn = -1; sgn <= 1; sgn += 2) {   // flancs
        Vec3 q[5] = {P(sgn * hl, 0, gy), P(sgn * hl, dB, gy), P(sgn * hl, dB, yRoof), P(sgn * hl, dB * 0.15, yTop + 40), P(sgn * hl, 0, base)};
        if (sgn > 0) face(q, 5, concrete);
        else { Vec3 w[5] = {q[4], q[3], q[2], q[1], q[0]}; face(w, 5, concrete); }
      }
      const uint32_t roof = ROOF[sd % 4];
      const double yF = yRoof - 25;   // toit légèrement incliné vers l'avant, dépassant au-dessus des premiers rangs
      { Vec3 q[4] = {P(-hl - 30, -60, yF), P(hl + 30, -60, yF), P(hl + 30, dB + 20, yRoof), P(-hl - 30, dB + 20, yRoof)}; face(q, 4, roof); }
      { Vec3 q[4] = {P(-hl - 30, -60, yF - 14), P(-hl - 30, dB + 20, yRoof - 14), P(hl + 30, dB + 20, yRoof - 14), P(hl + 30, -60, yF - 14)}; face(q, 4, shadeARGB(roof, 0.7)); }
      { Vec3 q[4] = {P(-hl - 30, -60, yF - 14), P(hl + 30, -60, yF - 14), P(hl + 30, -60, yF), P(-hl - 30, -60, yF)}; face(q, 4, 0xffe8e8e8u); }   // bandeau
      for (int i = 0; i <= 3; i++) {   // poteaux avant
        const double a = -hl + 20 + i * (L - 40) / 3;
        Vec3 pp = P(a, -40, 0);
        box(pp.x, pp.z, ax, az, 8, 8, gy, yF - 14, 0xff8e8e8eu);
      }
      if (hdStand) {
        const uint32_t metal = 0xffa4a9b0u, steel = 0xff7c838cu, stepC = 0xffc9c3b6u, roofSteel = 0xff3e434au;
        auto thin = [&](Vec3 a0, Vec3 a1, Vec3 b1, Vec3 b0, uint32_t col) { Vec3 q[4] = {a0, a1, b1, b0}; r3d_.poly(q, 4, col); };   // deux faces
        // escaliers : demi-marches en béton clair, main courante au milieu
        for (int k = 0; k < NA; k++) {
          const double ac = aisleAt(k), e0 = ac - AW, e1 = ac + AW;
          for (int r = 0; r + 1 < R; r++) {
            const double y = base + r * RISE, d0 = r * D;
            for (int h = 0; h < 2; h++) {
              const double yy = y + h * RISE * 0.5, dd = d0 + D * (0.5 + 0.5 * h);
              { Vec3 q[4] = {P(e0, dd - D * 0.5, yy + RISE * 0.5), P(e0, dd, yy + RISE * 0.5), P(e1, dd, yy + RISE * 0.5), P(e1, dd - D * 0.5, yy + RISE * 0.5)}; face(q, 4, stepC); }   // marche
              { Vec3 q[4] = {P(e0, dd - D * 0.5, yy), P(e1, dd - D * 0.5, yy), P(e1, dd - D * 0.5, yy + RISE * 0.5), P(e0, dd - D * 0.5, yy + RISE * 0.5)}; face(q, 4, shadeARGB(stepC, 0.8)); }   // contremarche
            }
            for (int sg = -1; sg <= 1; sg += 2) {   // joues de l'escalier (cachent le bout des rangs)
              const double e = ac + sg * AW;
              thin(P(e, d0, y), P(e, d0 + D, y), P(e, d0 + D, y + RISE + 6), P(e, d0, y + RISE + 6), shadeARGB(concrete, 0.88));
            }
            if (r % 3 == 0) {   // poteau de main courante
              const Vec3 pb = P(ac, d0 + D * 0.5, y + RISE * 0.5);
              box(pb.x, pb.z, ax, az, 2.5, 2.5, pb.y, pb.y + 52, metal);
            }
          }
          const double hr = 52;   // main courante : barre qui suit la pente
          thin(P(ac - 2, D * 0.5, base + RISE * 0.5 + hr), P(ac - 2, (R - 1) * D, base + (R - 1) * RISE + hr),
               P(ac - 2, (R - 1) * D, base + (R - 1) * RISE + hr + 5), P(ac - 2, D * 0.5, base + RISE * 0.5 + hr + 5), metal);
          thin(P(ac - 3, D * 0.5, base + RISE * 0.5 + hr + 5), P(ac - 3, (R - 1) * D, base + (R - 1) * RISE + hr + 5),
               P(ac + 3, (R - 1) * D, base + (R - 1) * RISE + hr + 5), P(ac + 3, D * 0.5, base + RISE * 0.5 + hr + 5), shadeARGB(metal, 1.15));
        }
        // balustrade devant le premier rang : poteaux, lisse haute, barreaux
        const double yb = base + 48;
        for (double a = -hl + 8; a <= hl - 8; a += 60) { const Vec3 pb = P(a, -6, 0); box(pb.x, pb.z, ax, az, 2.5, 2.5, base, yb, steel); }
        thin(P(-hl, -6, yb), P(hl, -6, yb), P(hl, -6, yb + 6), P(-hl, -6, yb + 6), metal);
        thin(P(-hl, -6, base + 22), P(hl, -6, base + 22), P(hl, -6, base + 25), P(-hl, -6, base + 25), steel);
        // charpente : poutres en porte-à-faux sous le toit, jambes de force vers le mur du fond
        const int NT = std::max(3, int(L / 260));
        for (int i = 0; i <= NT; i++) {
          const double a = -hl + L * i / NT;
          const Vec3 f0 = P(a, -50, yF - 14), b0 = P(a, dB, yRoof - 14);
          thin(f0, b0, P(a, dB, yRoof - 50), P(a, -50, yF - 24), roofSteel);   // âme de la poutre (plus haute au fond), à l'ombre du toit
          const Vec3 s0 = P(a, dB, yRoof - 200), s1 = P(a, dB * 0.45, yRoof - 40);
          thin(P(a - 3, dB, yRoof - 200), P(a - 3, dB * 0.45, yRoof - 40), P(a + 3, dB * 0.45, yRoof - 40), P(a + 3, dB, yRoof - 200), roofSteel);   // jambe de force
          (void)s0; (void)s1;
        }
        // panne longitudinale à mi-profondeur
        thin(P(-hl, dB * 0.45, yRoof - 40), P(hl, dB * 0.45, yRoof - 40), P(hl, dB * 0.45, yRoof - 52), P(-hl, dB * 0.45, yRoof - 52), roofSteel);
        // dos : piliers en béton et bande vitrée (coursive)
        const int NP = std::max(3, int(L / 300));
        { Vec3 q[4] = {P(hl, dB + 4, gy + 90), P(-hl, dB + 4, gy + 90), P(-hl, dB + 4, gy + 170), P(hl, dB + 4, gy + 170)}; face(q, 4, 0xff3a5068u); }
        for (int i = 0; i <= NP; i++) {
          const double a = -hl + 12 + (L - 24) * i / NP;
          const Vec3 pb = P(a, dB + 10, 0);
          box(pb.x, pb.z, ax, az, 12, 10, gy, yRoof - 20, shadeARGB(concrete, 0.93));
        }
      }
      if (params.ultra && Renderer3D::gpu() && dist < 30000) {   // Ultra : bâtiment d'accueil au bout de la tribune (modèle maison)
        static const uint32_t WALL[4] = {0xffe6e0d2u, 0xffc9ced4u, 0xffd8d2c4u, 0xffb9c4cau};
        const uint32_t wall = WALL[(sd >> 3) % 4], accent = ROOF[sd % 4], glass = 0xff26384au, frame = 0xffe4e6e8u;
        const double bw = 250, bd = 150, fh = 120, nF = 2, bh = fh * nF;
        const double ac = -hl - 470, dc = 240;   // centre : au bout gauche, un peu en retrait
        const Vec3 ctr = P(ac, dc, gy + bh / 2);
        auto outF = [&](Vec3 *p, int n, uint32_t col) {
          Vec3 nr = normal(p, n), m{0, 0, 0};
          for (int i = 0; i < n; i++) { m.x += p[i].x / n; m.y += p[i].y / n; m.z += p[i].z / n; }
          if (nr.x * (m.x - ctr.x) + nr.y * (m.y - ctr.y) + nr.z * (m.z - ctr.z) < 0) std::reverse(p, p + n);
          face(p, n, col);
        };
        bool clear = true;   // pas sur la piste : le circuit peut tourner juste après la tribune
        for (const Section &se : tracks_[track & 7].secs) {
          const double mx = (se.lx + se.rx) * 0.5, mz = (se.lz + se.rz) * 0.5;
          const double hw = 0.5 * std::hypot(se.lx - se.rx, se.lz - se.rz);
          if (std::hypot(mx - ctr.x, mz - ctr.z) < hw + 360) { clear = false; break; }
        }
        if (clear) {
        { const Vec3 b = P(ac, dc, 0); box(b.x, b.z, ax, az, bw, bd, gy, gy + bh, wall); }   // volume
        const bool near = dist < (hdStand ? 15000 : 9000);
        // façade (côté piste, profondeur dc - bd) et dos (dc + bd) : fenêtres par travée et par étage
        const bool night = elevNow_ < -3;
        if (near) {
          for (int side = 0; side < 2; side++) {
            const double dep = side == 0 ? dc - bd - 1.5 : dc + bd + 1.5;
            const int NB = 7;
            for (int f = 0; f < int(nF); f++)
              for (int b = 0; b < NB; b++) {
                const double a0 = ac - bw + 18 + b * (2 * bw - 36) / NB, a1 = a0 + (2 * bw - 36) / NB - 10;
                const double y0 = gy + f * fh + (f == 0 ? 22 : 18), y1 = gy + (f + 1) * fh - 18;
                if (side == 0 && f == 0 && b == NB / 2) {   // porte vitrée double, encadrement clair
                  Vec3 fr[4] = {P(a0 - 4, dep - 0.5, gy), P(a1 + 4, dep - 0.5, gy), P(a1 + 4, dep - 0.5, y1 + 6), P(a0 - 4, dep - 0.5, y1 + 6)}; outF(fr, 4, frame);
                  Vec3 dr[4] = {P(a0, dep - 1.5, gy), P(a1, dep - 1.5, gy), P(a1, dep - 1.5, y1), P(a0, dep - 1.5, y1)}; outF(dr, 4, 0xff1c2a36u);
                  const double am = (a0 + a1) / 2;
                  Vec3 mu[4] = {P(am - 2, dep - 2.5, gy), P(am + 2, dep - 2.5, gy), P(am + 2, dep - 2.5, y1), P(am - 2, dep - 2.5, y1)}; outF(mu, 4, frame);
                  continue;
                }
                const uint32_t h = (sd * 31u + uint32_t(side * 97 + f * 13 + b)) * 2654435761u;
                const bool lit = night && ((h >> 20) % 10) < 6;
                Vec3 fr[4] = {P(a0 - 3, dep, y0 - 3), P(a1 + 3, dep, y0 - 3), P(a1 + 3, dep, y1 + 3), P(a0 - 3, dep, y1 + 3)}; outF(fr, 4, frame);
                if (lit) r3d_.setEmissive(true);
                const double dg = side == 0 ? dep - 1 : dep + 1;
                Vec3 gl[4] = {P(a0, dg, y0), P(a1, dg, y0), P(a1, dg, y1), P(a0, dg, y1)};
                outF(gl, 4, lit ? shadeARGB(0xffffd9a0u, 0.8 + 0.2 * ((h >> 8) % 5) / 4.0) : shadeARGB(glass, 0.9 + 0.25 * ((h >> 8) % 5) / 4.0));
                if (lit) r3d_.setEmissive(false);
                const double am = (a0 + a1) / 2, dm = side == 0 ? dep - 2 : dep + 2;   // meneau central
                Vec3 mu[4] = {P(am - 1.5, dm, y0), P(am + 1.5, dm, y0), P(am + 1.5, dm, y1), P(am - 1.5, dm, y1)}; outF(mu, 4, frame);
              }
          }
          // pignons : deux fenêtres par étage
          for (int sg = -1; sg <= 1; sg += 2) {
            const double ea = ac + sg * (bw + 1.5);
            for (int f = 0; f < int(nF); f++)
              for (int w = 0; w < 2; w++) {
                const double d0 = dc - bd + 40 + w * 150, d1 = d0 + 80, y0 = gy + f * fh + 22, y1 = gy + (f + 1) * fh - 18;
                Vec3 gl[4] = {P(ea, d0, y0), P(ea, d1, y0), P(ea, d1, y1), P(ea, d0, y1)}; outF(gl, 4, glass);
              }
          }
          // auvent au-dessus du rez-de-chaussée (couleur de la tribune), sur deux poteaux
          const double dA = dc - bd, yA = gy + fh - 4;
          { Vec3 q[4] = {P(ac - 110, dA, yA), P(ac + 110, dA, yA), P(ac + 110, dA - 90, yA - 10), P(ac - 110, dA - 90, yA - 10)}; r3d_.poly(q, 4, accent); }
          { Vec3 q[4] = {P(ac - 110, dA - 90, yA - 10), P(ac + 110, dA - 90, yA - 10), P(ac + 110, dA - 90, yA - 24), P(ac - 110, dA - 90, yA - 24)}; outF(q, 4, shadeARGB(accent, 0.8)); }
          for (int sg = -1; sg <= 1; sg += 2) { const Vec3 pb = P(ac + sg * 100, dA - 84, 0); box(pb.x, pb.z, ax, az, 3, 3, gy, yA - 10, 0xff9aa0a6u); }
          // bandeau d'enseigne entre les étages
          { Vec3 q[4] = {P(ac - bw, dA - 2, gy + fh - 2), P(ac + bw, dA - 2, gy + fh - 2), P(ac + bw, dA - 2, gy + fh + 14), P(ac - bw, dA - 2, gy + fh + 14)}; outF(q, 4, accent); }
          // toit : acrotère, climatiseurs, antenne
          const double yR = gy + bh;
          { const Vec3 b = P(ac, dc, 0); box(b.x, b.z, ax, az, bw - 10, bd - 10, yR, yR + 2, 0xff7a7670u); }
          for (int sg = -1; sg <= 1; sg += 2) {
            { const Vec3 b = P(ac, dc + sg * (bd - 4), 0); box(b.x, b.z, ax, az, bw, 4, yR, yR + 16, shadeARGB(wall, 0.92)); }
            { const Vec3 b = P(ac + sg * (bw - 4), dc, 0); box(b.x, b.z, ax, az, 4, bd, yR, yR + 16, shadeARGB(wall, 0.92)); }
          }
          for (int u = 0; u < 2; u++) {
            const Vec3 b = P(ac - 90 + u * 150, dc + 30, 0);
            box(b.x, b.z, ax, az, 34, 26, yR, yR + 30, 0xffb8bcc0u);
            box(b.x, b.z, ax, az, 14, 14, yR + 30, yR + 34, 0xff4a4e54u);   // grille du ventilateur
          }
          { const Vec3 b = P(ac + 170, dc - 60, 0); box(b.x, b.z, ax, az, 2, 2, yR, yR + 140, 0xffc8ccd0u); }
        }
        }
      }
      if (params.ultra && Renderer3D::gpu() && dist < 20000) {   // projecteurs sous le bord du toit, tournés vers la piste
        const bool night = elevNow_ < -3;
        const int NL = std::max(3, int(L / 330));
        for (int i = 0; i < NL; i++) {
          const double a = -hl + L * (i + 0.5) / NL, yl = yF - 30;
          { const Vec3 b = P(a, -52, 0); box(b.x, b.z, ax, az, 26, 9, yl - 18, yl + 14, 0xff30343au); }   // boîtier
          // optique inclinée vers la piste (face avant, penchée vers le bas)
          Vec3 q[4] = {P(a - 22, -62, yl - 16), P(a + 22, -62, yl - 16), P(a + 22, -58, yl + 12), P(a - 22, -58, yl + 12)};
          Vec3 nr = normal(q, 4);
          const Vec3 aim = P(a, -400, gy);
          if (nr.x * (aim.x - q[0].x) + nr.y * (aim.y - q[0].y) + nr.z * (aim.z - q[0].z) < 0) std::reverse(q, q + 4);
          if (night) r3d_.setEmissive(true);
          r3d_.poly(q, 4, night ? 0xfffff6e0u : 0xffb8c0c8u);
          if (night) r3d_.setEmissive(false);
          r3d_.addLight(P(a, -520, gy + 90), 1400);   // éclaire la piste devant la tribune (la nuit), pas la tribune elle-même
        }
      }
#ifdef __EMSCRIPTEN__
      if (params.ultra && Renderer3D::gpu() && dist < 9000) {
#else
      if (params.ultra && Renderer3D::gpu() && dist < 16000) {
#endif
        // parking derrière la tribune (mêmes places que les voitures de scenery.cpp) : enrobé, marquage, bordure, lampadaires
        const int rowsP = 1 + std::clamp(params.density, 1, 4) / 2;
        const double pa = 720, pd0 = 1100 - 240, pd1 = 1100 + (rowsP - 1) * 420 + 240;
        bool clearP = true;
        for (const Section &se : tracks_[track & 7].secs) {
          const double mx = (se.lx + se.rx) * 0.5, mz = (se.lz + se.rz) * 0.5;
          const double hw = 0.5 * std::hypot(se.lx - se.rx, se.lz - se.rz);
          const double ra = (mx - o.x) * ax + (mz - o.z) * az, rd = -((mx - o.x) * fx + (mz - o.z) * fz);
          if (std::fabs(ra) < pa + hw + 60 && rd > pd0 - hw - 60 && rd < pd1 + hw + 60) { clearP = false; break; }
        }
        if (clearP) {
          const double yp = gy + 2.5;
          const uint32_t asph = 0xff4a4d52u, paint = 0xffe8e8e0u, curb = 0xffb4b2aau;
          { Vec3 q[4] = {P(-pa, pd0, yp), P(pa, pd0, yp), P(pa, pd1, yp), P(-pa, pd1, yp)}; r3d_.poly(q, 4, asph); }
          for (int r = 0; r < rowsP; r++) {
            const double dm = 1100 + r * 420, e0 = dm - 190, e1 = dm + 190;
            for (int k = 0; k <= 6; k++) {   // lignes de séparation des places
              const double la = -690 + k * 230;
              Vec3 q[4] = {P(la - 4, e0, yp + 0.6), P(la + 4, e0, yp + 0.6), P(la + 4, e1, yp + 0.6), P(la - 4, e1, yp + 0.6)};
              r3d_.poly(q, 4, paint);
            }
            const double eb = (r & 1) ? e0 : e1;   // ligne de fond de place
            Vec3 q[4] = {P(-690, eb - 4, yp + 0.6), P(690, eb - 4, yp + 0.6), P(690, eb + 4, yp + 0.6), P(-690, eb + 4, yp + 0.6)};
            r3d_.poly(q, 4, paint);
          }
          // bordures béton sur le pourtour
          { const Vec3 b = P(0, pd0, 0); box(b.x, b.z, ax, az, pa, 7, gy, gy + 12, curb); }
          { const Vec3 b = P(0, pd1, 0); box(b.x, b.z, ax, az, pa, 7, gy, gy + 12, curb); }
          for (int sg = -1; sg <= 1; sg += 2) { const Vec3 b = P(sg * pa, (pd0 + pd1) / 2, 0); box(b.x, b.z, ax, az, 7, (pd1 - pd0) / 2, gy, gy + 12, curb); }
          // lampadaires : mât, crosse, tête ; allumés la nuit
          const bool night = elevNow_ < -3;
          for (int i = -1; i <= 1; i++) {
            const double la = i * 700, ld = pd1 - 30;   // au fond du parking, crosse tournée vers les voitures (loin du mur de la tribune)
            { const Vec3 b = P(la, ld, 0); box(b.x, b.z, ax, az, 5, 5, gy, gy + 430, 0xff8c9096u); }
            { const Vec3 b = P(la, ld - 45, 0); box(b.x, b.z, ax, az, 3, 48, gy + 424, gy + 432, 0xff8c9096u); }
            { const Vec3 b = P(la, ld - 90, 0); box(b.x, b.z, ax, az, 18, 26, gy + 416, gy + 430, 0xff3a3e44u); }
            Vec3 lq[4] = {P(la - 15, ld - 114, gy + 415), P(la + 15, ld - 114, gy + 415), P(la + 15, ld - 66, gy + 415), P(la - 15, ld - 66, gy + 415)};
            if (night) r3d_.setEmissive(true);
            r3d_.poly(lq, 4, night ? 0xfffff0c8u : 0xffb0b6bcu);
            if (night) r3d_.setEmissive(false);
            if (night) r3d_.addLight(P(la, ld - 110, gy + 160), 420);
          }
        }
      }
      if (params.ultra && dist < 30000) {
        static const uint32_t FLAG[5] = {0xff2456b8u, 0xfff2f2f2u, 0xffe0801cu, 0xff2f8a46u, 0xffd02a2au};
        // drapeaux sur le toit : mât, toile en 5 bandes qui ondule au vent
        for (int i = 0; i < 5; i++) {
          const double a = -hl + 40 + i * (L - 80) / 4;
          const Vec3 base0 = P(a, dB * 0.5, yRoof - 10);
          box(base0.x, base0.z, ax, az, 4, 4, base0.y, base0.y + 230, 0xffd0d0d0u);
          const uint32_t fc = FLAG[(i + sd) % 5];
          Vec3 prevT = P(a, dB * 0.5, yRoof + 220), prevB = P(a, dB * 0.5, yRoof + 150);
          for (int k = 1; k <= 5; k++) {
            const double w = std::sin(T * 5.5 + k * 0.9 + i * 1.7 + sd % 11) * k * 7;
            const Vec3 nt = P(a + k * 26, dB * 0.5 + w, yRoof + 220 - k * 2), nb = P(a + k * 26, dB * 0.5 + w, yRoof + 150 - k * 2);
            Vec3 q[4] = {prevB, nb, nt, prevT};
            r3d_.poly(q, 4, shadeARGB(fc, 0.86 + 0.14 * std::sin(T * 5.5 + k * 0.9 + i * 1.7 + sd % 11)));
            prevT = nt; prevB = nb;
          }
        }
        // mâts d'éclairage aux deux bouts, derrière la tribune : rampe de projecteurs qui scintille
        for (int sg = -1; sg <= 1; sg += 2) {
          const Vec3 pb = P(sg * (hl + 70), dB + 60, gy);
          const double top = yRoof + 520;
          box(pb.x, pb.z, ax, az, 10, 10, gy, top, 0xff9a9ea4u);
          Vec3 fr[4] = {P(sg * (hl + 70) - 70, dB + 40, top - 20), P(sg * (hl + 70) + 70, dB + 40, top - 20),
                        P(sg * (hl + 70) + 70, dB + 40, top + 70), P(sg * (hl + 70) - 70, dB + 40, top + 70)};
          face(fr, 4, 0xff3a3e44u);
          r3d_.addLight(P(sg * (hl + 70), dB * 0.2, top), 3200);   // la nuit : éclaire la tribune et la piste devant
          r3d_.setEmissive(true);
          for (int lx = 0; lx < 4; lx++)
            for (int ly = 0; ly < 2; ly++) {
              const double u0 = sg * (hl + 70) - 62 + lx * 33, v0 = top - 12 + ly * 41;
              const double fl = 0.9 + 0.1 * std::sin(T * 13 + lx * 2.1 + ly * 3.3 + sg);
              Vec3 lq[4] = {P(u0, dB + 38, v0), P(u0 + 27, dB + 38, v0), P(u0 + 27, dB + 38, v0 + 34), P(u0, dB + 38, v0 + 34)};
              face(lq, 4, shadeARGB(0xfffff4d0u, fl));
            }
          r3d_.setEmissive(false);
        }
        // écran géant (une tribune sur deux) : au bout, sur deux pieds, motif lumineux qui défile
        if (sd % 2 == 0 && dist < 24000) {
          const double a0 = hl + 160, sw = 360, s0 = gy + 160, sh = 200;
          for (int e = 0; e <= 1; e++) { Vec3 lp = P(a0 + 30 + e * (sw - 60), 30, 0); box(lp.x, lp.z, ax, az, 9, 9, gy, s0, 0xff6a6e74u); }
          { Vec3 q[4] = {P(a0 - 12, 20, s0 - 12), P(a0 + sw + 12, 20, s0 - 12), P(a0 + sw + 12, 20, s0 + sh + 12), P(a0 - 12, 20, s0 + sh + 12)}; face(q, 4, 0xff1c1e22u); }
          static const uint32_t LED[6] = {0xff2456b8u, 0xff35a0e8u, 0xfff2f2f2u, 0xffe0801cu, 0xffd02a2au, 0xff2f8a46u};
          const int NB = 8;
          const double sc = std::fmod(T * 0.8, 1.0);
          r3d_.setEmissive(true);   // écran lumineux : pas assombri la nuit
          for (int b = 0; b < NB; b++) {   // bandes en biais qui glissent
            const double u0 = a0 + sw * (b + sc - 1) / (NB - 1), u1 = u0 + sw / (NB - 1);
            const double c0 = std::clamp(u0, a0, a0 + sw), c1 = std::clamp(u1, a0, a0 + sw);
            if (c1 - c0 < 1) continue;
            Vec3 q[4] = {P(c0, 17, s0), P(c1, 17, s0), P(c1, 17, s0 + sh), P(c0, 17, s0 + sh)};
            face(q, 4, LED[(b + int(T * 0.8)) % 6]);
          }
          // bandeau clignotant en bas de l'écran
          if (std::fmod(T, 1.0) < 0.6) { Vec3 q[4] = {P(a0 + 20, 15, s0 + 14), P(a0 + sw - 20, 15, s0 + 14), P(a0 + sw - 20, 15, s0 + 44), P(a0 + 20, 15, s0 + 44)}; face(q, 4, 0xfff6f6f6u); }
          r3d_.setEmissive(false);
          r3d_.addLight(P(a0 + sw / 2, -150, s0 + sh / 2), 1400);
        }
      }
    }
  }
}

void HdView::renderScene(const Pose &p, int track, uint32_t *out, int W, int H, double focal, double cx, double cy,
                         const Machine &m, const OppPose *opp) {
  const HdParams &P = params;
  // caméra : position de la voiture + œil, dans le repère de la voiture
  Camera c;
  double pitch = P.pitchSign * p.pitch, roll = P.rollSign * p.roll;
  double sy = std::sin(p.yaw), cyw = std::cos(p.yaw);
  const double HSCALE = P.hScale;
  c.pos = {p.x + sy * P.eyeFwd + cyw * P.eyeSide, p.y * HSCALE / 0.5 + P.eyeUp, p.z + cyw * P.eyeFwd - sy * P.eyeSide};
  // suspension très comprimée (réception de saut) : l'œil ne doit jamais passer sous la route
  {
    // (ni sous le sol hors piste, après une grosse chute : on verrait le dessous du décor)
    double yRaw = 0, floor = GROUND_RAW * HSCALE;
    if (surfaceRaw(tracks_[track & 7], c.pos.x, c.pos.z, p.y * 2, yRaw)) floor = std::max(floor, yRaw * HSCALE);
    if (c.pos.y < floor + P.minClearance) { eyeLift_ = std::max(eyeLift_, floor + P.minClearance - c.pos.y); clampCount++; }
  }
  c.pos.y += eyeLift_;
  eyeLift_ *= 0.85;   // la remontée de l'œil retombe progressivement (pas de saut de caméra)
  c.yaw = p.yaw + P.yawOffset; c.pitch = pitch + P.pitchOffset; c.roll = roll;
  c.focal = focal; c.focalY = focal * P.aspect; c.cx = cx; c.cy = cy; c.nearZ = 2;
  drawWorld(c, track, out, W, H, m, opp);
}

void HdView::drawWorld(const Camera &c, int track, uint32_t *out, int W, int H, const Machine &m, const OppPose *opp) {
  const HdParams &P = params;
  // couleurs : palette courante du jeu
  auto pal = [&](int i) { return palOf(m, i); };
  uint32_t sky = pal(7), ground = pal(13), hill = pal(5), hillFar = shadeARGB(pal(5), 1.25), road = pal(1),
           road2 = pal(2), line = pal(3), line2 = pal(9), wall = pal(10), wall2 = pal(15);
  const double HSCALE = P.hScale;
  // graphismes Ultra : herbe, asphalte, lignes blanches et bordures bleues et blanches dans les virages,
  // collines et lointain voilés par une brume bleutée (couleurs à nous, indépendantes de la palette)
  const uint32_t FOG = 0xffc4d2e0u;
  auto toward = [](uint32_t a, uint32_t b, double k) {
    auto ch = [&](int sh) { return uint32_t(((a >> sh) & 255) * (1 - k) + ((b >> sh) & 255) * k + 0.5) << sh; };
    return 0xff000000u | ch(16) | ch(8) | ch(0);
  };
  const uint32_t KERB_A = 0xff2456b8u, KERB_B = 0xfff0f0f0u, EDGE = 0xffe6e6e2u;
  if (P.ultra) {
    ground = 0xff5b8c3au;
    hill = toward(0xff4c7a50u, FOG, 0.42); hillFar = toward(0xff5f8a78u, FOG, 0.62);
    road = 0xff74777cu; road2 = 0xff6e7176u;
  }
  r3d_.begin(W, H, c, sky);
  r3d_.setSky(P.sky, sky, frame_ / 50.0);
  r3d_.setFog(P.ultra, FOG, 14000, 0.62);
  r3d_.setSunShadows(P.ultra);
  r3d_.setPost(P.ultra);
  {   // heure du jour (Ultra, carte graphique) : hauteur du soleil ; cycle complet en 8 minutes de jeu
    double elev = 45;
    if (P.ultra && Renderer3D::gpu()) {
      if (P.timeOfDay == 1) elev = 45;
      else if (P.timeOfDay == 2) elev = 3;
      else if (P.timeOfDay == 3) elev = -40;
      else elev = 55 * std::cos(2 * PI * std::fmod(frame_ / 50.0 / 480.0, 1.0)) - 5;
    }
    r3d_.setSunElevation(elev); elevNow_ = elev;
    r3d_.setRain(P.ultra && Renderer3D::gpu() && (P.weather == 1 || P.weather == 2) ? 1.0 : 0.0);
    r3d_.setMist(P.ultra && Renderer3D::gpu() && P.weather == 3 ? 1.0 : 0.0, GROUND_RAW * HSCALE);
    r3d_.setSnow(P.ultra && Renderer3D::gpu() && P.weather == 4 ? 1.0 : 0.0);
    // orage : éclairs au hasard (toutes les 6 à 20 s), double flash, tonnerre retardé selon la distance
    const bool storm = P.ultra && Renderer3D::gpu() && P.weather == 2;
    const double now = frame_ / 50.0;
    auto rnd = [&] { boltSeed_ = boltSeed_ * 1664525u + 1013904223u; return double(boltSeed_ >> 8) / 16777216.0; };
    flash_ = 0;
    if (storm) {
      if (nextBolt_ < 0 || nextBolt_ > now + 60) nextBolt_ = now + 3 + rnd() * 6;
      if (now >= nextBolt_) {
        boltT_ = now; boltAz_ = rnd() * 2 * PI;
        thunderDelay_ = 0.6 + rnd() * 3.4; thunderGain_ = 1.0 - (thunderDelay_ - 0.6) / 3.4 * 0.55; thunderPending_ = 1;
        nextBolt_ = now + 6 + rnd() * 14;
      }
      const double a = boltT_ < 0 ? 99 : now - boltT_;
      if (a >= 0 && a < 1.0) flash_ = std::min(1.0, std::exp(-a * 10) + (a > 0.13 ? 0.75 * std::exp(-(a - 0.13) * 6) : 0.0));
      r3d_.setStorm(true, flash_, boltAz_, std::fmod(boltT_ * 7.31, 1.0), a);
    } else { r3d_.setStorm(false, 0, 0, 0, -1); boltT_ = -1; }
    if (P.ultra && Renderer3D::gpu()) r3d_.setCameraFx(wind_, shock_, boostFx_);
    else r3d_.setCameraFx(0, 0, 0);
  }

  // sol et collines (au plus loin, dans l'ordre)
  const double gy = GROUND_RAW * HSCALE, R = 2e6;
  Vec3 g[4] = {{c.pos.x - R, gy, c.pos.z - R}, {c.pos.x + R, gy, c.pos.z - R}, {c.pos.x + R, gy, c.pos.z + R}, {c.pos.x - R, gy, c.pos.z + R}};
  if (P.highDetail) { TexInfo tg; tg.kind = TEX_GROUND; r3d_.polyFarTex(g, 4, ground, 1e-12f, tg, gy); }
  else r3d_.polyFar(g, 4, ground, 1e-12f);
  const double dist = 1e6;
  if (P.ultra) {   // Ultra : chaîne de montagnes bleutée derrière les collines, sommets enneigés
    const int NM = 96;
    auto mh = [](int i) {
      const double a = i * 2 * PI / 96;
      double h = 0.05 + 0.03 * std::sin(a * 3 + 0.7) + 0.022 * std::sin(a * 7 + 2.1) + 0.012 * std::sin(a * 17 + 0.3);
      return std::max(0.012, h);
    };
    const uint32_t rock = toward(0xff56667eu, FOG, 0.38), snow = toward(0xfff4f6fau, FOG, 0.15);
    for (int i = 0; i < NM; i++) {
      const double a0 = i * 2 * PI / NM, a1 = (i + 1) * 2 * PI / NM, h0 = mh(i), h1 = mh(i + 1), dm = dist * 1.1;
      auto V = [&](double a, double h) { return Vec3{c.pos.x + std::sin(a) * dm, gy + h * dm, c.pos.z + std::cos(a) * dm}; };
      const double SN = 0.078;   // limite des neiges
      const double lit = 1 + 5 * (h0 - h1) * std::cos(a0 - 0.8);   // versant au soleil plus clair
      if (std::max(h0, h1) <= SN) { Vec3 q[4] = {V(a0, 0), V(a1, 0), V(a1, h1), V(a0, h0)}; r3d_.polyFar(q, 4, shadeARGB(rock, lit), 1.5e-12f); continue; }
      const double s0 = std::min(h0, SN), s1 = std::min(h1, SN);
      { Vec3 q[4] = {V(a0, 0), V(a1, 0), V(a1, s1), V(a0, s0)}; r3d_.polyFar(q, 4, shadeARGB(rock, lit), 1.5e-12f); }
      { Vec3 q[4] = {V(a0, s0), V(a1, s1), V(a1, h1), V(a0, h0)}; r3d_.polyFar(q, 4, shadeARGB(snow, std::min(1.05, lit)), 1.5e-12f); }
    }
  }
  if (P.ultra && Renderer3D::gpu()) {   // Ultra : collines fines (relief fractal), dégradé de brume, champs et haies, forêts sur les crêtes
    auto hsh = [](uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; };
    const int NS = 256;
    auto H = [&](int l, int j) {   // hauteur lissée + détail sur 3 octaves
      const double u = j * 64.0 / NS;
      const int i0 = int(std::floor(u)) % 64; const double f = u - std::floor(u), sm = f * f * (3 - 2 * f);
      double h = HILLS.h[l][i0] + (HILLS.h[l][i0 + 1] - HILLS.h[l][i0]) * sm;
      const double a = j * 2 * PI / NS;
      h += 0.0045 * std::sin(a * 23 + l * 1.7) * std::sin(a * 9 + 0.4) + 0.0022 * std::sin(a * 61 + l * 3.1) + 0.0009 * std::sin(a * 157 + l);
      return std::max(0.003, h);
    };
    static const uint32_t FIELD[5] = {0xff78a84au, 0xff4d7f38u, 0xffc2ad58u, 0xff8fb450u, 0xff9a8a4eu};
    for (int l = 1; l >= 0; l--) {
      const double k = l ? 1.25 : 1, depth = l ? 2e-12 : 3e-12;
      const uint32_t base = l ? toward(0xff5a8a6cu, FOG, 0.5) : toward(0xff4a8048u, FOG, 0.22);   // proche : moins voilée
      for (int j = 0; j < NS; j++) {
        const double a0 = j * 2 * PI / NS, a1 = (j + 1) * 2 * PI / NS, h0 = H(l, j) * k, h1 = H(l, j + 1) * k;
        auto V = [&](double a, double h) { return Vec3{c.pos.x + std::sin(a) * dist, gy + h * dist, c.pos.z + std::cos(a) * dist}; };
        const double lit = std::clamp(1 + 14 * (h0 - h1) * std::cos(a0 - 0.8), 0.8, 1.22);   // pente tournée vers le soleil plus claire
        const uint32_t flank = shadeARGB(base, lit);
        const int NBd = 6;   // dégradé : pied voilé de brume -> crête nette et claire
        for (int b = 0; b < NBd; b++) {
          const double y0 = double(b) / NBd, y1 = double(b + 1) / NBd, m = (y0 + y1) * 0.5;
          const uint32_t cb = shadeARGB(toward(flank, FOG, (l ? 0.4 : 0.32) * (1 - m) * (1 - m)), 0.94 + 0.12 * m);
          Vec3 q[4] = {V(a0, h0 * y0), V(a1, h1 * y0), V(a1, h1 * y1), V(a0, h0 * y1)};
          r3d_.polyFar(q, 4, cb, float(depth));
        }
        if (l == 0) {
          // champs en patchwork sur le flanc, séparés par des haies sombres
          for (int row = 0; row < 2; row++) {
            const uint32_t hf = hsh(uint32_t(j / 2 + row * 1000) * 2654435761u + 77u);
            if ((hf & 7) < 2) continue;
            const double fy0 = 0.3 + row * 0.24 + 0.03 * ((hf >> 8) & 3) / 3.0, fy1 = fy0 + 0.2;
            const uint32_t fc = toward(shadeARGB(FIELD[(hf >> 4) % 5], lit), FOG, 0.2 * (1 - fy0));
            Vec3 q[4] = {V(a0, h0 * fy0), V(a1, h1 * fy0), V(a1, h1 * fy1), V(a0, h0 * fy1)};
            r3d_.polyFar(q, 4, fc, float(depth * 1.01));
            const uint32_t hedge = toward(0xff2f4a28u, FOG, 0.25);
            Vec3 hq[4] = {V(a0, h0 * fy1), V(a1, h1 * fy1), V(a1, h1 * fy1 + 0.0004), V(a0, h0 * fy1 + 0.0004)};
            r3d_.polyFar(hq, 4, hedge, float(depth * 1.015));
            if (j % 2 == 0) { Vec3 vq[4] = {V(a0, h0 * fy0), V(a0 + 0.0006, h0 * fy0), V(a0 + 0.0006, h0 * fy1), V(a0, h0 * fy1)}; r3d_.polyFar(vq, 4, hedge, float(depth * 1.015)); }
          }
        }
        // forêts : dents sombres qui suivent la crête, par bosquets (les deux couches)
        const uint32_t hb = hsh(uint32_t(j / 6 + l * 500) * 40503u + 991u);
        if ((hb % 10) < 6) {
          const uint32_t tc = toward(0xff24422au, FOG, l ? 0.5 : 0.28);
          const int NT = 3;
          for (int t = 0; t < NT; t++) {
            const double ta = a0 + (a1 - a0) * t / NT, tb = a0 + (a1 - a0) * (t + 1) / NT;
            const double ha = h0 + (h1 - h0) * t / NT, hbb = h0 + (h1 - h0) * (t + 1) / NT;
            const double top = 0.0028 + 0.0026 * ((hsh(uint32_t(j * 3 + t + l * 7919)) & 255) / 255.0);
            Vec3 q[5] = {V(ta, ha * 0.9), V(tb, hbb * 0.9), V(tb, hbb + 0.0012), V((ta + tb) * 0.5, (ha + hbb) * 0.5 + top * (l ? 0.7 : 1)), V(ta, ha + 0.0012)};
            r3d_.polyFar(q, 5, shadeARGB(tc, 0.9 + 0.2 * (t & 1)), float(depth * 1.02));
          }
        }
      }
    }
  } else
  for (int l = 1; l >= 0; l--) {
    for (int i = 0; i < 64; i++) {
      double a0 = i / 64.0 * 2 * PI, a1 = (i + 1) / 64.0 * 2 * PI, k = l ? 1.25 : 1;
      Vec3 q[4] = {{c.pos.x + std::sin(a0) * dist, gy, c.pos.z + std::cos(a0) * dist},
                   {c.pos.x + std::sin(a1) * dist, gy, c.pos.z + std::cos(a1) * dist},
                   {c.pos.x + std::sin(a1) * dist, gy + HILLS.h[l][i + 1] * dist * k, c.pos.z + std::cos(a1) * dist},
                   {c.pos.x + std::sin(a0) * dist, gy + HILLS.h[l][i] * dist * k, c.pos.z + std::cos(a0) * dist}};
      uint32_t hc = l ? hillFar : hill;
      if (P.ultra) hc = shadeARGB(hc, 1 + 4 * (HILLS.h[l][i] - HILLS.h[l][i + 1]) * std::cos(a0 - 0.8));   // relief éclairé
      r3d_.polyFar(q, 4, hc, l ? 2e-12f : 3e-12f);
    }
  }

  if (P.scenery) drawScenery(c, track, HSCALE);   // tribunes, panneaux, arbres

  // circuit
  const Track &tr = tracks_[track & 7];
  const size_t n = tr.secs.size();
  const double lw = 0.0175;   // largeur des lignes de bord (fraction de la largeur de route)
  // ligne de départ : l'original la trace à la dernière frontière de section de la pièce de départ
  // (drapeau $6EA7C posé en $52568, recopié dans la liste de polygones en $53DCE)
  size_t startSec = 0;
  while (startSec + 1 < n && tr.secs[startSec + 1].piece == tr.startPiece) startSec++;
  for (size_t i = 0; i < n; i++) {
    const Section &A = tr.secs[i], &B = tr.secs[(i + 1) % n];
    uint32_t lc = (i & 1) ? line : line2;   // lignes de bord : jaune et rouge sombre, une section sur deux (comme l'original)
    double lwS = lw;
    if (P.ultra) {   // virage (le cap de la route tourne) : bordure large bleue et blanche ; sinon ligne blanche
      const Section &Cn = tr.secs[(i + 2) % n];
      double d1x = (B.lx + B.rx - A.lx - A.rx), d1z = (B.lz + B.rz - A.lz - A.rz);
      double d2x = (Cn.lx + Cn.rx - B.lx - B.rx), d2z = (Cn.lz + Cn.rz - B.lz - B.rz);
      double l1 = std::hypot(d1x, d1z), l2 = std::hypot(d2x, d2z);
      double turn = l1 > 1 && l2 > 1 ? std::fabs(d1x * d2z - d1z * d2x) / (l1 * l2) : 0;
      if (turn > 0.03) { lc = (i & 1) ? KERB_A : KERB_B; lwS = 0.06; }
      else lc = EDGE;
    }
    Vec3 aL{A.lx, A.ly * HSCALE, A.lz}, aR{A.rx, A.ry * HSCALE, A.rz}, bL{B.lx, B.ly * HSCALE, B.lz}, bR{B.rx, B.ry * HSCALE, B.rz};
    // flancs jusqu'au sol, rouges et blancs en alternance par pièce
    const uint32_t wcBase = (A.piece & 1) ? wall2 : wall;
    auto wallQuad = [&](const Vec3 &p0, const Vec3 &p1) {
      uint32_t wc = wcBase;
      if (p0.y <= gy + 0.5 && p1.y <= gy + 0.5) return;
      Vec3 q[4] = {p0, p1, {p1.x, gy, p1.z}, {p0.x, gy, p0.z}};
      if (P.ultra) {   // flanc éclairé selon son orientation par rapport au soleil
        const double wx = p1.z - p0.z, wz = -(p1.x - p0.x), wl = std::hypot(wx, wz);
        if (wl > 1e-6) wc = shadeARGB(wc, 0.72 + 0.32 * std::fabs((wx * 0.42 + wz * 0.42) / (wl * 0.594)));
      }
      if (P.highDetail) { TexInfo tw; tw.kind = TEX_WALL; r3d_.polyTex(q, 4, wc, tw); }
      else r3d_.poly(q, 4, wc);
    };
    wallQuad(aL, bL);
    wallQuad(bR, aR);
    // dessus de la route (pas pour les sections verticales des sauts), couleur alternée par pièce
    double horiz = std::hypot((B.lx + B.rx - A.lx - A.rx) * 0.5, (B.lz + B.rz - A.lz - A.rz) * 0.5);
    if (horiz < 1) continue;
    // pan d'un saut (marche, face de la rampe, pont levé) : pente de plus de 50° -> noir, comme le
    // rendu d'origine (les pentes où l'on roule restent sous 30° : Roller Coaster, Ski Jump)
    if (std::fabs((B.ly + B.ry - A.ly - A.ry) * 0.5) * HSCALE > 1.2 * horiz) {
      Vec3 f1[3] = {aL, aR, bR}, f2[3] = {aL, bR, bL};
      r3d_.poly(f1, 3, pal(0));
      r3d_.poly(f2, 3, pal(0));
      continue;
    }
    uint32_t rc = (A.piece & 1) ? road2 : road;
    auto lerp = [](const Vec3 &a, const Vec3 &b, double t) { return Vec3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}; };
    Vec3 aL1 = lerp(aL, aR, lwS), aR1 = lerp(aR, aL, lwS), bL1 = lerp(bL, bR, lwS), bR1 = lerp(bR, bL, lwS);
    Vec3 mid[4] = {aL1, aR1, bR1, bL1};
    // en triangles : sur un virage relevé, les 4 coins d'une section ne sont pas coplanaires
    // Ultra : chaque triangle éclairé par le soleil selon sa pente (virages relevés, bosses en relief)
    auto sunlit = [&](const Vec3 *t, uint32_t col) {
      if (!P.ultra) return col;
      const Vec3 u{t[1].x - t[0].x, t[1].y - t[0].y, t[1].z - t[0].z}, v{t[2].x - t[0].x, t[2].y - t[0].y, t[2].z - t[0].z};
      Vec3 nn{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
      const double l = std::sqrt(nn.x * nn.x + nn.y * nn.y + nn.z * nn.z);
      if (l < 1e-9) return col;
      if (nn.y < 0) { nn.x = -nn.x; nn.y = -nn.y; nn.z = -nn.z; }
      const double d = (nn.x * 0.42 + nn.y * 0.8 + nn.z * 0.42) / (l * 1.0);
      return shadeARGB(col, 0.62 + 0.45 * std::max(0.0, d));
    };
    auto quad = [&](const Vec3 *q, uint32_t col0) {
      Vec3 t1[3] = {q[0], q[1], q[2]}, t2[3] = {q[0], q[2], q[3]};
      const uint32_t col = sunlit(t1, col0), colB = sunlit(t2, col0);
      if (P.highDetail) {
        // repère de la route : u = travers (bord gauche -> droit), pour les traces de pneus
        TexInfo tr; tr.kind = TEX_ROAD;
        double wl = std::sqrt((aR.x - aL.x) * (aR.x - aL.x) + (aR.y - aL.y) * (aR.y - aL.y) + (aR.z - aL.z) * (aR.z - aL.z));
        if (wl > 1e-6) { tr.o = aL; tr.u = {(aR.x - aL.x) / wl, (aR.y - aL.y) / wl, (aR.z - aL.z) / wl}; tr.s0 = 0; tr.s1 = wl; }
        r3d_.polyTex(t1, 3, col, tr);
        r3d_.polyTex(t2, 3, colB, tr);
      } else {
        r3d_.poly(t1, 3, col);
        r3d_.poly(t2, 3, colB);
      }
    };
    quad(mid, rc);
    Vec3 ql[4] = {aL, aL1, bL1, bL};
    quad(ql, lc);
    Vec3 qr[4] = {aR1, aR, bR, bR1};
    quad(qr, lc);
    if (i == startSec) {   // ligne de départ : trait blanc en travers de la route
      double fx = (bL.x + bR.x - aL.x - aR.x) / 2, fz = (bL.z + bR.z - aL.z - aR.z) / 2, fl = std::hypot(fx, fz);
      double k = std::min(1.0, START_LINE_W / std::max(1.0, fl));
      Vec3 s0 = aL, s1 = aR, s2 = lerp(aR, bR, k), s3 = lerp(aL, bL, k);
      for (Vec3 *v : {&s0, &s1, &s2, &s3}) v->y += 2.5;   // juste au-dessus du revêtement (sans scintillement)
      Vec3 sq[4] = {s0, s1, s2, s3};
      r3d_.poly(sq, 4, pal(15));
    }
    if (P.ultra) {
      // joint entre deux pièces de la piste : fin trait sombre en travers
      if (A.piece != B.piece && i != startSec) {
        double fx = (bL.x + bR.x - aL.x - aR.x) / 2, fz = (bL.z + bR.z - aL.z - aR.z) / 2, fl = std::hypot(fx, fz);
        double k = std::min(1.0, 7.0 / std::max(1.0, fl));
        Vec3 j0 = lerp(bL, aL, k), j1 = lerp(bR, aR, k), j2 = bR, j3 = bL;
        for (Vec3 *v : {&j0, &j1, &j2, &j3}) v->y += 1.5;
        Vec3 jq[4] = {j0, j1, j2, j3};
        r3d_.polyAlpha(jq, 4, 0xff202224u, 0.45f);
      }
      // traces de gomme dans les virages, côté intérieur (là où passent les voitures)
      if (lwS > lw) {
        const Section &Cn = tr.secs[(i + 2) % n];
        double d1x = (B.lx + B.rx - A.lx - A.rx), d1z = (B.lz + B.rz - A.lz - A.rz);
        double d2x = (Cn.lx + Cn.rx - B.lx - B.rx), d2z = (Cn.lz + Cn.rz - B.lz - B.rz);
        const bool rightTurn = d1x * d2z - d1z * d2x < 0;   // intérieur : à droite
        const double u0 = rightTurn ? 0.62 : 0.16, u1 = rightTurn ? 0.84 : 0.38;
        Vec3 g0 = lerp(aL, aR, u0), g1 = lerp(aL, aR, u1), g2 = lerp(bL, bR, u1), g3 = lerp(bL, bR, u0);
        for (Vec3 *v : {&g0, &g1, &g2, &g3}) v->y += 1.2;
        Vec3 gq[4] = {g0, g1, g2, g3};
        r3d_.polyAlpha(gq, 4, 0xff18191au, 0.2f);
      }
    }
  }
  if (P.ultra) { drawCornerBoards(c, tr, HSCALE, gy); drawBalloon(c, tr, gy, 0); drawBalloon(c, tr, gy, 1); drawBirds(c, gy); }
  if (P.ultra && Renderer3D::gpu()) { drawGrass(c, tr, gy); drawSkids(); }
  else r3d_.setGrass(Renderer3D::GrassField{});
  if (P.ultra && Renderer3D::gpu() && elevNow_ < 4 && P.weather == 0 && racing()) { fwActive_ = 300; drawFireworks(c, tr, gy); }
  if (P.ultra && Renderer3D::gpu() && elevNow_ > 4 && (P.weather == 0 || P.weather == 3)) drawBirds(c, tr, gy);
  if (P.ultra && Renderer3D::gpu() && (P.weather == 1 || P.weather == 2)) drawRainSplashes(c, tr);
  else if (fwActive_.load() > 0) fwActive_.fetch_sub(1);
  if (opp && opp->valid) {
    if (P.shadows && !(P.ultra && Renderer3D::gpu())) addShadow(*opp, HSCALE, track);   // Ultra sur carte graphique : vraie ombre
    addCar(*opp, HSCALE, m);
  }
  for (auto &g : ghosts) {   // autres joueurs (course à plusieurs) et place de leur nom au-dessus de la voiture
    g.onScreen = false;
    if (!g.pose.valid) continue;
    // hauteur envoyée : point de référence de la physique, en général 40 à 220 unités sous la route
    // dessinée ; voiture posée sur la route (sauf en l'air, ou tombée loin sous une route qui la survole)
    {
      const int keepHint = hint_;
      double s;
      if (surfaceRaw(tracks_[track & 7], g.pose.x, g.pose.z, g.pose.yRaw, s) && s > g.pose.yRaw && s - g.pose.yRaw < 260) g.pose.yRaw = s;
      hint_ = keepHint;
    }
    if (P.shadows && !(P.ultra && Renderer3D::gpu())) addShadow(g.pose, HSCALE, track);
    {   // roues : rotation propre à chaque joueur, selon la distance parcourue depuis l'image précédente
      GhostWheels &gw = ghostWheels_[g.id];
      // choc signalé par ce joueur (numéro de choc changé) : étincelles chez nous aussi
      if (gw.impactStamp < 0) gw.impactStamp = g.impactStamp;
      else if (g.impactStamp != gw.impactStamp) {
        gw.impactStamp = g.impactStamp;
        if (P.particles && g.impact > 0)
          spawnImpact({g.pose.x + g.pose.fwd.x * 50, g.pose.yRaw * HSCALE + 8, g.pose.z + g.pose.fwd.z * 50}, g.impact, g.pose.fwd);
      }
      double step = 0;
      if (gw.prev.valid) {
        double dx = g.pose.x - gw.prev.x, dy = (g.pose.yRaw - gw.prev.yRaw) * HSCALE, dz = g.pose.z - gw.prev.z;
        step = dx * g.pose.fwd.x + dy * g.pose.fwd.y + dz * g.pose.fwd.z;
        if (std::fabs(step) > 400) step = 0;   // saut (grue, nouveau départ)
      }
      gw.prev = g.pose;
      const double CAP = 0.2, dphi = step / (25 * 0.55);
      const double keepRoll = oppRoll_, keepStep = oppRollStep_, keepContrast = oppRollContrast_;
      oppRollStep_ = std::clamp(dphi, -CAP, CAP);
      oppRollContrast_ = std::clamp(1 - (std::fabs(dphi) - CAP) / 4, 0.6, 1.0);
      gw.roll = std::fmod(gw.roll + oppRollStep_, 2 * 3.14159265358979 * 1000);
      oppRoll_ = gw.roll;
      addCar(g.pose, HSCALE, m, true);
      oppRoll_ = keepRoll; oppRollStep_ = keepStep; oppRollContrast_ = keepContrast;
    }
    if (g.boost) addFlames(g.pose, HSCALE, int(&g - ghosts.data()));
    Vec3 top{g.pose.x, g.pose.yRaw * HSCALE + 90, g.pose.z};
    Vec3 q = r3d_.toCam(top);
    g.dist = std::sqrt((g.pose.x - c.pos.x) * (g.pose.x - c.pos.x) + (g.pose.z - c.pos.z) * (g.pose.z - c.pos.z));
    if (q.z > 20) {
      g.sx = c.cx + c.focal * q.x / q.z; g.sy = c.cy - c.focalY * q.y / q.z;
      g.onScreen = g.sx > -50 && g.sx < W + 50 && g.sy > -20 && g.sy < H;
    }
  }
  if (P.particles) drawParticles(c);
  r3d_.setAntialias(P.antialias && W > 400);
  r3d_.finish(out);
}

// Ultra : montgolfière qui tourne lentement autour du circuit, en se balançant
// Ultra : vol d'oiseaux en V qui traverse le ciel en battant des ailes
void HdView::drawBirds(const Camera &c, double gy) {
  const double T = frame_ / 50.0;
  for (int fl = 0; fl < 2; fl++) {
    const double ang = T * 0.03 + fl * 2.6, rad = 5500 + fl * 2500;
    const double hx = c.pos.x + std::cos(ang) * rad, hz = c.pos.z + std::sin(ang) * rad, hy = gy + 1900 + fl * 400;
    const double dx = -std::sin(ang), dz = std::cos(ang);   // direction du vol
    for (int b = 0; b < 7; b++) {
      const int row = (b + 1) / 2, side = (b & 1) ? 1 : -1;
      const double bx = hx - dx * row * 120 + dz * side * row * 110, bz = hz - dz * row * 120 - dx * side * row * 110;
      const double by = hy + 20 * std::sin(T * 1.3 + b);
      const double flap = 40 * std::sin(T * 9 + b * 1.7), wing = 70;
      Vec3 L[3] = {{bx, by, bz}, {bx + dz * wing, by + flap, bz - dx * wing}, {bx - dx * 25, by, bz - dz * 25}};
      Vec3 R[3] = {{bx, by, bz}, {bx - dx * 25, by, bz - dz * 25}, {bx - dz * wing, by + flap, bz + dx * wing}};
      r3d_.poly(L, 3, 0xff2a2c30u); r3d_.poly(R, 3, 0xff2a2c30u);
    }
  }
}

static uint32_t blendARGB(uint32_t a, uint32_t b, double t) {   // mélange de deux couleurs (t de 0 à 1)
  auto ch = [&](int sh) { return uint32_t(((a >> sh) & 255) * (1 - t) + ((b >> sh) & 255) * t) << sh; };
  return 0xff000000u | ch(16) | ch(8) | ch(0);
}

// gerbes de pluie : devant la voiture, chaque goutte qui frappe la piste rebondit en une petite couronne de
// gouttelettes (quelques centièmes de seconde) ; positions tirées au hasard, renouvelées en continu
void HdView::drawRainSplashes(const Camera &c, const Track &tr) {
  if (tr.secs.empty()) return;
  const double T = frame_ / 50.0, H = params.hScale;
  const double fx = std::sin(c.yaw), fz = std::cos(c.yaw), rx = std::cos(c.yaw), rz = -std::sin(c.yaw);
  auto hsh = [](uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; };
  const int keepHint = hint_;
  const uint32_t col = 0xffd8dee6u;
  for (int slot = 0; slot < 190; slot++) {
    const double period = 0.32 + (slot % 7) * 0.02;
    const double ph = (hsh(uint32_t(slot) * 977u) & 1023) / 1024.0;
    const double cyc = std::floor(T / period + ph), age = T / period + ph - cyc;
    const uint32_t h = hsh(uint32_t(slot) * 2654435761u ^ uint32_t(int64_t(cyc)) * 40503u);
    const double u1 = (h & 1023) / 1023.0, u2 = ((h >> 10) & 1023) / 1023.0;
    const double dist = 280 + 1300 * std::pow(u1, 1.4), lat = (u2 - 0.5) * 2 * (150 + dist * 0.6);   // l'œil est bas : la route visible est proche
    const double x = c.pos.x + fx * dist + rx * lat, z = c.pos.z + fz * dist + rz * lat;
    double yRaw;
    if (!surfaceRaw(tr, x, z, c.pos.y / H, yRaw)) continue;   // seulement sur la piste (flaques)
    const double y = yRaw * H + 1;
    const double a = age, fade = (1 - a) * (1 - a) * (1 - std::clamp((dist - 1000) / 600, 0.0, 1.0) * 0.5);
    const double s = 1.1 + dist * 0.0009;   // gouttelettes un peu plus grosses au loin (restent visibles)
    for (int k = 0; k < 6; k++) {   // couronne : gouttelettes projetées en cercle, qui montent puis retombent
      const double ang = k * PI / 3 + (h >> 20) * 0.01;
      const double out = a * (16 + 10 * ((h >> (k + 3)) & 1)), up = a * 46 - a * a * 52;
      const double px = x + std::cos(ang) * out, pz = z + std::sin(ang) * out, py = y + std::max(0.0, up);
      const double w = s * 0.45, hgt = s * (2.2 + 2.5 * (1 - a));   // fine goutte étirée par sa vitesse
      Vec3 q[4] = {{px - rx * w, py, pz - rz * w}, {px, py - hgt, pz}, {px + rx * w, py, pz + rz * w}, {px, py + hgt, pz}};
      r3d_.polyAlpha(q, 4, col, float(0.5 * fade));
    }
    if (a < 0.25) {   // éclat central : la goutte qui s'écrase
      const double g = s * 1.4 * (1 - a * 3);
      Vec3 q[4] = {{x - rx * g * 1.6, y + 1, z - rz * g * 1.6}, {x, y + 1 - g * 0.3, z}, {x + rx * g * 1.6, y + 1, z + rz * g * 1.6}, {x, y + 1 + g * 0.9, z}};
      r3d_.polyAlpha(q, 4, 0xffeef2f6u, float(0.4 * (1 - a * 4)));
    }
  }
  hint_ = keepHint;
}

// volées d'oiseaux : quelques groupes qui tournent au-dessus du circuit près du joueur ; chaque oiseau suit
// le groupe avec un décalage qui ondule (la nuée se déforme), bat des ailes puis plane
void HdView::drawBirds(const Camera &c, const Track &tr, double gy) {
  if (tr.secs.empty()) return;
  (void)c;
  const double T = frame_ / 50.0;
  const int ns = int(tr.secs.size());
  for (int k = 0; k < 4; k++) {
    // centre du groupe : autour d'un point de la piste un peu devant le joueur, qui change toutes les 40 s
    const int era = int(std::floor((T + k * 11.0) / 40.0));
    const uint32_t h = uint32_t(era * 7919 + k * 104729) * 2654435761u;
    const int sec = (std::max(0, hint_) + int((h >> 8) % 9) + ns * 4) % ns;
    const Section &S = tr.secs[sec];
    const double ox = (S.lx + S.rx) / 2, oz = (S.lz + S.rz) / 2;
    const double R = 1400 + (h >> 20) % 1600, w = (k & 1 ? 1 : -1) * (0.09 + ((h >> 4) & 15) * 0.004);
    const double a = T * w + k * 1.7;
    const double cx = ox + std::cos(a) * R + std::sin(T * 0.13 + k) * 600, cz = oz + std::sin(a) * R * 0.75;
    const double cy = gy + 1100 + ((h >> 12) & 255) * 3 + std::sin(T * 0.21 + k * 2.0) * 180;
    const double hd = a + (w > 0 ? PI / 2 : -PI / 2);   // cap du groupe (tangente au cercle)
    const int nb = 9 + int((h >> 26) % 12);
    for (int i = 0; i < nb; i++) {
      const double fi = i * 1.618 + k * 3.1;
      // place dans la nuée : en V étiré qui respire
      const double lat = (i % 2 ? 1 : -1) * (i / 2) * 55.0 + std::sin(T * 0.7 + fi) * 70;
      const double back = (i / 2) * 60.0 + std::sin(T * 0.5 + fi * 1.3) * 90;
      const double up = std::sin(T * 0.9 + fi * 0.7) * 60;
      const double fx = std::cos(hd), fz = std::sin(hd), sx = -fz, sz = fx;
      const double px = cx + sx * lat - fx * back, pz = cz + sz * lat - fz * back, py = cy + up;
      const double hb = hd + std::sin(T * 1.3 + fi) * 0.25;   // chacun son cap, légèrement
      const double bfx = std::cos(hb), bfz = std::sin(hb), bsx = -bfz, bsz = bfx;
      const double cyc = std::fmod(T + fi * 0.37, 3.6);
      const double flap = cyc < 2.0 ? std::sin(T * 15.0 + fi * 2.3) : 0.22;   // battements puis vol plané
      const double sc = 1.6;
      auto P3 = [&](double f, double sd, double u) { return Vec3{px + (bfx * f + bsx * sd) * sc, py + u * sc, pz + (bfz * f + bsz * sd) * sc}; };
      const uint32_t col = 0xff26242au;
      Vec3 body[4] = {P3(22, 0, 0), P3(0, 5, 1), P3(-20, 0, 0), P3(0, -5, 1)};
      r3d_.poly(body, 4, col);
      for (int sd = -1; sd <= 1; sd += 2) {
        const double e = flap * 12, t = flap * 34;
        Vec3 wg[5] = {P3(8, 3 * sd, 0), P3(4, 24 * sd, e), P3(-12, 48 * sd, t), P3(-8, 22 * sd, e), P3(-8, 3 * sd, 0)};
        r3d_.poly(wg, 5, col);
      }
    }
  }
}

void HdView::drawFireworks(const Camera &c, const Track &tr, double gy) {
  if (tr.secs.empty()) return;
  const double T = frame_ / 50.0, rx = std::cos(c.yaw), rz = -std::sin(c.yaw);   // droite de la caméra
  static const uint32_t COL[6] = {0xffff4030u, 0xff40ff60u, 0xff4080ffu, 0xffffd040u, 0xffff50e0u, 0xfff0f0ffu};
  auto hsh = [](uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; };
  const double period = 0.7;   // un tir toutes les 1,3 s, chacun vit 4 s (montée 1,2 s, gerbe 2,8 s)
  const int k1 = int(std::floor(T / period));
  for (int k = k1 - 9; k <= k1; k++) {
    if (k < 0) continue;
    const uint32_t h = hsh(uint32_t(k) * 2654435761u + 17u);
    if ((h & 7) == 0) continue;   // quelques trous dans le rythme
    const double age = T - k * period;
    if (age < 0 || age > 4.0) continue;
    // tiré à côté d'un point de la piste, en retrait (on en voit toujours quelques-uns près de soi)
    const int ns = int(tr.secs.size()), slot = k & 15;
    if (fwK_[slot] != k) { fwK_[slot] = k; fwSec_[slot] = (std::max(0, hint_) + int((h >> 3) % 17) - 4 + ns * 4) % ns; }   // un peu devant le joueur
    const bool fresh = fwK_[slot] == k && age < 0.2 && fwBoomK_[slot] != -2 - k;
    const Section &S = tr.secs[fwSec_[slot]];
    const double ang = (h & 1023) / 1024.0 * 2 * PI, rr = 2200 + ((h >> 10) & 255) * 8;
    const double bx = (S.lx + S.rx) / 2 + std::cos(ang) * rr, bz = (S.lz + S.rz) / 2 + std::sin(ang) * rr;
    const double by = gy + 1900 + ((h >> 18) & 255) * 4;
    const uint32_t col = COL[(h >> 26) % 6], col2 = COL[((h >> 26) + 2) % 6];
    {   // sons : sifflement au départ, détonation (retardée selon la distance) à l'éclatement
      const double dist = std::sqrt((bx - c.pos.x) * (bx - c.pos.x) + (by - c.pos.y) * (by - c.pos.y) + (bz - c.pos.z) * (bz - c.pos.z));
      const double g = std::clamp(2500.0 / std::max(dist, 1.0), 0.15, 1.0);
      auto push = [&](int type, double delay, double gain) {
        const unsigned w = fwEvW_.load(std::memory_order_relaxed);
        fwEv_[w & 31] = {type, delay, gain};
        fwEvW_.store(w + 1, std::memory_order_release);
      };
      if (fresh) { fwBoomK_[slot] = -2 - k; push(0, 0.0, g * 0.6); }
      if (age >= 1.2 && fwBoomK_[slot] != k) { fwBoomK_[slot] = k; push(1, dist / 9000.0, g); }
    }
    auto spark = [&](double x, double y, double z, double s, uint32_t cc) {
      Vec3 q[4] = {{x - rx * s, y, z - rz * s}, {x, y - s, z}, {x + rx * s, y, z + rz * s}, {x, y + s, z}};   // losange
      r3d_.poly(q, 4, cc);
    };
    r3d_.setEmissive(true);
    if (age < 1.2) {   // fusée qui monte avec sa traînée
      const double f = age / 1.2, y = gy + (by - gy) * (1 - (1 - f) * (1 - f));
      for (int i = 0; i < 6; i++) spark(bx, y - i * 60, bz, 26 - i * 3, 0xffffe0a0u);
    } else {
      const double t = age - 1.2, fade = std::max(0.0, 1.0 - t / 2.8);
      const int N = 130;
      const double sp = 650 + ((h >> 4) & 127) * 2.5;   // vitesse d'éclatement
      for (int i = 0; i < N; i++) {
        const uint32_t hi = hsh(h + uint32_t(i) * 7919u);
        const double u = (hi & 1023) / 1023.0 * 2 - 1, phi = ((hi >> 10) & 1023) / 1024.0 * 2 * PI, sq = std::sqrt(1 - u * u);
        const double tw = (t > 1.6 && ((hi >> 20) + int(T * 30)) % 3 == 0) ? 0.3 : 1.0;   // scintillement en fin de gerbe
        const uint32_t base = (i & 3) ? col : col2;
        for (int j = 0; j < 4; j++) {   // étincelle et sa traînée (positions un peu plus anciennes)
          const double tj = std::max(0.0, t - j * 0.07);
          const double dist = sp * (1 - std::exp(-tj * 1.6));   // freinage dans l'air
          const double x = bx + sq * std::cos(phi) * dist, z = bz + sq * std::sin(phi) * dist, y = by + u * dist - 120 * tj * tj;
          const double kj = (1.0 - j * 0.2) * (0.55 + 0.45 * fade) * tw;
          const uint32_t cc = j == 0 ? blendARGB(base, 0xffffffffu, 0.55 * fade) : base;   // cœur presque blanc
          spark(x, y, z, (j == 0 ? 40 : 30 - j * 5) * (0.45 + 0.55 * fade), shadeARGB(cc, kj));
          if (j == 0 && (i & 1)) {   // halo doux autour de l'étincelle
            const double g = 110 * (0.5 + 0.5 * fade);
            Vec3 o[8];
            for (int m = 0; m < 8; m++) { const double am = m * PI / 4; o[m] = {x + rx * std::cos(am) * g, y + std::sin(am) * g, z + rz * std::cos(am) * g}; }
            r3d_.polyAlpha(o, 8, base, float(0.16 * fade * tw));
          }
        }
      }
      if (t < 0.9) r3d_.addLight({bx, by, bz}, 9000 * (1 - t / 0.9));   // l'éclatement éclaire le circuit
    }
    r3d_.setEmissive(false);
  }
}

void HdView::drawSkids() {
  const double now = frame_ / 50.0, wet = params.weather == 1 || params.weather == 2;
  const bool snow = params.weather == 4;
  for (const Skid &s : skids_) {
    const double f = std::clamp(1.0 - (now - s.born) / 40.0, 0.0, 1.0) * s.k;   // s'efface en 40 s
    if (f < 0.02) continue;
    for (int w = 0; w < 2; w++) {
      const Vec3 &a = w ? s.r0 : s.l0, &b = w ? s.r1 : s.l1;
      double dx = b.x - a.x, dz = b.z - a.z; const double l = std::hypot(dx, dz);
      if (l < 1) continue;
      dx /= l; dz /= l;
      const double hw = 13;
      Vec3 q[4] = {{a.x - dz * hw, a.y, a.z + dx * hw}, {a.x + dz * hw, a.y, a.z - dx * hw}, {b.x + dz * hw, b.y, b.z - dx * hw}, {b.x - dz * hw, b.y, b.z + dx * hw}};
      if (snow) {   // sillon creusé gris-bleu, bourrelets de neige repoussée de chaque côté
        r3d_.polyAlpha(q, 4, 0xff6f7a8cu, float(0.55 * f));
        for (int sd = -1; sd <= 1; sd += 2) {
          const double i0 = hw * sd, i1 = (hw + 7) * sd;
          Vec3 m[4] = {{a.x - dz * i0, a.y + 0.5, a.z + dx * i0}, {a.x - dz * i1, a.y + 0.5, a.z + dx * i1}, {b.x - dz * i1, b.y + 0.5, b.z + dx * i1}, {b.x - dz * i0, b.y + 0.5, b.z + dx * i0}};
          r3d_.polyAlpha(m, 4, 0xfff6f8fcu, float(0.6 * f));
        }
      }
      else if (wet) r3d_.polyAlpha(q, 4, 0xff8a929cu, float(0.22 * f));   // eau chassée : trace plus claire
      else r3d_.polyAlpha(q, 4, 0xff0c0c0eu, float(0.5 * f));
    }
  }
}

void HdView::drawGrass(const Camera &c, const Track &tr, double gy) {
  (void)c;
  const int n = int(tr.secs.size());
  if (!n) return;
  if (grassTrack_ != &tr || grassN_ != tr.secs.size()) {   // masque (une fois par circuit) : où l'herbe pousse
    grassTrack_ = &tr; grassN_ = tr.secs.size();
    double x0 = 1e18, x1 = -1e18, z0 = 1e18, z1 = -1e18;
    for (const Section &s : tr.secs) {
      x0 = std::min({x0, double(s.lx), double(s.rx)}); x1 = std::max({x1, double(s.lx), double(s.rx)});
      z0 = std::min({z0, double(s.lz), double(s.rz)}); z1 = std::max({z1, double(s.lz), double(s.rz)});
    }
    x0 -= 7000; x1 += 7000; z0 -= 7000; z1 += 7000;
    const double cell = 40;
    const int mw = std::min(2048, int((x1 - x0) / cell) + 1), mh = std::min(2048, int((z1 - z0) / cell) + 1);
    const double cw = (x1 - x0) / mw, ch = (z1 - z0) / mh;
    grassMask_.assign(size_t(mw) * mh, 255);
    auto clearDisc = [&](double ax, double az, double bx, double bz, double r) {   // segment épaissi (capsule)
      const int i0 = std::max(0, int((std::min(ax, bx) - r - x0) / cw)), i1 = std::min(mw - 1, int((std::max(ax, bx) + r - x0) / cw));
      const int j0 = std::max(0, int((std::min(az, bz) - r - z0) / ch)), j1 = std::min(mh - 1, int((std::max(az, bz) + r - z0) / ch));
      const double dx = bx - ax, dz = bz - az, L2 = dx * dx + dz * dz;
      for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
          const double px = x0 + (i + 0.5) * cw, pz = z0 + (j + 0.5) * ch;
          const double t = L2 > 1e-9 ? std::clamp(((px - ax) * dx + (pz - az) * dz) / L2, 0.0, 1.0) : 0.0;
          const double ex = px - ax - dx * t, ez = pz - az - dz * t;
          if (ex * ex + ez * ez < r * r) grassMask_[size_t(j) * mw + i] = 0;
        }
    };
    for (int i = 0; i < n; i++) {   // route (plus large sous les rampes : murs et talus)
      const Section &A = tr.secs[i], &B = tr.secs[(i + 1) % n];
      const double raised = std::max({A.ly, A.ry, B.ly, B.ry}) > GROUND_RAW + 20 ? 1.0 : 0.0;
      const double hw = 0.5 * std::max(std::hypot(A.lx - A.rx, A.lz - A.rz), std::hypot(B.lx - B.rx, B.lz - B.rz));
      clearDisc((A.lx + A.rx) / 2, (A.lz + A.rz) / 2, (B.lx + B.rx) / 2, (B.lz + B.rz) / 2, hw + 120 + 260 * raised);
    }
    for (int t = 0; t < 8; t++)   // décor : tribunes, panneaux, arbres, parkings
      if (&tracks_[t] == &tr) {
        auto it = scenery_.find(t);
        if (it == scenery_.end()) it = scenery_.emplace(t, buildScenery(tracks_[t], params.density)).first;
        for (const SceneObj &o : it->second) {
          const double back = std::min(o.len * 0.45, 800.0);
          const double r = 140 + o.size * 80 + o.len * 0.15;
          const double lx = -o.fz, lz = o.fx;   // le long de la façade
          const double hl = o.len * 0.5;
          clearDisc(o.x - lx * hl, o.z - lz * hl, o.x + lx * hl, o.z + lz * hl, r);
          clearDisc(o.x - lx * hl - o.fx * back, o.z - lz * hl - o.fz * back, o.x + lx * hl - o.fx * back, o.z + lz * hl - o.fz * back, r);
          if (o.kind == SCENE_STAND) {   // parking Ultra derrière la tribune (voir drawScenery) : pas d'herbe sur l'enrobé
            const int rowsP = 1 + std::clamp(params.density, 1, 4) / 2;
            const double pd0 = 1100 - 240, pd1 = 1100 + (rowsP - 1) * 420 + 240;
            for (double d = pd0 + 60; d <= pd1 - 60 + 1; d += 120)
              clearDisc(o.x - lx * 720 - o.fx * d, o.z - lz * 720 - o.fz * d, o.x + lx * 720 - o.fx * d, o.z + lz * 720 - o.fz * d, 110);
          }
        }
      }
    for (int pass = 0; pass < 3; pass++) {   // bords adoucis : l'herbe se raréfie avant la route
      std::vector<uint8_t> b(grassMask_.size());
      for (int j = 0; j < mh; j++)
        for (int i = 0; i < mw; i++) {
          int s = 0, k = 0;
          for (int dj = -1; dj <= 1; dj++)
            for (int di = -1; di <= 1; di++) {
              const int x = i + di, y = j + dj;
              if (x >= 0 && y >= 0 && x < mw && y < mh) { s += grassMask_[size_t(y) * mw + x]; k++; }
            }
          b[size_t(j) * mw + i] = uint8_t(s / k);
        }
      grassMask_.swap(b);
    }
    for (auto &v : grassMask_) v = v < 90 ? 0 : uint8_t(std::min(255, (v - 90) * 255 / 165));   // jamais au ras de la route
    grassW_ = mw; grassH_ = mh; grassX0_ = x0; grassZ0_ = z0; grassCell_ = cw; grassVer_++;
  }
  Renderer3D::GrassField g;
  g.mask = grassMask_.data(); g.mw = grassW_; g.mh = grassH_; g.x0 = grassX0_; g.z0 = grassZ0_; g.cell = grassCell_;
  g.version = grassVer_; g.gy = gy; g.wind = std::min(1.0, wind_); g.time = frame_ / 50.0; g.on = true;
  r3d_.setGrass(g);
}

void HdView::drawBalloon(const Camera &c, const Track &tr, double gy, int which) {
  if (tr.secs.empty()) return;
  double x0 = 1e18, x1 = -1e18, z0 = 1e18, z1 = -1e18;
  for (auto &s : tr.secs) { x0 = std::min(x0, double(s.lx)); x1 = std::max(x1, double(s.lx)); z0 = std::min(z0, double(s.lz)); z1 = std::max(z1, double(s.lz)); }
  const double T = frame_ / 50.0, cxw = (x0 + x1) / 2, czw = (z0 + z1) / 2, rad = std::max(x1 - x0, z1 - z0) * 0.4 + 1800;
  const double a = T * 0.012 + which * PI;
  double bx = cxw + std::cos(a) * rad, bz = czw + std::sin(a) * rad, by = gy + 1100 + 260 * which + 120 * std::sin(T * 0.4 + which);
  const double R = 520, sway = 0.05 * std::sin(T * 0.7);
  static const uint32_t GORES[2][2] = {{0xffe8641cu, 0xfff4f0e4u}, {0xff2456b8u, 0xfff2d21cu}};
  const uint32_t *GORE = GORES[which & 1];
  const int N = 12;
  // enveloppe : anneaux (hauteur relative, rayon relatif) du bas vers le haut
  const double RING[6][2] = {{-1.05, 0.18}, {-0.6, 0.62}, {-0.1, 0.95}, {0.35, 1.0}, {0.75, 0.8}, {1.0, 0.0}};
  auto pt = [&](int r, int i) {
    const double ang = i * 2 * PI / N, rr = RING[r][1] * R, h = RING[r][0] * R;
    return Vec3{bx + std::cos(ang) * rr + h * sway, by + h, bz + std::sin(ang) * rr};
  };
  for (int r = 0; r < 5; r++)
    for (int i = 0; i < N; i++) {
      Vec3 q[4] = {pt(r, i), pt(r, i + 1), pt(r + 1, i + 1), pt(r + 1, i)};
      const Vec3 m{(q[0].x + q[2].x) / 2 - bx, (q[0].y + q[2].y) / 2 - by, (q[0].z + q[2].z) / 2 - bz};   // normale ≈ du centre vers la face
      if (m.x * (c.pos.x - q[0].x) + m.y * (c.pos.y - q[0].y) + m.z * (c.pos.z - q[0].z) <= 0) continue;
      const double lit = 0.75 + 0.3 * std::max(0.0, (m.x * 0.5 + m.y * 0.7 + m.z * 0.5) / (std::sqrt(m.x * m.x + m.y * m.y + m.z * m.z) + 1e-9));
      r3d_.poly(q, 4, shadeARGB(GORE[i & 1], lit));
    }
  // nacelle et cordes
  const double yb = by - 1.05 * R - 260, kx = bx - 1.3 * R * sway;
  { const double s = 70;
    Vec3 f[4][4] = {{{kx - s, yb, bz - s}, {kx + s, yb, bz - s}, {kx + s, yb + 90, bz - s}, {kx - s, yb + 90, bz - s}},
                    {{kx + s, yb, bz + s}, {kx - s, yb, bz + s}, {kx - s, yb + 90, bz + s}, {kx + s, yb + 90, bz + s}},
                    {{kx - s, yb, bz + s}, {kx - s, yb, bz - s}, {kx - s, yb + 90, bz - s}, {kx - s, yb + 90, bz + s}},
                    {{kx + s, yb, bz - s}, {kx + s, yb, bz + s}, {kx + s, yb + 90, bz + s}, {kx + s, yb + 90, bz - s}}};
    for (auto &q : f) r3d_.poly(q, 4, 0xff7a5430u); }
  for (int i = 0; i < 4; i++) {
    const double ang = i * PI / 2 + PI / 4;
    const Vec3 top = {bx + std::cos(ang) * 0.18 * R - 1.05 * R * sway, by - 1.05 * R, bz + std::sin(ang) * 0.18 * R};
    const Vec3 bot = {kx + std::cos(ang) * 95, yb + 90, bz + std::sin(ang) * 95};
    Vec3 q[4] = {bot, {bot.x + 6, bot.y, bot.z}, {top.x + 6, top.y, top.z}, top};
    r3d_.poly(q, 4, 0xff3a3028u);
  }
}

// Ultra : panneaux de virage (fond bleu, flèche blanche vers le sens du virage) à l'extérieur de
// l'entrée de chaque virage, au niveau de la route, sur un poteau qui descend jusqu'au sol
void HdView::drawCornerBoards(const Camera &c, const Track &tr, double hs, double gy) {
  const size_t n = tr.secs.size();
  if (n < 4) return;
  auto mid = [&](const Section &s) { return std::pair<double, double>{(s.lx + s.rx) * 0.5, (s.lz + s.rz) * 0.5}; };
  auto turnAt = [&](size_t i) {   // virage signé à la section i (< 0 : à droite)
    auto a = mid(tr.secs[i]), b = mid(tr.secs[(i + 1) % n]), d = mid(tr.secs[(i + 2) % n]);
    double d1x = b.first - a.first, d1z = b.second - a.second, d2x = d.first - b.first, d2z = d.second - b.second;
    double l1 = std::hypot(d1x, d1z), l2 = std::hypot(d2x, d2z);
    return l1 > 1 && l2 > 1 ? (d1x * d2z - d1z * d2x) / (l1 * l2) : 0.0;
  };
  for (size_t i = 0; i < n; i++) {
    const double t = turnAt(i);
    if (std::fabs(t) <= 0.03 || std::fabs(turnAt((i + n - 1) % n)) > 0.03) continue;   // entrée de virage seulement
    const Section &S = tr.secs[i], &Nx = tr.secs[(i + 1) % n];
    auto a = mid(S), b = mid(Nx);
    double fx = b.first - a.first, fz = b.second - a.second, fl = std::hypot(fx, fz);
    if (fl < 1) continue;
    fx /= fl; fz /= fl;
    const bool right = t < 0;
    // bord extérieur : gauche pour un virage à droite
    const double ex = right ? S.lx : S.rx, ez = right ? S.lz : S.rz, ey = (right ? S.ly : S.ry) * hs;
    const double rw = std::hypot(S.rx - S.lx, S.rz - S.lz);
    const double ox = (right ? S.lx - S.rx : S.rx - S.lx) / std::max(1.0, rw), oz = (right ? S.lz - S.rz : S.rz - S.lz) / std::max(1.0, rw);
    const double px = ex + ox * rw * 0.12, pz = ez + oz * rw * 0.12;   // un peu hors de la route
    const double dist = std::hypot(px - c.pos.x, pz - c.pos.z);
    if (dist > 30000) continue;
    const double bw = rw * 0.42, bh = rw * 0.28, y0 = ey + rw * 0.1, y1 = y0 + bh;
    if (dist < 14000) {   // mur de pneus noirs et blancs juste à l'extérieur du bord, à hauteur de la piste
      const double tr = rw * 0.055;
      for (int k = 0; k < 9; k++) {
        const double along = (k - 2) * tr * 2.05, outw = tr * 1.15;
        const double sx = ex + ox * outw + fx * along, sz = ez + oz * outw + fz * along;
        for (int lvl = 0; lvl < 3; lvl++) {
          const double ya = ey - tr * 0.2 + lvl * tr * 0.7, yb2 = ya + tr * 0.7;
          const uint32_t col = ((k + lvl) & 1) ? 0xfff0f0f0u : 0xff1a1a1au;
          Vec3 r0[8], r1[8];
          for (int e = 0; e < 8; e++) {
            const double a = e * PI / 4;
            r0[e] = {sx + std::cos(a) * tr, ya, sz + std::sin(a) * tr};
            r1[e] = {sx + std::cos(a) * tr, yb2, sz + std::sin(a) * tr};
          }
          for (int e = 0; e < 8; e++) {
            const int e2 = (e + 1) & 7;
            const double mx = (r0[e].x + r0[e2].x) / 2 - sx, mz = (r0[e].z + r0[e2].z) / 2 - sz;
            if (mx * (c.pos.x - r0[e].x) + mz * (c.pos.z - r0[e].z) <= 0) continue;
            Vec3 q[4] = {r0[e], r0[e2], r1[e2], r1[e]};
            r3d_.poly(q, 4, shadeARGB(col, 0.75 + 0.3 * std::max(0.0, (mx * 0.6 + mz * 0.6) / tr)));
          }
          if (lvl == 2) { Vec3 top[8]; for (int e = 0; e < 8; e++) top[e] = r1[7 - e]; r3d_.poly(top, 8, 0xff0c0c0cu); }
        }
      }
    }
    const double rx = fz, rz = -fx;   // droite du pilote qui arrive
    // poteau
    {
      const double w = rw * 0.02;
      Vec3 q[4] = {{px - rx * w, gy, pz - rz * w}, {px + rx * w, gy, pz + rz * w}, {px + rx * w, y0, pz + rz * w}, {px - rx * w, y0, pz - rz * w}};
      r3d_.poly(q, 4, 0xff8a8a8au);
    }
    const bool front = (c.pos.x - px) * -fx + (c.pos.z - pz) * -fz > 0;   // vu par le pilote qui arrive
    auto at = [&](double u, double v, double off) { return Vec3{px + rx * u * bw * 0.5 - fx * off, y0 + (v + 0.5) * bh, pz + rz * u * bw * 0.5 - fz * off}; };
    if (!front) { Vec3 q[4] = {at(1, -0.5, -2), at(-1, -0.5, -2), at(-1, 0.5, -2), at(1, 0.5, -2)}; r3d_.poly(q, 4, 0xff9a9a9au); continue; }
    { Vec3 q[4] = {at(-1, -0.5, 0), at(1, -0.5, 0), at(1, 0.5, 0), at(-1, 0.5, 0)}; r3d_.poly(q, 4, 0xfff2f2f2u); }          // cadre blanc
    { Vec3 q[4] = {at(-0.92, -0.42, 1), at(0.92, -0.42, 1), at(0.92, 0.42, 1), at(-0.92, 0.42, 1)}; r3d_.poly(q, 4, 0xff2456b8u); }   // fond bleu
    const double sg = right ? 1 : -1;   // flèche : deux branches en chevron, pointe vers le virage
    auto P2 = [&](double u, double v) { return at(u * sg, v, 2); };
    for (int k = -1; k <= 1; k += 2) {   // deux chevrons côte à côte
      const double o = k * 0.38;
      Vec3 up[4] = {P2(o - 0.2, 0.34), P2(o + 0.0, 0.34), P2(o + 0.24, 0.0), P2(o + 0.04, 0.0)};
      Vec3 dn[4] = {P2(o + 0.04, 0.0), P2(o + 0.24, 0.0), P2(o + 0.0, -0.34), P2(o - 0.2, -0.34)};
      if (!right) { std::swap(up[0], up[1]); std::swap(up[2], up[3]); std::swap(dn[0], dn[1]); std::swap(dn[2], dn[3]); }
      r3d_.poly(up, 4, 0xfff6f6f6u);
      r3d_.poly(dn, 4, 0xfff6f6f6u);
    }
  }
}

// ombre d'une voiture : rectangle sombre semi-transparent posé sur la route sous la voiture (chaque
// coin à la hauteur de la route), plus grand et plus pâle quand la voiture est en l'air
void HdView::addShadow(const OppPose &o, double hs, int track) {
  const Track &T = tracks_[track & 7];
  const int keepHint = hint_;
  double s;
  bool onRoad = surfaceRaw(T, o.x, o.z, o.yRaw, s);
  if (!onRoad || s > o.yRaw + 80) s = GROUND_RAW;   // hors de la route : ombre sur le sol
  const double height = o.yRaw - s;                 // hauteur brute au-dessus de la surface
  if (height < -120) { hint_ = keepHint; return; }
  const double up = std::max(0.0, height);
  const float alpha = float(0.55 * std::clamp(1 - up / 1400, 0.2, 1.0));
  const double grow = 1 + up / 2500, K = 0.55;
  double fx = o.fwd.x, fz = o.fwd.z, fl = std::hypot(fx, fz);
  if (fl < 1e-6) { hint_ = keepHint; return; }
  fx /= fl; fz /= fl;
  const double rx = fz, rz = -fx;   // droite de la voiture (à plat)
  const double W2 = 58 * K * grow, Z0 = -128 * K * grow, Z1 = 158 * K * grow;
  const double cxs[4] = {-W2, W2, W2, -W2}, czs[4] = {Z0, Z0, Z1, Z1};
  Vec3 q[4];
  for (int k = 0; k < 4; k++) {
    double x = o.x + rx * cxs[k] + fx * czs[k], z = o.z + rz * cxs[k] + fz * czs[k], y = s;
    double sc;
    if (onRoad && surfaceRaw(T, x, z, s, sc) && std::fabs(sc - s) < 300) y = sc;
    q[k] = {x, y * hs + 2.0, z};
  }
  hint_ = keepHint;
  r3d_.polyAlpha(q, 4, 0xff000000u, alpha);
}

void HdView::impactAt(double x, double yRaw, double z, int strength) {
  if (params.particles) spawnImpact({x, yRaw * params.hScale + 8, z}, strength, {0, 0, 0});
}

// choc : gerbe d'étincelles (vers le haut et dans le sens du choc) et bouffées de fumée
void HdView::spawnImpact(const Vec3 &at, int strength, const Vec3 &dir) {
  auto rnd = [&] { partSeed_ = partSeed_ * 1103515245u + 12345u; return double((partSeed_ >> 8) & 0xffff) / 65535.0; };
  const int sparks = std::clamp(6 + strength * 2, 6, 60), puffs = std::clamp(1 + strength / 6, 1, 6);
  for (int i = 0; i < sparks; i++) {
    double a = rnd() * 6.2831853, sp = 3 + rnd() * (4 + strength * 0.15);
    Vec3 v{std::cos(a) * sp + dir.x * 4, 2 + rnd() * 6, std::sin(a) * sp + dir.z * 4};
    float life = float(12 + rnd() * 18);
    particles_.push_back({{at.x + (rnd() - 0.5) * 30, at.y + rnd() * 6, at.z + (rnd() - 0.5) * 30}, v, life, life, float(0.7 + rnd() * 0.6), 0});
  }
  for (int i = 0; i < puffs; i++) {
    float life = float(45 + rnd() * 40);
    particles_.push_back({{at.x + (rnd() - 0.5) * 40, at.y + rnd() * 10, at.z + (rnd() - 0.5) * 40},
                          {(rnd() - 0.5) * 1.2, 0.6 + rnd() * 0.8, (rnd() - 0.5) * 1.2}, life, life, float(10 + rnd() * 8), 1});
  }
  if (particles_.size() > 600) particles_.erase(particles_.begin(), particles_.begin() + long(particles_.size() - 600));
}

void HdView::spawnSpray(const Vec3 &c, const Vec3 &f, const Vec3 &r, double speed, double dt, bool rearOnly) {
  if (speed < 2.5 || dt <= 0) return;
  auto rnd = [&] { partSeed_ = partSeed_ * 1103515245u + 12345u; return double((partSeed_ >> 8) & 0xffff) / 65535.0; };
  const double k = std::clamp((speed - 2.5) / 25.0, 0.0, 1.0);
  for (int wh = rearOnly ? 2 : 0; wh < 4; wh++) {
    const double ax = wh < 2 ? 95 : -95, sx = (wh & 1) ? 62 : -62;   // roues : avant / arrière, gauche / droite
    double cnt = k * 1.6 * dt * (wh < 2 ? 0.3 : 1.0);
    for (; cnt > 0; cnt -= 1) {
      if (cnt < 1 && rnd() > cnt) break;
      const Vec3 at{c.x + f.x * ax + r.x * sx, c.y + 4, c.z + f.z * ax + r.z * sx};
      const double back = speed * (0.25 + 0.2 * rnd()), side = (rnd() - 0.5) * 3 + ((wh & 1) ? 1.2 : -1.2);
      const Vec3 v{-f.x * back + r.x * side, 0.8 + rnd() * 1.6 * (0.5 + k), -f.z * back + r.z * side};
      float life = float(18 + rnd() * 16);
      particles_.push_back({at, v, life, life, float(5 + rnd() * 6 + 6 * k), 2});
    }
  }
  if (particles_.size() > 900) particles_.erase(particles_.begin(), particles_.begin() + long(particles_.size() - 900));
}

void HdView::spawnPuff(const Vec3 &at, const Vec3 &v, int kind, double size) {
  const float life = kind == 4 ? 60.f : 45.f;
  particles_.push_back({at, v, life, life, float(size), kind});
  if (particles_.size() > 900) particles_.erase(particles_.begin(), particles_.begin() + long(particles_.size() - 900));
}

void HdView::stepParticles(double dt) {
  for (auto &q : particles_) {
    q.p.x += q.v.x * dt; q.p.y += q.v.y * dt; q.p.z += q.v.z * dt;
    if (q.kind == 0) { q.v.y -= 0.9 * dt; q.v.x *= std::pow(0.97, dt); q.v.z *= std::pow(0.97, dt); }
    else if (q.kind == 4) { q.v.y -= 0.03 * dt; q.v.x *= std::pow(0.92, dt); q.v.z *= std::pow(0.92, dt); q.v.y *= std::pow(0.95, dt); q.size += float(1.5 * dt); }
    else if (q.kind == 5) { q.v.x *= std::pow(0.93, dt); q.v.z *= std::pow(0.93, dt); q.v.y = q.v.y * std::pow(0.97, dt) + 0.02 * dt; q.size += float(0.9 * dt); }
    else if (q.kind == 2) { q.v.y -= 0.14 * dt; q.v.x *= std::pow(0.9, dt); q.v.z *= std::pow(0.9, dt); q.size += float(0.55 * dt); }
    else { q.v.x *= std::pow(0.96, dt); q.v.z *= std::pow(0.96, dt); q.v.y *= std::pow(0.985, dt); q.size += float(0.5 * dt); }
    q.life -= float(dt);
  }
  particles_.erase(std::remove_if(particles_.begin(), particles_.end(), [](const Particle &q) { return q.life <= 0; }), particles_.end());
}

void HdView::drawParticles(const Camera &c) {
  const Vec3 R{std::cos(c.yaw), 0, -std::sin(c.yaw)};
  for (const auto &q : particles_) {
    const float f = q.life / q.maxLife;
    if (q.kind == 0) {   // étincelle : traînée du jaune au rouge
      Vec3 tail{q.p.x - q.v.x * 1.5, q.p.y - q.v.y * 1.5, q.p.z - q.v.z * 1.5};
      double w = q.size;
      Vec3 s[4] = {{q.p.x - R.x * w, q.p.y + w, q.p.z - R.z * w}, {q.p.x + R.x * w, q.p.y - w, q.p.z + R.z * w},
                   {tail.x + R.x * w * 0.4, tail.y - w * 0.4, tail.z + R.z * w * 0.4}, {tail.x - R.x * w * 0.4, tail.y + w * 0.4, tail.z - R.z * w * 0.4}};
      uint32_t g = uint32_t(120 + 135 * f), b = uint32_t(60 * f * f);
      r3d_.poly(s, 4, 0xff000000u | 0xff0000u | (g << 8) | b);
    } else {   // fumée : carré face à la caméra, gris, de plus en plus pâle
      // près de la caméra : de plus en plus transparente (pas de voile sur tout l'écran)
      const double dx = q.p.x - c.pos.x, dy = q.p.y - c.pos.y, dz = q.p.z - c.pos.z, dist = std::sqrt(dx * dx + dy * dy + dz * dz);
      const float near = q.kind >= 2 ? float(std::clamp((dist - 150) / 300, 0.0, 1.0)) : float(std::clamp((dist - 80) / 220, 0.0, 1.0));
      if (near <= 0) continue;
      double w = q.size;
      Vec3 s[8];   // bouffée : octogone face à la caméra
      for (int i = 0; i < 8; i++) {
        double a = i * 0.785398 + 0.39, cx = std::cos(a) * w, cy = std::sin(a) * w;
        s[i] = {q.p.x + R.x * cx, q.p.y + cy, q.p.z + R.z * cx};
      }
      if (q.kind == 2) r3d_.polyAlpha(s, 8, 0xffe8ecf0u, 0.30f * f * std::min(1.f, (1 - f) * 8) * near);   // bruine d'eau
      else if (q.kind == 4) r3d_.polyAlpha(s, 8, 0xffc4ac80u, 0.45f * f * std::min(1.f, (1 - f) * 6) * near);   // poussière
      else if (q.kind == 5) r3d_.polyAlpha(s, 8, 0xffe6e6e8u, 0.30f * f * std::min(1.f, (1 - f) * 6) * near);   // fumée de pneus
      else r3d_.polyAlpha(s, 8, 0xff9a9a9au, 0.45f * f * near);
    }
  }
}

// image de cockpit (proportions 320x200) agrandie à l'écran, avec l'étirement 16/9 du cockpit d'origine
void HdView::scaleCockpit(const HdImage &ck, std::vector<uint32_t> &dst, int W, int H, double s, double ox) {
  dst.clear();
  if (ck.px.empty()) return;
  dst.assign(size_t(W) * H, 0);
  {
    const double xa = 32, xb = 288, la = ox + xa * s, lb = ox + xb * s;
    std::vector<double> us(static_cast<size_t>(W));
    for (int x = 0; x < W; x++) {
      const double X = x + 0.5;
      us[size_t(x)] = X < la ? (la > 0 ? X / la * xa : 0) : X >= lb ? xb + (X - lb) / std::max(1.0, W - lb) * (320 - xb) : xa + (X - la) / s;
    }
    for (int y = 0; y < H; y++) {
      const double v = std::clamp((y + 0.5) / s / 200.0 * ck.h - 0.5, 0.0, ck.h - 1.0);
      const int v0 = int(v), v1 = std::min(v0 + 1, ck.h - 1);
      const double fv = v - v0;
      for (int x = 0; x < W; x++) {
        const double u = std::clamp(us[size_t(x)] / 320.0 * ck.w - 0.5, 0.0, ck.w - 1.0);
        const int u0 = int(u), u1 = std::min(u0 + 1, ck.w - 1);
        const double fu = u - u0;
        const uint32_t q[4] = {ck.px[size_t(v0) * ck.w + u0], ck.px[size_t(v0) * ck.w + u1], ck.px[size_t(v1) * ck.w + u0], ck.px[size_t(v1) * ck.w + u1]};
        const double wq[4] = {(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv};
        double acc[4] = {0, 0, 0, 0};
        for (int k = 0; k < 4; k++) {
          const double a = (q[k] >> 24) / 255.0 * wq[k];
          acc[0] += a; acc[1] += ((q[k] >> 16) & 255) * a; acc[2] += ((q[k] >> 8) & 255) * a; acc[3] += (q[k] & 255) * a;
        }
        if (acc[0] <= 0.004) continue;
        dst[size_t(y) * W + x] = uint32_t(std::min(255.0, acc[0] * 255)) << 24 | uint32_t(acc[1] / acc[0]) << 16 |
                                      uint32_t(acc[2] / acc[0]) << 8 | uint32_t(acc[3] / acc[0]);
      }
    }
  }
}

// cockpit fixe remplacé par hd/cockpit.png. Le cockpit du jeu reste la référence : là où il est
// comme au début de la course, on montre l'image HD ; ce qui a changé (fissure des dégâts, textes,
// sprites sans image HD) est dessiné par-dessus. Dans les afficheurs et la barre de vitesse, l'image
// HD sert de fond et les chiffres / la barre du jeu (pixels plus sombres ou plus clairs que le fond)
// sont posés dessus.
// images du cockpit à la taille de l'écran (de nouveau après F2 : images rechargées)
void HdView::scaleCockpitImages(int W, int H, double s, double ox) {
  const HdImage &ck = assets.cockpit;
  if (ckW_ != W || ckH_ != H || ckData_ != ck.px.data() || ckFrontData_ != assets.cockpitFront.px.data() ||
      ckBackData_ != assets.cockpitBack.px.data() || ckScaled_.size() != size_t(W) * H) {
    ckW_ = W; ckH_ = H; ckData_ = ck.px.data(); ckFrontData_ = assets.cockpitFront.px.data(); ckBackData_ = assets.cockpitBack.px.data();
    tubeTop_.clear(); crackHash_ = 0;
    scaleCockpit(ck, ckScaled_, W, H, s, ox);
    scaleCockpit(assets.cockpitFront, ckFront_, W, H, s, ox);
    scaleCockpit(assets.cockpitBack, ckBack_, W, H, s, ox);
  }
}

void HdView::blendImage(const std::vector<uint32_t> &img, uint32_t *out, size_t n) {
  if (img.size() != n) return;
  for (size_t i = 0; i < n; i++) {
    const uint32_t h = img[i], a = h >> 24;
    if (!a) continue;
    if (a >= 255) { out[i] = h; continue; }
    const uint32_t d = out[i];
    auto mix = [&](int sh) { return ((((h >> sh) & 255) * a + ((d >> sh) & 255) * (255 - a)) / 255) << sh; };
    out[i] = 0xff000000u | mix(16) | mix(8) | mix(0);
  }
}

void HdView::drawCockpitHd(const Machine &m, uint32_t *out, int W, int H, double s, double ox) {
  const HdImage &ck = assets.cockpit;
  scaleCockpitImages(W, H, s, ox);
  // cockpit en index de la palette du jeu (indépendant des fondus de couleurs) ; 255 : transparent
  uint32_t pal[16];
  int distinct = 0;
  for (int i = 0; i < 16; i++) {
    pal[i] = m.paletteARGB(i);
    bool seen = false;
    for (int j = 0; j < i; j++) seen |= pal[j] == pal[i];
    distinct += !seen;
  }
  ckIdx_.resize(overlay_.size());
  for (size_t i = 0; i < overlay_.size(); i++) {
    uint8_t k = 255;
    if (overlay_[i]) for (int j = 0; j < 16; j++) if (pal[j] == overlay_[i]) { k = uint8_t(j); break; }
    ckIdx_[i] = k;
  }
  // cockpit de référence (ce qui ne change pas pendant la course) : relevé peu après le départ, avec
  // une palette normale (pas pendant un fondu) ; relevé de nouveau s'il ne correspond plus (trop de
  // différences : écran pas encore complet au moment du relevé)
  if (ckRefFrames_ < 12) ckRefFrames_++;
  if (ckRefFrames_ >= 12 && ckRef_.size() != ckIdx_.size() && distinct >= 12) ckRef_ = ckIdx_;
  if (ckRef_.size() == ckIdx_.size()) {
    int diff = 0, tot = 0;
    for (int y = 150; y < 200; y++)   // tableau de bord (hors afficheurs) : ne doit presque pas changer
      for (int x = 0; x < 320; x += 2) { tot++; diff += ckIdx_[size_t(y) * 320 + x] != ckRef_[size_t(y) * 320 + x]; }
    if (diff * 5 > tot) { ckRef_.clear(); ckRefFrames_ = 0; }
  }
  const bool ref = ckRef_.size() == ckIdx_.size();
  const uint32_t skyC = pal[7];
  // afficheurs (2 lignes à gauche, 2 à droite) et barre de vitesse, en pixels de l'écran d'origine
  struct Zone { int x0, y0, x1, y1; uint32_t bg; };
  Zone zones[5] = {{37, 178, 86, 186, 0}, {37, 188, 86, 196, 0}, {234, 178, 283, 186, 0}, {234, 188, 283, 196, 0}, {96, 173, 225, 177, 0}};

  static uint8_t zoneOf[320 * 200];
  std::memset(zoneOf, 0, sizeof zoneOf);
  auto luma = [](uint32_t c) { return int((c >> 16) & 255) * 77 + int((c >> 8) & 255) * 150 + int(c & 255) * 29 >> 8; };
  for (int k = 0; k < 5; k++) {   // fond de la zone : couleur la plus fréquente
    Zone &z = zones[k];
    std::map<uint32_t, int> cnt;
    for (int y = z.y0; y < z.y1; y++)
      for (int x = z.x0; x < z.x1; x++) { cnt[overlay_[size_t(y) * 320 + x]]++; zoneOf[y * 320 + x] = uint8_t(k + 1); }
    int best = -1;
    for (auto &[c, n] : cnt) if (n > best) { best = n; z.bg = c; }
  }
  // emplacements des sprites remplacés par une image HD : rien de l'image d'origine n'y est remis
  static uint8_t hdSpr[320 * 200];
  std::memset(hdSpr, 0, sizeof hdSpr);
  for (const SpriteDraw &e : visible_)
    if (assets.sprite(e.id))
      for (int y = std::max(0, e.y); y < std::min(200, e.y + e.h); y++)
        for (int x = std::max(0, e.x); x < std::min(320, e.x + e.w); x++) hdSpr[y * 320 + x] = 1;
  // fissure du cadre (dégâts) : pixels changés dans la bande du haut, hors sprites HD autres que la barre
  // (23-28) ; redessinée sur le tube du cockpit HD par drawCrack, après les sprites
  crack_.assign(64000, 0);
  if (ref)
    for (int v = 0; v < CRACK_ROWS; v++)
      for (int u = 0; u < 320; u++) {
        const size_t i = size_t(v) * 320 + u;
        if (overlay_[i] && ckIdx_[i] != ckRef_[i]) crack_[i] = 1;
      }
  for (const SpriteDraw &e : visible_)
    if (assets.sprite(e.id) && (e.id < 23 || e.id > 28))
      for (int y = std::max(0, e.y); y < std::min(CRACK_ROWS, e.y + e.h); y++)
        for (int x = std::max(0, e.x); x < std::min(320, e.x + e.w); x++) crack_[size_t(y) * 320 + x] = 0;
  for (int y = 0; y < H; y++) {
    const int v = mapY_[y];
    const uint32_t *src = &overlay_[size_t(v) * 320];
    const uint8_t *rf = ref ? &ckRef_[size_t(v) * 320] : nullptr;
    const uint8_t *ci = &ckIdx_[size_t(v) * 320];
    const uint32_t *hd = &ckScaled_[size_t(y) * W];
    uint32_t *o = out + size_t(y) * W;
    for (int x = 0; x < W; x++) {
      const int u = mapX_[x];
      if (u < 0) continue;
      const uint32_t c = src[u], h = hd[x];
      const int zk = zoneOf[v * 320 + u];
      bool lowres;
      if (zk) lowres = c && c != zones[zk - 1].bg && std::abs(luma(c) - luma(zones[zk - 1].bg)) > 30;   // chiffres, barre
      else lowres = c && !hdSpr[v * 320 + u] && v >= CRACK_ROWS && (ref ? ci[u] != rf[u] : (h >> 24) == 0)   // changé depuis le début (ou hors de l'image HD)
                    && !(c == skyC && v < 150);   // fond bleu des messages (couleur du ciel d'origine) : le ciel HD reste visible
      if (h >> 24) {
        const uint32_t a = h >> 24, d = o[x];
        if (a >= 255) o[x] = h;
        else {
          auto mix = [&](int sh) { return ((((h >> sh) & 255) * a + ((d >> sh) & 255) * (255 - a)) / 255) << sh; };
          o[x] = 0xff000000u | mix(16) | mix(8) | mix(0);
        }
      }
      if (lowres) o[x] = c;
    }
  }
}

bool HdView::renderSpectator(const Machine &m, int track, int follow, uint32_t *out, int W, int H) {
  if (ghosts.empty() || tracks_.empty()) return false;
  if (track < 0) track = snaps_.empty() ? 0 : snaps_.back().track;   // circuit de la dernière course
  follow = std::clamp(follow, 0, int(ghosts.size()) - 1);
  const Ghost &g = ghosts[size_t(follow)];
  if (!g.pose.valid) return false;
  const double HS = params.hScale, gy = GROUND_RAW * HS;
  const double dtF = specFrame_ ? std::clamp(double(frame_ - specFrame_), 0.0, 10.0) : 0;   // trames émulées depuis l'image précédente
  specFrame_ = frame_;
  specT_ += dtF / 50.0;
  // voiture suivie : posée sur la route (même correction que pour l'affichage des fantômes)
  double ty = g.pose.yRaw;
  {
    const int keepHint = hint_;
    double sv;
    if (surfaceRaw(tracks_[track & 7], g.pose.x, g.pose.z, ty, sv) && sv > ty && sv - ty < 260) ty = sv;
    hint_ = keepHint;
  }
  const Vec3 target{g.pose.x, ty * HS + 40, g.pose.z};
  // tribune la plus proche de la voiture ; on n'en change que si une autre est nettement plus proche
  // (et au plus toutes les 3 s) : pas de va-et-vient de la caméra
  auto it = scenery_.find(track & 7);
  if (it == scenery_.end()) it = scenery_.emplace(track & 7, buildScenery(tracks_[track & 7], params.density)).first;
  const std::vector<SceneObj> &sc = it->second;
  auto standDist = [&](int i) { return std::hypot(sc[size_t(i)].x - target.x, sc[size_t(i)].z - target.z); };
  int best = -1;
  for (int i = 0; i < int(sc.size()); i++)
    if (sc[size_t(i)].kind == SCENE_STAND && (best < 0 || standDist(i) < standDist(best))) best = i;
  bool jump = false;
  if (best >= 0 && (specStand_ < 0 || specStand_ >= int(sc.size()) || sc[size_t(specStand_)].kind != SCENE_STAND ||
                    (best != specStand_ && specT_ > 3 && standDist(best) < 0.7 * standDist(specStand_)))) {
    jump = specStand_ != best;
    specStand_ = best; specT_ = 0;
  }
  Camera c;
  if (specStand_ >= 0 && specStand_ < int(sc.size()) && params.scenery) {
    // place en haut des gradins, en face de la voiture le long de la tribune (regard au-dessus du public) ;
    // les routes sont souvent surélevées : quand la voiture roule plus haut que les gradins, la caméra
    // monte sur le devant du toit de la tribune pour voir la piste par-dessus ses murs
    const SceneObj &o = sc[size_t(specStand_)];
    const double ax = o.fz, az = -o.fx, hl = o.len / 2;
    const double a = std::clamp((target.x - o.x) * ax + (target.z - o.z) * az, -hl + 80, hl - 80);
    const double seatY = gy + 40 + 6 * 55 + 70;                         // dernier rang, assis
    const double wantH = std::clamp(target.y + 380, seatY, gy + 2600);   // au-dessus de la route de la voiture
    if (jump || specH_ <= 0) specH_ = wantH;
    else specH_ += (wantH - specH_) * (1 - std::pow(0.96, dtF));
    const double up = std::clamp((specH_ - seatY) / 200, 0.0, 1.0);    // 0 : dans les gradins, 1 : sur le toit
    const double depth = 6 * 95 + 40 + (-70 - (6 * 95 + 40)) * up;
    c.pos = {o.x + ax * a - o.fx * depth, specH_, o.z + az * a - o.fz * depth};
  } else {
    // pas de tribune (décor coupé) : caméra de bord de piste, en hauteur, à côté de la voiture
    c.pos = {target.x + g.pose.right.x * 2600 - g.pose.fwd.x * 1200, target.y + 900, target.z + g.pose.right.z * 2600 - g.pose.fwd.z * 1200};
    jump = true;
  }
  const double dx = target.x - c.pos.x, dy = target.y - c.pos.y, dz = target.z - c.pos.z, dh = std::hypot(dx, dz);
  const double yaw = std::atan2(dx, dz), pitch = std::atan2(dy, std::max(1.0, dh));
  // zoom : la voiture garde une taille lisible quand elle s'éloigne (comme une caméra de télévision)
  const double zoom = std::clamp(dh / 1100.0, 1.0, 6.0);
  if (jump || specZoom_ <= 0) { specYaw_ = yaw; specPitch_ = pitch; specZoom_ = zoom; }
  else {   // visée lissée (la caméra suit la voiture sans à-coups)
    const double k = 1 - std::pow(0.82, dtF);
    specYaw_ += std::remainder(yaw - specYaw_, 2 * PI) * k;
    specPitch_ += (pitch - specPitch_) * k;
    specZoom_ += (zoom - specZoom_) * (1 - std::pow(0.95, dtF));
  }
  c.yaw = specYaw_; c.pitch = specPitch_; c.roll = 0;
  const double s = H / 200.0;
  c.focal = params.focal * s * specZoom_; c.focalY = c.focal * params.aspect; c.cx = W / 2.0; c.cy = H / 2.0; c.nearZ = 2;
  useRacePal_ = true;
  {   // particules (chocs des autres voitures) : avancées comme en course
    stepParticles(dtF);
  }
  drawWorld(c, track, out, W, H, m, nullptr);
  useRacePal_ = false;
  return true;
}

void HdView::render(const Machine &m, double t, uint32_t *out, int W, int H) {
  const double s = H / 200.0, ox = (W - 320 * s) / 2;
  // fin de course (épave, victoire) : le jeu ne calcule plus la course mais montre encore le
  // cockpit (messages, attente avant le menu) ; on reste en HD, scène figée, tant qu'il est là
  bool held = false;
  if (!racing() && !snaps_.empty() && ckRef_.size() == 64000) {
    static uint32_t st[320 * 200];
    m.screenARGB(st);
    uint32_t pal[16];
    for (int i = 0; i < 16; i++) pal[i] = m.paletteARGB(i);
    int same = 0, tot = 0;
    for (int y = 160; y < 200; y += 2)
      for (int x = 0; x < 320; x += 3) {
        const uint8_t r = ckRef_[size_t(y) * 320 + x];
        if (r == 255) continue;
        tot++; same += st[y * 320 + x] == pal[r];
      }
    held = tot > 200 && same * 100 >= tot * 85;
  }
  held_ = held;
  if (!racing() && !held) {
    ckRefFrames_ = 0; ckRef_.clear();   // cockpit HD : nouvelle référence à la prochaine course
    // hors course : écran d'origine agrandi, centré
    static uint32_t st[320 * 200];
    m.screenARGB(st);
    std::fill(out, out + size_t(W) * H, 0xff000000u);
    for (int y = 0; y < H; y++) {
      int sy = std::min(199, int(y / s));
      for (int x = std::max(0, int(ox)); x < std::min(W, int(ox + 320 * s)); x++)
        out[size_t(y) * W + x] = st[sy * 320 + std::min(319, int((x - ox) / s))];
    }
    return;
  }
  if (racing())   // palette de la course, gardée pour la vue spectateur (le jeu revient ensuite à ses menus)
    for (int i = 0; i < 16; i++) { racePal_[i] = m.paletteARGB(i); racePalOk_ = true; }
  double T = playTime(t);
  wind_ += (windTarget_ - wind_) * 0.08;   // lissé (affichage à 60 i/s)
  Pose p = poseAt(T);
  if (viewSide != 0) { p.x += std::cos(p.yaw) * viewSide; p.z -= std::sin(p.yaw) * viewSide; }   // vue décalée sur le côté
  int track = snaps_.back().track;
  OppPose opp = opponentAt(T);
  {   // suspensions de l'adversaire : les roues ne passent jamais sous la route (ni sous le sol hors
      // piste) ; ce qui dépasse, et le choc de la réception, enfonce la caisse qui remonte ensuite
    const double dt = oppSquatT_ < 0 ? 0 : std::clamp(T - oppSquatT_, 0.0, 4.0);
    oppSquatT_ = T;
    oppSquat_ *= std::pow(0.72, dt);
    if (opp.valid) {
      const int keepHint = hint_;
      double s, floor = GROUND_RAW;
      if (surfaceRaw(tracks_[track & 7], opp.x, opp.z, opp.yRaw, s) && s - opp.yRaw < 260) floor = s;
      hint_ = keepHint;
      const double pen = floor - opp.yRaw;
      if (pen > 0) {
        opp.yRaw = floor;
        oppSquat_ = std::max(oppSquat_, std::min(14.0, std::max(0.0, pen - 10) * params.hScale / 0.55 * 0.6));
      }
      for (const Snap &sn : snaps_)   // réception d'un saut : compression selon la violence du choc
        if (sn.oppImpact > 0 && sn.t <= T && T - sn.t < 2) oppSquat_ = std::max(oppSquat_, std::min(14.0, sn.oppImpact * 0.4));
      opp.squat = oppSquat_;
    }
  }
  {   // particules (étincelles, fumée) : avancées selon le temps écoulé, en trames
    double dt = partT_ < 0 ? 0 : std::clamp(T - partT_, 0.0, 4.0);
    partT_ = T;
    stepParticles(dt);
    for (const Snap &sn : snaps_)   // l'adversaire retombe brutalement : étincelles quand on le voit toucher la route
      if (sn.oppImpact > 0 && sn.t <= T && sn.t > oppImpactT_) {
        oppImpactT_ = sn.t;
        if (params.particles && opp.valid && T - sn.t < 30)
          spawnImpact({opp.x, opp.yRaw * params.hScale + 8, opp.z}, sn.oppImpact, opp.fwd);
      }
    if (params.particles && params.ultra && (params.weather == 1 || params.weather == 2) && Renderer3D::gpu()) {   // gerbes d'eau sous la pluie
      if (opp.valid && sprayOpp_.valid && oppAir_ < 40) {
        const double sp = std::hypot(opp.x - sprayOpp_.x, opp.z - sprayOpp_.z) / std::max(dt, 1e-3);
        if (sp < 200) spawnSpray({opp.x, opp.yRaw * params.hScale, opp.z}, opp.fwd, opp.right, sp, dt, true);
      }
      const Vec3 own{p.x, p.y * params.hScale / 0.5, p.z};
      if (sprayOwnOk_) {
        const double sp = std::hypot(own.x - sprayOwn_.x, own.z - sprayOwn_.z) / std::max(dt, 1e-3);
        const double sy = std::sin(p.yaw), cy = std::cos(p.yaw);
        if (sp < 200 && std::fabs(own.y - sprayOwn_.y) < 60) spawnSpray(own, {sy, 0, cy}, {cy, 0, -sy}, sp, dt, false);
      }
      sprayOwn_ = own; sprayOwnOk_ = true;
    } else sprayOwnOk_ = false;
    sprayOpp_ = opp;
    if (params.ultra && Renderer3D::gpu() && racing() && dt > 0) {   // traces de pneus : dérapage (la voiture ne va pas où elle pointe) ou réception
      const Vec3 own{p.x, p.y * params.hScale / 0.5, p.z};
      const double sy = std::sin(p.yaw), cy = std::cos(p.yaw);
      Vec3 L{own.x - sy * 95 - cy * 62, 0, own.z - cy * 95 + sy * 62}, R{own.x - sy * 95 + cy * 62, 0, own.z - cy * 95 - sy * 62};
      int onRoad = 0;
      for (Vec3 *w : {&L, &R}) {   // posée sur la route (ou sur le sol à côté), juste au-dessus pour rester visible
        double yr = 0;
        const double g = GROUND_RAW * params.hScale;
        const bool on = surfaceRaw(tracks_[track & 7], w->x, w->z, p.y * 2, yr) && yr * params.hScale > g - 40;
        onRoad += on;
        w->y = (on ? std::max(g, yr * params.hScale) : g) + 1.5;
      }
      double k = 0;
      if (skidOk_) {
        const double vx = own.x - skidPos_.x, vz = own.z - skidPos_.z, v = std::hypot(vx, vz), sp = v / dt;
        const bool ground = std::fabs(own.y - skidPos_.y) < 25 * dt + 4;   // pas en l'air
        if (sp > 12 && sp < 200 && ground) {
          const double slip = 1.0 - std::fabs((vx * sy + vz * cy) / v);   // 0 : droit devant, 1 : en travers
          k = std::clamp((slip - 0.015) / 0.06, 0.0, 1.0);
        }
        if (ownImpact_ > 0) skidLand_ = 12;   // réception : gomme écrasée sur quelques trames
        if (skidLand_ > 0 && ground) { k = std::max(k, 0.9); skidLand_ -= dt; }
        // temps sec : poussière hors piste (et à la réception sur l'herbe), fumée des pneus qui dérapent sur la route
        if (params.particles && (params.weather == 0 || params.weather >= 3) && ground) {   // neige : gerbes de poudreuse
          auto rnd = [&] { partSeed_ = partSeed_ * 1103515245u + 12345u; return double((partSeed_ >> 8) & 0xffff) / 65535.0; };
          const double sp = std::hypot(own.x - skidPos_.x, own.z - skidPos_.z) / dt;
          const Vec3 back{-sy, 0, -cy};
          for (const Vec3 *w : {&L, &R}) {
            double n = 0; int kind = 4; double size = 30;
            if (onRoad == 0 && sp > 8 && sp < 200) n = std::clamp((sp - 8) / 40.0, 0.0, 1.0) * 1.3 * dt;
            if (onRoad == 0 && ownImpact_ > 0) n += 10;
            if (onRoad > 0 && k > 0.3) { n = k * 1.1 * dt; kind = 5; size = 14; }
            if (params.weather == 4) { kind = 5; size *= 1.3; if (onRoad == 0) n *= 1.5; }   // poudreuse blanche
            for (; n > 0; n -= 1) {
              if (n < 1 && rnd() > n) break;
              const double bk = sp * (0.15 + 0.15 * rnd());
              spawnPuff({w->x + (rnd() - 0.5) * 30, w->y + 6, w->z + (rnd() - 0.5) * 30},
                        {back.x * bk + (rnd() - 0.5) * 3, 0.5 + rnd() * (kind == 4 ? 1.6 : 0.9), back.z * bk + (rnd() - 0.5) * 3}, kind, size + rnd() * 10);
            }
          }
        }
        const double jump = std::hypot(L.x - skidL_.x, L.z - skidL_.z);
        const bool snowTrack = params.weather == 4 && params.ultra && ground && jump > 1.5;   // neige : sillons permanents
        if (snowTrack) {
          k = std::max(k, 0.7);
          if (params.particles) {   // fine poudre soulevée par les roues
            auto rnd = [&] { partSeed_ = partSeed_ * 1103515245u + 12345u; return double((partSeed_ >> 8) & 0xffff) / 65535.0; };
            const double sp = jump / dt;
            for (const Vec3 *w : {&L, &R})
              if (sp > 10 && rnd() < std::min(1.0, sp / 60.0) * 0.5 * dt)
                spawnPuff({w->x + (rnd() - 0.5) * 20, w->y + 4, w->z + (rnd() - 0.5) * 20}, {-sy * sp * 0.1 + (rnd() - 0.5) * 2, 0.6 + rnd() * 0.8, -cy * sp * 0.1 + (rnd() - 0.5) * 2}, 5, 12 + rnd() * 8);
          }
        }
        if (k > 0.05 && jump < 400) skids_.push_back({skidL_, L, skidR_, R, float(frame_ / 50.0), float(k)});
        while (skids_.size() > 1500 || (!skids_.empty() && frame_ / 50.0 - skids_.front().born > 40)) skids_.pop_front();
      }
      skidL_ = L; skidR_ = R; skidPos_ = own; skidYaw_ = p.yaw; skidOk_ = true;
    } else if (!racing()) { skidOk_ = false; skids_.clear(); }
    shock_ *= std::pow(0.88, dt);
    boostFx_ += ((boosting && racing() ? 1.0 : 0.0) - boostFx_) * (1 - std::pow(0.85, dt));
    if (ownImpact_ > 0) shock_ = std::max(shock_, std::min(1.0, ownImpact_ / 22.0));
    if (ownImpact_ > 0) {   // choc de notre voiture : gerbe devant le capot
      const double sy = std::sin(p.yaw), cy = std::cos(p.yaw);
      if (params.particles)
        spawnImpact({p.x + sy * 120, p.y * params.hScale / 0.5 + 6, p.z + cy * 120}, ownImpact_, {sy, 0, cy});
      ownImpact_ = 0;
    }
  }
  {   // roues de l'adversaire : distance parcourue depuis l'image précédente, dans le sens de la marche
    double step = 0;
    if (opp.valid && oppPrev_.valid) {
      double dx = opp.x - oppPrev_.x, dy = (opp.yRaw - oppPrev_.yRaw) * params.hScale, dz = opp.z - oppPrev_.z;
      step = dx * opp.fwd.x + dy * opp.fwd.y + dz * opp.fwd.z;
      if (std::fabs(step) > 400) step = 0;   // saut (grue, nouveau départ)
    }
    // rotation réelle (distance / rayon) affichée jusqu'à 0,2 rad par image : au-delà, les sculptures
    // défileraient à l'envers (effet stroboscopique) ; la vitesse en plus se traduit en flou
    const double CAP = 0.2, dphi = step / (25 * 0.55);
    oppRollStep_ = std::clamp(dphi, -CAP, CAP);
    oppRollContrast_ = std::clamp(1 - (std::fabs(dphi) - CAP) / 4, 0.6, 1.0);
    oppRoll_ = std::fmod(oppRoll_ + oppRollStep_, 2 * PI * 1000);
    oppPrev_ = opp;
  }
  const_cast<Machine &>(m).hideOpponentPixels(opp.valid);
  renderScene(p, track, out, W, H, params.focal * s, ox + params.cx * s, params.cy * s, m, &opp);
  if (!params.cockpit) return;
  overlay_.resize(320 * 200);
  m.overlayARGB(overlay_.data(), assets.sprites().empty() && !params.builtinFlames ? nullptr : &visible_);
  if (mapW_ != W || mapH_ != H) {
    mapW_ = W; mapH_ = H;
    mapX_.assign(W, -1); mapY_.assign(H, -1);
    // 16/9 : la partie centrale (fenêtre, x 32..287) garde l'échelle ; les montants et les bords
    // du tableau de bord sont étirés jusqu'aux bords de l'image
    const double xa = 32, xb = 288, la = ox + xa * s, lb = ox + xb * s;
    for (int x = 0; x < W; x++) {
      double X = x + 0.5, u;
      if (X < la) u = la > 0 ? X / la * xa : 0;
      else if (X >= lb) u = xb + (X - lb) / std::max(1.0, W - lb) * (320 - xb);
      else u = xa + (X - la) / s;
      mapX_[x] = std::clamp(int(u), 0, 319);
    }
    for (int y = 0; y < H; y++) mapY_[y] = std::min(199, int((y + 0.5) / s));
  }
  {   // grue : chaînes (19-22) vues il y a moins d'une seconde (elles ne sont pas dans toutes les images)
    // bouts de chaîne restés au-dessus du moteur (y >= 120) sans le reste de la chaîne : la grue est
    // partie (course à plusieurs : le jeu les laisse dessinés) ; ni dessinés, ni comptés pour la grue
    bool upper = false;
    for (const SpriteDraw &e : visible_) upper |= e.id >= 19 && e.id <= 22 && e.y < 120;
    if (!upper)
      visible_.erase(std::remove_if(visible_.begin(), visible_.end(), [](const SpriteDraw &e) { return e.id >= 19 && e.id <= 22; }), visible_.end());
    bool chains = false;
    for (const SpriteDraw &e : visible_) chains |= e.id >= 19 && e.id <= 22;
    craneHold_ = chains ? 60 : std::max(0, craneHold_ - 1);
  }
  if (std::getenv("SCR_SPRLOG")) {   // test : sprites visibles (quand la liste change)
    static std::string last; std::string l;
    for (const SpriteDraw &e : visible_) l += std::to_string(e.id) + "@" + std::to_string(e.x) + "," + std::to_string(e.y) + " ";
    if (l != last) { last = l; std::fprintf(stderr, "sprites t=%.0f : %s\n", T, l.c_str()); }
  }
  // ordre des sprites : celui du jeu, sauf priorité des images ; plan < 0 (roues) sous le cockpit
  std::stable_sort(visible_.begin(), visible_.end(), [&](const SpriteDraw &a, const SpriteDraw &b) { return spriteLayer(a.id) < spriteLayer(b.id); });
  if (!assets.cockpit.px.empty()) {   // fond du cockpit (cockpit_fond.png) : sous les roues, cache la route
    scaleCockpitImages(W, H, s, ox);
    blendImage(ckBack_, out, size_t(W) * H);
  }
  if (!assets.sprites().empty()) drawSprites(m, out, W, H, s, ox, T, -1000, -1, false);
  if (!assets.cockpit.px.empty()) drawCockpitHd(m, out, W, H, s, ox);
  else
    for (int y = 0; y < H; y++) {
      const uint32_t *src = &overlay_[mapY_[y] * 320];
      uint32_t *o = out + size_t(y) * W;
      for (int x = 0; x < W; x++) {
        int u = mapX_[x];
        if (u >= 0 && src[u]) o[x] = src[u];
      }
    }
  // sprites remplacés par les images du dossier hd/ : plan >= 0 au-dessus du cockpit
  if (assets.sprites().empty() && !params.builtinFlames) { drawCockpitFront(out, W, H); return; }
  drawSprites(m, out, W, H, s, ox, T, 0, 1000, true);
  drawPanelText(out, W, H);
  if (!assets.cockpit.px.empty()) drawCrack(out, W, H, s);
}

// fissure du cadre : la bande du haut de l'écran d'origine (barre de 0 à 16) est replacée sur le tube
// du cockpit HD, colonne par colonne (haut et bas du tube relevés dans cockpit.png)
void HdView::drawCrack(uint32_t *out, int W, int H, double s) {
  const HdImage &ck = assets.cockpit;
  if (crack_.size() != 64000 || ck.px.empty()) return;
  bool any = false;
  for (int i = 0; i < CRACK_ROWS * 320 && !any; i++) any = crack_[size_t(i)];
  if (!any) return;
  if (tubeTop_.size() != 320) {   // tube du haut : rangées opaques sous le haut de l'image, par colonne d'origine
    tubeTop_.assign(320, -1); tubeBot_.assign(320, -1);
    for (int u = 0; u < 320; u++) {
      const int cx = std::min(ck.w - 1, int((u + 0.5) * ck.w / 320));
      const int lim = std::min(ck.h, int(30.0 * ck.h / 200));
      int a = -1, b = -1;
      for (int y = 0; y < lim; y++) {
        const bool op = (ck.px[size_t(y) * ck.w + cx] >> 24) > 128;
        if (op && a < 0) a = y;
        if (!op && a >= 0) { b = y; break; }
      }
      if (a >= 0) { tubeTop_[size_t(u)] = a * 200.0 / ck.h; tubeBot_[size_t(u)] = (b < 0 ? lim : b) * 200.0 / ck.h; }
    }
  }
  // tracé de la fissure : pixels sombres du jeu (le trait), colonne par colonne
  auto lum = [](uint32_t c) { return int((c >> 16) & 255) * 77 + int((c >> 8) & 255) * 150 + int(c & 255) * 29 >> 8; };
  uint64_t h = 1469598103934665603ull ^ uint64_t(W) * 31 ^ uint64_t(H) * 131;
  for (int i = 0; i < CRACK_ROWS * 320; i++)
    if (crack_[size_t(i)] && lum(overlay_[size_t(i)]) < 80) h = (h ^ uint64_t(i + 1)) * 1099511628211ull;
  if (h != crackHash_ || crackW_ != W || crackH_ != H) {
    crackHash_ = h; crackW_ = W; crackH_ = H;
    crackY1_ = std::min(H, int(32 * s));
    crackD_.assign(size_t(W) * crackY1_, 1e9f); crackL_.assign(size_t(W) * crackY1_, 1e9f);
    const double ox = (W - 320 * s) / 2, xa = 32, xb = 288, la = ox + xa * s, lb = ox + xb * s;
    auto fx = [&](double u) { return u < xa ? u / xa * la : u >= xb ? lb + (u - xb) / (320 - xb) * (W - lb) : la + (u - xa) * s; };
    // point (colonne u, rangée v de la barre d'origine) -> pixel HD posé sur le tube du cockpit HD
    auto P = [&](double u, double v, double &X, double &Y) {
      const int c = std::clamp(int(u), 0, 319);
      const double t0 = tubeTop_[size_t(c)], t1 = tubeBot_[size_t(c)];
      X = fx(u); Y = (t0 + std::clamp(v / CRACK_ROWS, 0.0, 1.0) * (t1 - t0)) * s;
    };
    std::vector<std::vector<std::pair<double, double>>> lines;   // tracés en pixels HD
    {   // milieu du trait par colonne, lissé (pas d'escalier de pixels), coupé aux interruptions
      std::vector<double> mid(320, -1);
      for (int u = 0; u < 320; u++) {
        if (tubeTop_[size_t(u)] < 0) continue;
        double sv = 0; int n = 0;
        for (int v = 0; v < CRACK_ROWS; v++)
          if (crack_[size_t(v) * 320 + u] && lum(overlay_[size_t(v) * 320 + u]) < 80) { sv += v + 0.5; n++; }
        if (n) mid[size_t(u)] = sv / n;
      }
      std::vector<std::pair<double, double>> cur;
      for (int u = 0; u <= 320; u++) {
        const bool have = u < 320 && mid[size_t(u)] >= 0;
        if (!have) {
          // trou d'une colonne : on continue le tracé ; plus long : nouveau tracé
          if (u < 319 && mid[size_t(u + 1)] >= 0 && !cur.empty()) continue;
          if (cur.size() > 1) lines.push_back(cur);
          cur.clear();
          continue;
        }
        double sv = 0, sw = 0;
        for (int d = -3; d <= 3; d++) {
          const int c = u + d;
          if (c < 0 || c >= 320 || mid[size_t(c)] < 0) continue;
          const double w = 4 - std::abs(d);
          sv += mid[size_t(c)] * w; sw += w;
        }
        double X, Y;
        P(u + 0.5, sv / sw, X, Y);
        if (cur.empty()) { double X0, Y0; P(u, sv / sw, X0, Y0); cur.push_back({X0, Y0}); }
        cur.push_back({X, Y});
      }
    }
    // tracé irrégulier : segments recoupés tous les ~3 px et décalés (bruit à deux échelles)
    auto hash = [](uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return (x >> 8) / double(1 << 24) - 0.5; };
    const double k = s / 5.4;   // épaisseur à l'échelle de l'écran
    uint32_t seed = 1;
    auto stamp = [&](std::vector<float> &D, double ax, double ay, double bx, double by, double R) {
      const int x0 = std::max(0, int(std::min(ax, bx) - R)), x1 = std::min(W - 1, int(std::max(ax, bx) + R) + 1);
      const int y0 = std::max(0, int(std::min(ay, by) - R)), y1 = std::min(crackY1_ - 1, int(std::max(ay, by) + R) + 1);
      const double dx = bx - ax, dy = by - ay, l2 = std::max(1e-9, dx * dx + dy * dy);
      for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
          const double px = x + 0.5 - ax, py = y + 0.5 - ay, t = std::clamp((px * dx + py * dy) / l2, 0.0, 1.0);
          const float d = float(std::hypot(px - t * dx, py - t * dy));
          float &o = D[size_t(y) * W + x];
          if (d < o) o = d;
        }
    };
    for (auto &ln : lines) {
      std::vector<std::pair<double, double>> pts;
      for (size_t i = 0; i + 1 < ln.size(); i++) {
        const double ax = ln[i].first, ay = ln[i].second, bx = ln[i + 1].first, by = ln[i + 1].second;
        const int nsub = std::max(1, int(std::hypot(bx - ax, by - ay) / (3 * k)));
        for (int j = 0; j < nsub; j++) pts.push_back({ax + (bx - ax) * j / nsub, ay + (by - ay) * j / nsub});
      }
      pts.push_back(ln.back());
      for (size_t i = 1; i + 1 < pts.size(); i++) {
        const double n1 = hash(seed++) * 3.0 * k, n2 = hash(uint32_t(i / 3) * 977u + 7) * 3.2 * k;
        pts[i].second += n1 + n2; pts[i].first += hash(seed++) * 0.8 * k;
      }
      for (size_t i = 0; i + 1 < pts.size(); i++) {
        stamp(crackD_, pts[i].first, pts[i].second, pts[i + 1].first, pts[i + 1].second, 7 * k);
        stamp(crackL_, pts[i].first, pts[i].second + 1.7 * k, pts[i + 1].first, pts[i + 1].second + 1.7 * k, 2 * k);
        // petites ramifications aux cassures du tracé
        if (hash(seed++) > 0.36) {
          const double ang = (hash(seed++) > 0 ? 1 : -1) * (0.6 + hash(seed++) * 0.6) + 1.5708, len = (3 + (hash(seed++) + 0.5) * 6) * k;
          stamp(crackD_, pts[i].first, pts[i].second, pts[i].first + std::cos(ang) * len * 0.5, pts[i].second + std::sin(ang) * len, 7 * k);
        }
      }
    }
  }
  // rendu : creux sombre autour (enfoncement), fente noire nette au centre, liseré clair dessous
  // (peinture écaillée) ; seulement sur le tube du cockpit HD
  const double k = s / 5.4;
  for (int y = 0; y < crackY1_; y++) {
    uint32_t *o = out + size_t(y) * W;
    const float *D = &crackD_[size_t(y) * W], *Lh = &crackL_[size_t(y) * W];
    for (int x = 0; x < W; x++) {
      const double d = D[x] / k, dl = Lh[x] / k;
      if (d > 7 && dl > 2) continue;
      const int u = mapX_[x];
      if (u < 0 || tubeTop_[size_t(u)] < 0) continue;
      const double vo = (y + 0.5) / s;
      if (vo < tubeTop_[size_t(u)] || vo >= tubeBot_[size_t(u)]) continue;
      double r = (o[x] >> 16) & 255, g = (o[x] >> 8) & 255, b = o[x] & 255;
      const double shade = 1 - 0.55 * std::exp(-(d / 4.0) * (d / 4.0));     // creux
      r *= shade; g *= shade; b *= shade;
      const double hl = std::clamp(1.1 - dl / 0.9, 0.0, 1.0) * std::clamp((d - 0.9) / 0.6, 0.0, 1.0) * 0.55;   // liseré clair
      r += (235 - r) * hl; g += (200 - g) * hl; b += (195 - b) * hl;
      const double core = std::clamp(1.3 - d / 1.0, 0.0, 1.0);          // fente
      r += (18 - r) * core; g += (6 - g) * core; b += (6 - b) * core;
      o[x] = 0xff000000u | uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b);
    }
  }
}


// sprites remplacés par les images du dossier hd/ (ordre du jeu, sauf priorité des images), de plan
// lo à hi ; front : la partie avant du cockpit passe avant le premier sprite de plan >= 1
void HdView::drawSprites(const Machine &m, uint32_t *out, int W, int H, double s, double ox, double T, int lo, int hi, bool front) {
  const double xa = 32, xb = 288, la = ox + xa * s, lb = ox + xb * s;
  auto fx = [&](double u) { return u < xa ? u / xa * la : u >= xb ? lb + (u - xb) / (320 - xb) * (W - lb) : la + (u - xa) * s; };
  bool frontDone = !front;
  const bool crane = craneHold_ > 0;   // voiture soulevée par la grue : les roues ne tournent pas
  for (const SpriteDraw &e : visible_) {
    const int lay = spriteLayer(e.id);
    if (lay < lo || lay > hi) continue;
    if (!frontDone && lay >= 1) { drawCockpitFront(out, W, H); frontDone = true; }   // après les roues, avant le moteur
    bool flameId = std::find(std::begin(FLAME_IDS), std::end(FLAME_IDS), e.id) != std::end(FLAME_IDS);
    // flammes : images du dossier hd/ seulement si demandé (d'anciennes versions y laissaient les leurs)
    int id = e.id;
    if (id <= 5) {   // roues : pendant la grue, dernière image avant la grue
      int &fz = wheelFrozen_[id <= 2 ? 0 : 1];
      if (crane) { if (fz < 0) fz = id; id = fz; }
      else fz = id;
    } else if (id >= 37 && id <= 48 && crane) {
      // morceaux de pneu (rebond des roues) : le jeu les fait apparaître et disparaître pendant la
      // grue ; roues entières, immobiles
      continue;
    }
    const HdSprite *spr = flameId && !params.flameImages ? nullptr : spriteFor(id, m);
    if (!spr && flameId && params.builtinFlames) {
      // image d'animation choisie par le jeu (6/7/49 à gauche, 8/9/50 à droite), à sa place exacte
      drawFlame(e.id, fx(e.x), e.y * s, s, m, out, W, H);
      continue;
    }
    if (!spr) continue;
    double x0 = fx(e.x - spr->padL * e.w), x1 = fx(e.x + e.w * (1 + spr->padR)), y0 = (e.y - spr->padT * e.h) * s,
           y1 = (e.y + e.h * (1 + spr->padB)) * s;
    // échelle autour du point d'ancrage, puis décalage (en pixels d'origine)
    double cx = (x0 + x1) / 2, w2 = (x1 - x0) / 2 * spr->scale, h = (y1 - y0) * spr->scale;
    double ay = spr->anchor == 0 ? y0 : spr->anchor == 1 ? y1 : (y0 + y1) / 2;
    double ny0 = spr->anchor == 0 ? ay : spr->anchor == 1 ? ay - h : ay - h / 2;
    // vent : les flammes se couchent vers l'extérieur (l'arrière de la voiture). Flammes calculées :
    // images préparées par niveau de vent ; images du dossier hd/ : cisaillement et aplatissement
    bool flame = std::find(std::begin(FLAME_IDS), std::end(FLAME_IDS), e.id) != std::end(FLAME_IDS);
    double wk = (spr->wind >= 0 ? spr->wind : flame ? 1.0 : 0.0) * wind_;
    double side = e.x + e.w / 2 < 160 ? -1 : 1;
    bool baked = spr->windLevels > 1;
    double squash = baked ? 1 : 1 - 0.3 * std::min(1.0, wk);
    double top = ny0 + h * (1 - squash);
    HdAssets::draw(*spr, T / 50.0 * (1 + 0.8 * wk), cx - w2 + spr->dx * s, top + spr->dy * s, cx + w2 + spr->dx * s,
                   ny0 + h + spr->dy * s, out, W, H, baked ? 0 : side * 0.55 * wk, wk);
  }
  if (!frontDone) drawCockpitFront(out, W, H);
}

// plan d'un sprite remplacé : réglage de l'image (layer), sinon flammes 2, le reste 0
int HdView::spriteLayer(int id) const {
  if (const HdSprite *p = assets.sprite(id)) return p->layer;
  return std::find(std::begin(FLAME_IDS), std::end(FLAME_IDS), id) != std::end(FLAME_IDS) ? 2 : 0;
}

// partie avant du cockpit (hd/cockpit_avant.png), mélangée par-dessus l'image
// panneau des messages (sprite 51 : PRESS FIRE, ...) remplacé par une image HD : le texte que le jeu
// écrit dessus (pixels nettement plus sombres ou plus clairs que le fond du panneau) est reposé
// par-dessus l'image
void HdView::drawPanelText(uint32_t *out, int W, int H) {
  if (!assets.sprite(51) || overlay_.size() != 64000) return;
  auto luma = [](uint32_t c) { return int((c >> 16) & 255) * 77 + int((c >> 8) & 255) * 150 + int(c & 255) * 29 >> 8; };
  for (const SpriteDraw &e : visible_) {
    if (e.id != 51) continue;
    const int x0 = std::max(0, e.x + 4), y0 = std::max(0, e.y + 4), x1 = std::min(320, e.x + e.w - 4), y1 = std::min(200, e.y + e.h - 4);
    if (x1 <= x0 || y1 <= y0) continue;
    std::map<uint32_t, int> cnt;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) cnt[overlay_[size_t(y) * 320 + x]]++;
    uint32_t bg = 0; int best = -1;
    for (auto &[c, n] : cnt) if (n > best) { best = n; bg = c; }
    for (int y = 0; y < H; y++) {
      const int v = mapY_[y];
      if (v < y0 || v >= y1) continue;
      for (int x = 0; x < W; x++) {
        const int u = mapX_[x];
        if (u < x0 || u >= x1) continue;
        const uint32_t c = overlay_[size_t(v) * 320 + u];
        if (c && c != bg && (bg == 0 || std::abs(luma(c) - luma(bg)) > 30)) out[size_t(y) * W + x] = c;
      }
    }
  }
}

void HdView::drawCockpitFront(uint32_t *out, int W, int H) { blendImage(ckFront_, out, size_t(W) * H); }

}  // namespace scr

