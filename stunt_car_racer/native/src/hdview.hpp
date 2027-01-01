// hdview.hpp — mode HD (touche F1) : la scène 3D est redessinée en haute définition et en 16/9
// à partir de l'état du jeu d'origine (voiture, circuit), interpolée entre deux ticks de la
// logique (8,33 Hz) pour un affichage fluide ; le cockpit d'origine est incrusté par-dessus.
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "crowd.hpp"
#include "hdassets.hpp"
#include "machine.hpp"
#include "render3d.hpp"
#include "scenery.hpp"
#include "track.hpp"

namespace scr {

struct Pose { double x, y, z, yaw, pitch, roll; };

// voiture adverse : position (unités de géométrie, hauteur brute) et repère (droite, haut, avant)
struct OppPose {
  bool valid = false;
  double x = 0, yRaw = 0, z = 0;
  Vec3 right{1, 0, 0}, fwd{0, 0, 1};
  double squat = 0;   // suspensions : enfoncement de la caisse sur les roues (unités voiture)
};

// réglages de la caméra, exprimés en pixels de l'écran d'origine (320×200)
struct HdParams {
  double focal = 259, cx = 153.2, cy = 82.3;   // projection d'origine (calée sur le jeu)
  double aspect = 0.895;                       // focale verticale / horizontale
  double eyeSide = -4, pitchOffset = -0.0056, yawOffset = 0;     // décalage latéral de l'œil, inclinaison de la caméra (rad)
  double hScale = 0.261;                    // hauteur brute -> unités de géométrie
  double eyeUp = 34, eyeFwd = -27;          // œil par rapport à la voiture (calé sur les bords de route d'origine, 4 circuits)
  int pitchSign = 1, rollSign = 1;
  bool cockpit = true;                     // incruster le cockpit d'origine
  double interpDelay = 0.75;               // retard d'affichage en ticks (interpolation ; 0,75 : bords de route proches de l'original en roulant, mouvement fluide)
  double minClearance = 18;                // l'œil reste au moins à cette hauteur au-dessus de la route
  bool builtinFlames = true;               // flammes du boost : sprites d'origine agrandis en HD
  bool flameImages = false;                // utiliser les images de flammes du dossier hd/ (sinon ignorées)
  bool opponent3D = true;                  // voiture adverse redessinée en 3D (sinon : pixels d'origine)
  bool highDetail = false;                 // détails élevés (F5) : sols et voiture texturés, roues rondes
  bool antialias = true;                   // lissage des bords (FXAA) de la scène 3D
  bool shadows = true;                     // ombres sous les voitures (posées sur la route, même en l'air)
  bool particles = true;                   // étincelles et fumée aux chocs et réceptions brutales
  bool scenery = true;                     // décor autour des circuits : tribunes, panneaux, arbres
  int density = 1;                         // densité du décor, 1 à 4 (arbres, panneaux, tribunes, voitures garées)
  bool sky = true;                         // ciel dégradé avec soleil et nuages (sinon couleur unie d'origine)
  bool ultra = false;                      // graphismes Ultra : herbe, asphalte, bordures de virage, brume de distance
  int timeOfDay = 0;                       // Ultra sur carte graphique : 0 cycle jour/nuit, 1 jour, 2 crépuscule, 3 nuit
  int weather = 0;                         // Ultra sur carte graphique : 0 sec, 1 pluie, 2 orage, 3 brouillard
};

class HdView {
 public:
  explicit HdView(const Machine &m);
  HdParams params;
  int clampCount = 0;
  HdAssets assets;
  // charge les images de remplacement (dossier hd/) et demande à la machine de suivre ces sprites
  int loadAssets(Machine &m, const std::string &dir);
  // circuits changés en cours de jeu (d'origine <-> TNT) : tracés et décor recalculés
  void setTracks(const Machine &m);
  void setDensity(int d) { if (d != params.density) { params.density = d; scenery_.clear(); crowdTrack_ = -1; } }
  // encouragements des tribunes (décor HD) ajoutés à une trame de son ; volume 0 à 2
  void mixCrowd(int16_t *pcm, size_t n, int rate, double volume);
  // pluie (Ultra, carte graphique) : averse et chuintement des pneus sur la piste mouillée
  bool raining() const;
  bool snowing() const;
  void mixWind(int16_t *pcm, size_t n, int rate, double volume);   // neige : vent en rafales
  double flash() const { return flash_; }
  bool boosting = false;   // turbo enclenché (touche), pour l'onde de chaleur devant les échappements   // éclair en cours (0 à 1)
  bool fireworksOn() const { return fwActive_.load() > 0; }
  void mixFireworks(int16_t *pcm, size_t n, int rate, double volume);   // sifflements, détonations et crépitements
  void mixRain(int16_t *pcm, size_t n, int rate, double volume);
  bool crowdWav = false;   // hd/foule.wav chargé   // nombre d'images où l'œil a été remonté au-dessus de la route

