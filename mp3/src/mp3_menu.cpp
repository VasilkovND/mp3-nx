// ZL + ZR + Minus opens the port's graphics overlay. While open it consumes gamepad input.
// Graphics options apply live except resolution, which the game reads at startup.

#include "mp3_menu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/input/filtro_mando.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/ui/superposicion.h>

#include "mp3_resolution.h"

REXCVAR_DECLARE(bool, mp3_shaders_ligeros);
REXCVAR_DECLARE(double, mp3_lod_peds);
REXCVAR_DECLARE(bool, mp3_sin_particulas);
REXCVAR_DECLARE(bool, mp3_sin_tela);
REXCVAR_DECLARE(bool, mp3_sin_caras);
REXCVAR_DECLARE(bool, nfsmw_nativo_pcf_barato);
REXCVAR_DEFINE_BOOL(mp3_lod_multitud, true, "MP3",
                    "Permite LOD de personajes mas temprano bajo carga sostenida de geometria de multitud");
REXCVAR_DECLARE(double, mp3_exposicion);  // defined in mp3_gpu.cpp: the tonemap's Exposures scale

#if defined(__SWITCH__)
#include <switch.h>
#endif

namespace mp3::menu {
namespace {

#if defined(__SWITCH__)
constexpr uint64_t kCombinacion = HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Minus;
constexpr uint64_t kIzquierda = HidNpadButton_Left | HidNpadButton_StickLLeft;
constexpr uint64_t kDerecha = HidNpadButton_Right | HidNpadButton_StickLRight;
constexpr uint64_t kArriba = HidNpadButton_Up | HidNpadButton_StickLUp;
constexpr uint64_t kAbajo = HidNpadButton_Down | HidNpadButton_StickLDown;
constexpr uint64_t kAceptar = HidNpadButton_A;
constexpr uint64_t kCerrar = HidNpadButton_B;
#else
constexpr uint64_t kCombinacion = 0, kIzquierda = 0, kDerecha = 0, kArriba = 0, kAbajo = 0, kAceptar = 0, kCerrar = 0;
#endif

enum class Fila { Resolucion, Exposicion, Shaders, Multitud, Sombras, Distancia, Particulas, Tela, Caras, Cantidad };
constexpr int kFilasPorPagina = 5;
constexpr int kTotalFilas = static_cast<int>(Fila::Cantidad);
constexpr char kArchivoDistancia[] = "mp3_distancia_personajes.txt";
constexpr char kArchivoExposicion[] = "mp3_exposicion.txt";

struct Opcion {
  const char* archivo;
  std::atomic<int> valor;  // -1 follows the game's configured value until the user chooses
  bool Actual(bool predeterminada = true) const {
    const int v = valor.load(std::memory_order_relaxed);
    return v < 0 ? predeterminada : v != 0;
  }
};

Opcion shaders{"mp3_shaders_ligeros.txt", 1}, multitud{"mp3_lod_multitud.txt", 1};
Opcion particulas{"mp3_particulas.txt", -1}, tela{"mp3_tela.txt", -1}, caras{"mp3_caras.txt", -1};
Opcion sombras{"mp3_filtro_sombras.txt", -1};
std::atomic<bool> sombras_configuradas{true};
std::atomic<double> distancia{0.0};
std::atomic<double> exposicion_elegida{0.0};

struct Estado {
  std::mutex candado;
  bool abierto = false;
  uint32_t resolucion = 720;
  double exposicion = 1.0;
  Fila fila = Fila::Resolucion;
  std::string aviso;
  std::array<uint64_t, 8> antes{};
};

double LeerNumero(const char* archivo, double minimo, double maximo, double predeterminado) {
  const auto ruta = rex::filesystem::GetExecutableFolder() / archivo;
  FILE* f = std::fopen(ruta.string().c_str(), "r");
  if (!f) return predeterminado;
  double valor = 0;
  char extra;
  const bool valido = std::fscanf(f, "%lf %c", &valor, &extra) == 1 && valor >= minimo && valor <= maximo;
  std::fclose(f);
  return valido ? valor : predeterminado;
}

bool GuardarNumero(const char* archivo, double valor) {
  const auto ruta = rex::filesystem::GetExecutableFolder() / archivo;
  FILE* f = std::fopen(ruta.string().c_str(), "w");
  if (!f) return false;
  const bool escrito = std::fprintf(f, "%.17g\n", valor) > 0;
  return std::fclose(f) == 0 && escrito;
}

void CargarOpcion(Opcion& opcion, int predeterminado) {
  const auto ruta = rex::filesystem::GetExecutableFolder() / opcion.archivo;
  FILE* f = std::fopen(ruta.string().c_str(), "r");
  if (f) {
    char valor, extra;
    if (std::fscanf(f, " %c %c", &valor, &extra) == 1 && (valor == '0' || valor == '1'))
      predeterminado = valor == '1';
    std::fclose(f);
  }
  opcion.valor.store(predeterminado, std::memory_order_relaxed);
}

Opcion* Interruptor(Fila fila) {
  switch (fila) {
    case Fila::Shaders: return &shaders;
    case Fila::Multitud: return &multitud;
    case Fila::Sombras: return &sombras;
    case Fila::Particulas: return &particulas;
    case Fila::Tela: return &tela;
    case Fila::Caras: return &caras;
    default: return nullptr;
  }
}

bool Activa(Fila fila, const Opcion& opcion) {
  switch (fila) {
    case Fila::Sombras: return opcion.Actual(sombras_configuradas.load(std::memory_order_relaxed));
    case Fila::Particulas: return opcion.Actual(!REXCVAR_GET(mp3_sin_particulas));
    case Fila::Tela: return opcion.Actual(!REXCVAR_GET(mp3_sin_tela));
    case Fila::Caras: return opcion.Actual(!REXCVAR_GET(mp3_sin_caras));
    default: return opcion.Actual();
  }
}

const char* const kNombres[kTotalFilas] = {
    "RESOLUTION", "EXPOSURE", "SHADERS", "CROWD LOD", "SHADOW FILTER", "CHARACTER LOD DISTANCE",
    "PARTICLES", "CLOTH SIMULATION", "FACIAL ANIMATION"};
const char* const kAyuda[kTotalFilas] = {
    "", "CHANGES FINAL IMAGE BRIGHTNESS",
    "LIGHTWEIGHT REDUCES GPU WORK", "EARLIER REDUCES DETAIL IN DENSE CROWDS",
    "FAST USES FEWER SHADOW SAMPLES",
    "LOWER USES SIMPLE MODELS CLOSER TO CAMERA", "OFF HIDES SMOKE, SPARKS AND BLOOD EFFECTS",
    "OFF STOPS CLOTHING AND FABRIC MOTION", "OFF STOPS FACIAL EXPRESSIONS"};

Estado& ElEstado() {
  static Estado e;
  return e;
}

void Pintar(const Estado& e) {
  const int seleccion = static_cast<int>(e.fila);
  const int inicio = seleccion / kFilasPorPagina * kFilasPorPagina;
  std::vector<std::string> lineas = {inicio ? "GRAPHICS 2/2 - SCENE DETAIL" : "GRAPHICS 1/2 - DISPLAY AND RENDERING"};
  for (int i = inicio; i < std::min(inicio + kFilasPorPagina, kTotalFilas); ++i) {
    const auto fila = static_cast<Fila>(i);
    std::string valor;
    char numero[24];
    if (fila == Fila::Resolucion) {
      valor = std::to_string(e.resolucion) + "P";
    } else if (fila == Fila::Exposicion || fila == Fila::Distancia) {
      std::snprintf(numero, sizeof numero, "x%.5g", fila == Fila::Exposicion ? e.exposicion : DetalleActual().distancia);
      valor = numero;
    } else {
      const bool activa = Activa(fila, *Interruptor(fila));
      if (fila == Fila::Shaders) valor = activa ? "LIGHTWEIGHT" : "ORIGINAL";
      else if (fila == Fila::Multitud) valor = activa ? "EARLIER" : "STANDARD";
      else if (fila == Fila::Sombras) valor = activa ? "FAST" : "FULL";
      else valor = activa ? "ON" : "OFF";
    }
    lineas.push_back(std::string(i == seleccion ? "> " : "  ") + kNombres[i] + ": " + valor);
  }
  if (!e.aviso.empty()) {
    lineas.push_back(e.aviso);
  } else if (e.fila == Fila::Resolucion) {
    const auto guardada = resolucion::Guardada();
    const std::string proxima = guardada ? std::to_string(guardada) + "P" : "AUTO";
    lineas.push_back("NOW " + std::to_string(resolucion::Aplicada()) + "P  SAVED " + proxima + "  RESTART TO APPLY");
  } else {
    lineas.emplace_back(kAyuda[seleccion]);
  }
  lineas.emplace_back("UP/DOWN ROW  LEFT/RIGHT SET  A SAVE  B CLOSE");
  rex::ui::FijarSuperposicion(std::move(lineas));
}

bool Filtro(size_t ranura, uint64_t botones) {
  Estado& e = ElEstado();
  std::lock_guard<std::mutex> cerrojo(e.candado);
  const size_t s = ranura < e.antes.size() ? ranura : e.antes.size() - 1;
  const uint64_t nuevos = botones & ~e.antes[s];
  e.antes[s] = botones;
  if (!e.abierto) {
    if ((botones & kCombinacion) != kCombinacion || !(nuevos & kCombinacion)) return false;
    e.abierto = true;
    e.resolucion = resolucion::Elegida();
    e.fila = Fila::Resolucion;
    e.exposicion = Exposicion();
    e.aviso.clear();
    REXLOG_INFO("mp3: menu de opciones abierto");
    Pintar(e);
    return true;
  }
  if (nuevos & kCerrar) {
    e.abierto = false;
    rex::ui::FijarSuperposicion({});
    REXLOG_INFO("mp3: menu de opciones cerrado");
    return true;
  }
  if (nuevos & (kArriba | kAbajo)) {
    constexpr int filas = static_cast<int>(Fila::Cantidad);
    const int paso = (nuevos & kAbajo) ? 1 : filas - 1;
    e.fila = static_cast<Fila>((static_cast<int>(e.fila) + paso) % filas);
    e.aviso.clear();
    Pintar(e);
  } else if (nuevos & (kIzquierda | kDerecha)) {
    const bool derecha = (nuevos & kDerecha) != 0;
    e.aviso.clear();
    if (Opcion* opcion = Interruptor(e.fila)) {
      const bool activa = !Activa(e.fila, *opcion);
      opcion->valor.store(activa, std::memory_order_relaxed);
      REXLOG_INFO("[menu] {} {}", kNombres[static_cast<int>(e.fila)], activa);
    } else if (e.fila == Fila::Distancia) {
      constexpr std::array<double, 5> pasos = {0.25, 0.4, 0.55, 0.75, 1.0};
      const double actual = DetalleActual().distancia;
      auto it = derecha ? std::upper_bound(pasos.begin(), pasos.end(), actual) :
                          std::lower_bound(pasos.begin(), pasos.end(), actual);
      if (!derecha && it != pasos.begin()) --it;
      // Preserve values below the menu range if the TOML already requests one.
      const double nueva = derecha ? (it == pasos.end() ? pasos.back() : *it) : std::min(actual, *it);
      distancia.store(nueva, std::memory_order_relaxed);
      REXLOG_INFO("[menu] character LOD distance x{}", nueva);
    } else if (e.fila == Fila::Exposicion) {
      e.exposicion = std::clamp(e.exposicion * (derecha ? 2.0 : 0.5), 1.0 / 512.0, 8.0);
      exposicion_elegida.store(e.exposicion, std::memory_order_relaxed);
      REXLOG_INFO("mp3: exposicion {}", e.exposicion);
    } else {
      e.resolucion = e.resolucion == 720 ? 540 : 720;
    }
    Pintar(e);
  } else if (nuevos & kAceptar) {
    bool guardado;
    if (Opcion* opcion = Interruptor(e.fila)) guardado = GuardarNumero(opcion->archivo, Activa(e.fila, *opcion));
    else if (e.fila == Fila::Distancia) guardado = GuardarNumero(kArchivoDistancia, DetalleActual().distancia);
    else if (e.fila == Fila::Exposicion) guardado = GuardarNumero(kArchivoExposicion, e.exposicion);
    else guardado = resolucion::Guardar(e.resolucion);
    e.aviso = guardado ? "SELECTION SAVED" : "COULD NOT SAVE (SD CARD?)";
    Pintar(e);
  }
  return true;  // the game does not see the controller while the menu is open
}

}  // namespace

double Exposicion() {
  const double elegida = exposicion_elegida.load(std::memory_order_relaxed);
  return elegida > 0.0 ? elegida : REXCVAR_GET(mp3_exposicion);
}

bool ShadersLigeros() { return shaders.Actual(); }
bool LodMultitud() { return multitud.Actual(); }
int FiltroSombrasElegido() { return sombras.valor.load(std::memory_order_relaxed); }

DetalleEscena DetalleActual() {
  const double elegida = distancia.load(std::memory_order_relaxed);
  return {elegida > 0.0 ? elegida : REXCVAR_GET(mp3_lod_peds),
          Activa(Fila::Particulas, particulas), Activa(Fila::Tela, tela), Activa(Fila::Caras, caras)};
}

void Instalar(rex::Runtime& runtime) {
  (void)runtime;
  exposicion_elegida.store(LeerNumero(kArchivoExposicion, 1.0 / 512.0, 8.0, 0.0), std::memory_order_relaxed);
  CargarOpcion(shaders, REXCVAR_GET(mp3_shaders_ligeros));
  CargarOpcion(multitud, REXCVAR_GET(mp3_lod_multitud));
  sombras_configuradas.store(REXCVAR_GET(nfsmw_nativo_pcf_barato), std::memory_order_relaxed);
  CargarOpcion(sombras, -1);
  CargarOpcion(particulas, -1);
  CargarOpcion(tela, -1);
  CargarOpcion(caras, -1);
  distancia.store(LeerNumero(kArchivoDistancia, 0.1, 1.0, 0.0), std::memory_order_relaxed);
  const auto escena = DetalleActual();
  REXLOG_INFO("mp3: shaders ligeros {}, LOD multitud {}, LOD personajes x{}, particulas {}, tela {}, caras {}",
              ShadersLigeros(), LodMultitud(), escena.distancia, escena.particulas, escena.tela, escena.caras);
  rex::input::FijarFiltroMando(&Filtro);
  REXLOG_INFO("mp3: menu de opciones con ZL + ZR + Menos (resolucion guardada: {}, por defecto {}p)",
              resolucion::Guardada(), resolucion::PorDefecto());
}

}  // namespace mp3::menu