  // à appeler après chaque trame émulée
  void afterFrame(const Machine &m);
  // vrai si une course est en cours (physique active récemment)
  bool racing() const;
  bool raceShown() const { return racing() || held_; }   // course en cours, ou fin de course encore affichée
  double now() const { return frame_; }    // trames émulées depuis le début
  double delay() const { return params.interpDelay * tickPeriod_; }
  // horloge de lecture : toujours croissante, rattrape en douceur l'instant visé (t - retard)
  double playTime(double t);
  // image W×H ; t = instant d'affichage en trames émulées (avec fraction)
  void render(const Machine &m, double t, uint32_t *out, int W, int H);
  // pose interpolée à l'instant t (trames)
  Pose poseAt(double t) const;
  static Pose poseFromState(const uint8_t *st);   // 18 octets à partir de $10AC2
  // rendu de la seule scène, avec une projection donnée en pixels de sortie
  void renderScene(const Pose &p, int track, uint32_t *out, int W, int H, double focal, double cx, double cy, const Machine &m,
                   const OppPose *opp = nullptr);
  OppPose opponentAt(double t) const;
  // spectateur (course à plusieurs, après un abandon ou l'arrivée) : vue depuis la tribune du décor la
  // plus proche de la voiture suivie (ghosts[follow]), tournée vers elle ; sans tribune, caméra de
  // bord de piste ; track < 0 : circuit de la dernière course. Faux s'il n'y a aucune voiture à suivre.
  bool renderSpectator(const Machine &m, int track, int follow, uint32_t *out, int W, int H);
  void resetSpectator() { specStand_ = -1; specT_ = 0; }

  // course à plusieurs : voitures des autres joueurs (fantômes : dessinées, sans collision),
  // remplies par l'appelant avant render() ; render() calcule la place de leur nom à l'écran
  struct Ghost {
    OppPose pose; std::string name; bool boost = false; double sx = 0, sy = 0, dist = 0; bool onScreen = false; uint32_t id = 0;
    int impact = 0; double impactStamp = 0;   // dernier choc signalé par ce joueur : force (1-63) et numéro (0-3)
  };
  std::vector<Ghost> ghosts;
  double viewSide = 0;   // décalage latéral de la vue (+ : à droite) : départ de la grue du côté de sa place
  // voiture d'un joueur (état de la physique, comme poseFromState) -> repère de voiture affichable
  OppPose ghostFromPose(const Pose &p) const;
  // étincelles et fumée à ce point (x, z : unités du monde ; yRaw : hauteur brute), force 1 à 63
  void impactAt(double x, double yRaw, double z, int strength);
  void stepParticles(double dt);   // dt en trames (60 par seconde)

 private:
  // hauteur brute de la route sous (x, z), la plus proche de yRef ; faux hors de la route
  bool surfaceRaw(const Track &t, double x, double z, double yRef, double &y);
  int hint_ = -1;
  double eyeLift_ = 0;   // remontée de l'œil au-dessus de la route (lissée)
  struct Snap { double t; Pose p; int track; OppPose opp; int oppImpact = 0; };   // oppImpact : l'adversaire retombe (force)
  OppPose opponentFromGame(const Machine &m, int track);
  double oppY_ = 0, oppVy_ = 0, oppAir_ = 0, oppPx_ = 0, oppPz_ = 0;   // hauteur, vitesse verticale, hauteur au-dessus de la route
  double oppRaw_ = 0; int oppStale_ = 0;   // hauteur lue dans le jeu, nombre d'états où elle n'a pas bougé
  int oppImpact_ = 0;                // atterrissage brutal vu au dernier état
  double oppImpactT_ = -1;           // dernier atterrissage déjà montré (étincelles)
  // roues de l'adversaire : distance parcourue (unités du monde) -> angle de rotation
  double oppRoll_ = 0, oppRollStep_ = 0, oppRollContrast_ = 1;   // angle affiché, pas par image, netteté
  OppPose oppPrev_;
  bool held_ = false;   // fin de course : scène figée encore affichée
  CrowdSound crowd_;
  std::vector<CrowdSound::Source> crowdSrc_; int crowdTrack_ = -1;
  double oppSquat_ = 0, oppSquatT_ = -1;   // suspensions de l'adversaire : compression, temps de jeu
  struct GhostWheels { OppPose prev; double roll = 0; double impactStamp = -1; };   // roues (et chocs) de chaque autre joueur
  std::map<uint32_t, GhostWheels> ghostWheels_;
  bool oppHave_ = false;
  void addCar(const OppPose &o, double hs, const Machine &m, bool closed = false);
  // monde 3D (ciel, sol, décor, circuit, voitures, particules) vu par la caméra c
  void drawWorld(const Camera &c, int track, uint32_t *out, int W, int H, const Machine &m, const OppPose *opp);
  // palette : celle du jeu pendant la course ; en spectateur (le jeu est revenu à ses menus), la
  // dernière palette de course
  uint32_t racePal_[16] = {};
  bool racePalOk_ = false, useRacePal_ = false;
  uint32_t palOf(const Machine &m, int i) const { return useRacePal_ && racePalOk_ ? racePal_[i & 15] : m.paletteARGB(i); }
  int specStand_ = -1;                       // tribune du spectateur (indice dans le décor du circuit)
  double specYaw_ = 0, specPitch_ = 0, specZoom_ = 1, specT_ = 0, specH_ = 0;   // visée et hauteur lissées, temps passé à cette tribune
  uint32_t specFrame_ = 0;
  struct Tuft { float x, z, ph, h; };
  std::vector<uint8_t> grassMask_; int grassW_ = 0, grassH_ = 0; double grassX0_ = 0, grassZ0_ = 0, grassCell_ = 1; unsigned grassVer_ = 0;
  const Track *grassTrack_ = nullptr; size_t grassN_ = 0;   // herbe 3D (calculée à la première vue du circuit)
  std::map<int, std::vector<SceneObj>> scenery_;   // décor de chaque circuit (calculé à la première vue)
  void drawScenery(const Camera &c, int track, double hs);
  void drawCornerBoards(const Camera &c, const Track &tr, double hs, double gy);
  void drawBalloon(const Camera &c, const Track &tr, double gy, int which);
  void drawBirds(const Camera &c, double gy);
  void drawFireworks(const Camera &c, const Track &tr, double gy);   // Ultra, carte graphique, nuit : feux d'artifice qui éclairent la scène
  void drawSkids();
  void drawBirds(const Camera &c, const Track &tr, double gy);
  void drawRainSplashes(const Camera &c, const Track &tr);   // Ultra, carte graphique : traces de pneus sur la piste
  void drawGrass(const Camera &c, const Track &tr, double gy);   // Ultra, carte graphique : touffes d'herbe en 3D qui ondulent
  void drawCockpitHd(const Machine &m, uint32_t *out, int W, int H, double s, double ox);
  void drawCockpitFront(uint32_t *out, int W, int H);
  void drawCrack(uint32_t *out, int W, int H, double s);
  static constexpr int CRACK_ROWS = 16;              // barre du haut de l'écran d'origine (fissure des dégâts)
  std::vector<uint8_t> crack_;                       // pixels de fissure de l'image d'origine
  std::vector<double> tubeTop_, tubeBot_;
  // fissure HD : distance de chaque pixel de la bande du tube au tracé (et au liseré clair), recalculée
  // quand la fissure change
  uint64_t crackHash_ = 0; int crackW_ = 0, crackH_ = 0, crackY1_ = 0;
  std::vector<float> crackD_, crackL_;            // tube du haut du cockpit HD, par colonne d'origine
  int craneHold_ = 0;                                // grue active (images restantes)
  int wheelFrozen_[2] = {-1, -1};                    // grue : image de roue figée (droite 0-2, gauche 3-5)
  void drawSprites(const Machine &m, uint32_t *out, int W, int H, double s, double ox, double T, int lo, int hi, bool front);
  int spriteLayer(int id) const;
  static void scaleCockpit(const HdImage &ck, std::vector<uint32_t> &dst, int W, int H, double s, double ox);   // closed : flanc gauche dessiné aussi
  void addFlames(const OppPose &o, double hs, int seed);   // flammes du boost d'une voiture fantôme
  void addShadow(const OppPose &o, double hs, int track);   // ombre portée sur la route (ou le sol)
  // particules : étincelles (opaques, en traînée) et fumée (semi-transparente)
  struct Particle { Vec3 p, v; float life, maxLife, size; int kind; };
  std::vector<Particle> particles_;
  double partT_ = -1;
  int ownDamage_ = -1, ownImpact_ = 0;   // dégâts de la voiture du joueur ($10939-$1093B) : nouveaux chocs
  uint32_t partSeed_ = 12345;
  void spawnImpact(const Vec3 &at, int strength, const Vec3 &dir);
  void spawnPuff(const Vec3 &at, const Vec3 &v, int kind, double size);   // poussière (4) ou fumée de pneus (5)
  // gerbes d'eau des roues sous la pluie (avant : direction de la voiture, droite, vitesse en unités par trame)
  void spawnSpray(const Vec3 &center, const Vec3 &fwd, const Vec3 &right, double speed, double dt, bool rearOnly);
  OppPose sprayOpp_; Vec3 sprayOwn_{0, 0, 0}; bool sprayOwnOk_ = false;
  struct Skid { Vec3 l0, l1, r0, r1; float born, k; };
  std::deque<Skid> skids_; Vec3 skidL_{}, skidR_{}, skidPos_{}; double skidYaw_ = 0; bool skidOk_ = false; double skidLand_ = 0;   // traces de pneus
  double elevNow_ = 45;   // hauteur du soleil de la trame (degrés)
  int fwK_[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}, fwSec_[16] = {};   // feux d'artifice : section de la piste près du joueur au tir
  int fwBoomK_[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  // sons des feux d'artifice : file (image -> son), type 0 sifflement, 1 détonation
  struct FwEv { int type; double delay, gain; };
  FwEv fwEv_[32] = {}; std::atomic<unsigned> fwEvW_{0}; unsigned fwEvR_ = 0;
  struct FwVoice { int type = -1; double delay = 0, gain = 0, t = 0, ph = 0, lp = 0, lp2 = 0; };
  FwVoice fwV_[8]; uint32_t fwSeed_ = 31337; std::atomic<int> fwActive_{0};
  double shock_ = 0, boostFx_ = 0;   // effets de caméra : choc récent, chaleur du turbo (lissée)
  double flash_ = 0, nextBolt_ = -1, boltT_ = -1, boltAz_ = 0; uint32_t boltSeed_ = 777;   // orage : éclair (force, prochain, début, direction)
  double thunderDelay_ = -1, thunderGain_ = 0, thunderEnv_ = 0, thunderLp_ = 0, thunderLp2_ = 0, thunderCrack_ = 0; int thunderPending_ = 0;
  double windGain_ = 0, windGust_ = 0.5, windGustT_ = 0.5, windLow_[2] = {0, 0}, windBand_[2] = {0, 0}, windBand2_[2] = {0, 0}; uint32_t windSeed_ = 99u;
  uint32_t rainSeed_ = 99991; double rainLp_ = 0, rainLp2_ = 0, rainHp_ = 0, rainHpIn_ = 0, tyreLp_ = 0, tyreBp_ = 0, dropEnv_ = 0, dropPh_ = 0, dropF_ = 0, rainGain_ = 0;
  void drawParticles(const Camera &c);
  uint32_t flameTick_ = 0;
  std::vector<Track> tracks_;
  // tracé en mémoire (le jeu le modifie : pont-levis de DRAW BRIDGE) : copie de la zone, image redécodée
  std::vector<uint8_t> liveTrack_;
  Bytes liveImage_;
  void followLiveTrack(const Machine &m);
  std::deque<Snap> snaps_;
  uint32_t lastTicks_ = 0, lastTickFrame_ = 0, frame_ = 0;
  bool pendingSnap_ = false;
  double tickPeriod_ = 7;              // retard d'affichage (trames)
  std::deque<double> intervals_;
  double playT_ = -1e9, lastT_ = 0;
  Renderer3D r3d_;
  std::vector<uint32_t> overlay_;
  std::vector<SpriteDraw> visible_;
  // flammes du boost en HD, calculées à partir des sprites d'origine (mises en cache par échelle)
  struct FlameImg { double scale = 0, ox = 0, oy = 0; int w = 0, h = 0; std::vector<float> px; };   // a, r, g, b prémultipliés
  std::map<int, FlameImg> flames_;
  const FlameImg &flameFor(int id, double s, const Machine &m);
  void drawFlame(int id, double x0, double y0, double s, const Machine &m, uint32_t *out, int W, int H);
  double windTarget_ = 0, wind_ = 0;   // vent relatif (0 à l'arrêt, 1 à pleine vitesse)
  const HdSprite *spriteFor(int id, const Machine &m);
  std::vector<int> mapX_, mapY_;
  // cockpit HD (hd/cockpit.png) : image agrandie à l'écran, cockpit d'origine au début de la course
  std::vector<uint32_t> ckScaled_, ckFront_, ckBack_;
  std::vector<uint8_t> ckRef_, ckIdx_;   // cockpit de référence et cockpit actuel, en index de palette
  int ckW_ = 0, ckH_ = 0, ckRefFrames_ = 0;
  const uint32_t *ckData_ = nullptr, *ckFrontData_ = nullptr, *ckBackData_ = nullptr;
  void scaleCockpitImages(int W, int H, double s, double ox);
  void drawPanelText(uint32_t *out, int W, int H);
  static void blendImage(const std::vector<uint32_t> &img, uint32_t *out, size_t n);
  int mapW_ = 0, mapH_ = 0;
};

}  // namespace scr
