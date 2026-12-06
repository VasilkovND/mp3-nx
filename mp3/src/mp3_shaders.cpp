// mp3-nx - the shader library on the console (see mp3_shaders.h).
//
// The containers are the 2008 format (XenosRecomp shader.h, signature 0x102A1100/1101): the shader
// header is at +24, the microcode is `size` bytes at `physicalOffset`
// of the physical part, the vertex elements follow the header at +0x24, the pixel shader outputs are at +0x1C.
// The constant table is the same. All fields are big-endian.

#include "mp3_shaders.h"

#include "mp3_shader_library.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <exception>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>

#include <cstdio>
#include <filesystem>
#include <rex/system/xmemory.h>
#include <rex/x360/destinos.h>

// xxHash reads with memcpy under GCC's strict aliasing (see shaders/mp3_shader_library.cpp).
#undef XXH_FORCE_MEMORY_ACCESS
#define XXH_FORCE_MEMORY_ACCESS 0
#define XXH_INLINE_ALL
#include <xxhash.h>

REXCVAR_DEFINE_BOOL(mp3_volcar_desconocidos, false, "MP3",
                    "Escribir el microcodigo de cada shader que no se identifica en shaders_unknown/ (hasta 2000)");

REXCVAR_DEFINE_BOOL(mp3_shaders_por_demanda, true, "MP3",
                    "La biblioteca de shaders se carga como indice (solo los contenedores) y el SPIR-V de cada shader "
                    "se lee de la tarjeta la primera vez que se usa: con todos los shaders del juego (~470 MB) no cabe "
                    "en memoria. false = entera en memoria");

REXCVAR_DEFINE_BOOL(mp3_tonemapas_cd94, true, "MP3",
                    "Los tonemaps de gameplay (6671, FE22) se sustituyen por el de las cutscenes (CD94): alli la "
                    "imagen sale bien y toda la maquinaria esta verificada igual de limpia para ambos, asi que el "
                    "defecto esta en la traduccion de esos dos shaders; con el de las cutscenes el gameplay gana su "
                    "look (sin los efectos propios de gameplay: el flash de herida y el entrelazado)");
REXCVAR_DEFINE_BOOL(mp3_vs_por_esqueleto, true, "MP3",
                    "Un VS que no coincide con nada corre sobre un esqueleto cercano: sus instrucciones de fetch "
                    "enmascaradas-iguales en las mismas posiciones y la longitud a menos de 3 instrucciones (la "
                    "familia de quads de interfaz y la de malla con piel son uniformes; sin esto el HUD se salta "
                    "entero y el traje con eso)");
REXCVAR_DEFINE_BOOL(mp3_tonemapas_fxaa, false, "MP3",
                    "LA BISECCION: los cuatro tonemaps se sustituyen por el PS del FXAA (un shader probado, en "
                    "el mismo contexto de dibujo). Si el objetivo del tonemap recibe algo, el contexto dibuja y "
                    "los culpables son las traducciones de los propios tonemaps; si sigue vacio, el dibujo en si");
REXCVAR_DEFINE_BOOL(mp3_vs_por_mascara, true, "MP3",
                    "Un VS que solo coincide con las palabras de fetch enmascaradas se toma igual (el layout del "
                    "contenedor puede ser otro: D3D reparchea el VS del traje de Max para otra declaracion de "
                    "vertices, y enmascarado dibujaba las púas); false = el dibujo se salta hasta tener su "
                    "contenedor exacto");
REXCVAR_DEFINE_BOOL(mp3_vs_por_parecido, true, "MP3",
                    "Un VS cargado que no coincide con ninguno de la biblioteca se toma por el mas parecido (menos "
                    "palabras distintas en total); false = el dibujo se salta");

REXCVAR_DEFINE_BOOL(mp3_precarga_club, true, "MP3",
                    "Al arrancar carga las entradas SPIR-V y DKSH mas usadas en la primera escena del club");

namespace mp3::shaders {
namespace {

// Most expensive 14 PS and 6 VS in run105's first club frame traced on the GPU (2573).
// Key by container so shader library rebuilds and reordered entries resolve the current SPIR-V.
struct VarianteInicial {
  uint64_t contenedor;
  uint32_t especializacion, variante;
};
constexpr VarianteInicial kClub[] = {
    {0xbc66d82ea39ae40aULL, 0, 0}, {0xa8e3fc00af043981ULL, 0, 0}, {0x06266ad4526a8661ULL, 0x40002, 0},
    {0xcd65a5d28d03da8dULL, 0, 0}, {0xf308b740c358557fULL, 0, 0}, {0x89d782f06e8ed2d8ULL, 0, 0},
    {0xee90aa0af5464797ULL, 0, 0}, {0xd40a9e2612e6d1d8ULL, 0, 0}, {0xd58a83c897dc0227ULL, 0, 0},
    {0xc2c55d943b9edde2ULL, 0, 0}, {0x8d42760b0383c0d8ULL, 0x200, 0}, {0x0bec44bc7a86ba4cULL, 0x200, 0},
    {0xfe226603f40e2533ULL, 0, 0}, {0x9e98e7d96e86e131ULL, 0x50202, 1}, {0x92e028bace203517ULL, 0, 0xBF},
    {0xfe8dfbc8ed7eaff0ULL, 0, 0xBF}, {0x66f333d65d6cdcadULL, 0, 0xBF}, {0x1519eccc629dbf63ULL, 0, 0x1B},
    {0x7689c4cf73661630ULL, 0, 0xBF}, {0xd442e527b2e6246cULL, 0, 0x1F},
    // Additional resident variants observed in the opening club shots of run 112.
    {0x0b7869a53b9dd9d6ULL, 0x200, 0x0}, {0x0bc062775e416980ULL, 0x0, 0x0},
    {0x336005b731d4fa78ULL, 0x0, 0x0}, {0x36918ddcacbdd647ULL, 0x200, 0x0},
    {0x36b24b0e66b700b8ULL, 0x200, 0x0}, {0x4019ce586d75a987ULL, 0x50202, 0x1},
    {0x7609817572cbc302ULL, 0x0, 0x0}, {0xb4d77fd18a058b1aULL, 0x0, 0x0},
    {0xb590bd1888526918ULL, 0x0, 0x0}, {0xd3e113a4f41f1353ULL, 0x200, 0x0},
    {0xee58f68d5958359fULL, 0x0, 0x0},
};

using rex::x360::ElementoVertice;
using rex::x360::EntradaShader;
using rex::x360::SamplerShader;

// Bits of a vertex fetch instruction that D3D does not patch.
constexpr uint32_t kFetchConserva[3] = {0x0007FFFF, 0x80000FFF, 0x80000000};
// Words of a new shader object searched for the pointer to its microcode.
constexpr uint32_t kPalabrasObjeto = 48;
constexpr uint32_t kMaxAvisos = 24;

struct Contenedor {
  const std::vector<uint8_t>& o;
  bool Hay(size_t p, size_t n) const { return p <= o.size() && n <= o.size() - p; }
  uint32_t U32(size_t p) const {
    return uint32_t(o[p]) << 24 | uint32_t(o[p + 1]) << 16 | uint32_t(o[p + 2]) << 8 | o[p + 3];
  }
  uint16_t U16(size_t p) const { return uint16_t(uint32_t(o[p]) << 8 | o[p + 1]); }
};

// OpKill, OpTerminateInvocation, OpDemoteToHelperInvocation.
uint32_t ContarKills(std::span<const uint32_t> spirv) {
  if (spirv.size() < 5 || spirv[0] != 0x07230203u) return 2;
  uint32_t kills = 0;
  for (size_t i = 5; i < spirv.size();) {
    const uint32_t palabras = spirv[i] >> 16, codigo = spirv[i] & 0xFFFF;
    if (palabras == 0 || i + palabras > spirv.size()) return 2;
    if (codigo == 252 || codigo == 4416 || codigo == 5380) ++kills;
    i += palabras;
  }
  return kills;
}

uint64_t Huella(bool vertices, std::span<const uint32_t> microcodigo) {
  return XXH3_64bits(microcodigo.data(), microcodigo.size_bytes()) ^ (uint64_t(microcodigo.size()) << 1) ^
         uint64_t(vertices);
}

// The 2008 container into an entry. `huella_codigo` gets the fingerprint of the microcode as the container holds
// it (the fetch words included, before they are masked): a load with that very code has this very container, folded
// from shaders_unknown by mp3_parecidos (step 0 of IdentificarEntrada). Returns the reason if it cannot be read.
const char* Leer(const mp3lib::Shader& shader, EntradaShader& e, uint64_t& huella_codigo) {
  const Contenedor c{shader.original};
  if (!c.Hay(0, 36)) return "contenedor demasiado corto";
  const uint32_t virtuales = c.U32(4);
  const uint32_t tabla = c.U32(16);
  const uint32_t cabecera = c.U32(24);
  if (size_t(cabecera) + (shader.vertices ? 0x24 : 0x20) > virtuales) return "cabecera fuera de la parte virtual";
  const uint32_t desplazamiento = c.U32(cabecera);
  const uint32_t bytes = c.U32(cabecera + 4);
  if (!bytes || (bytes % 4) || !c.Hay(size_t(virtuales) + desplazamiento, bytes)) {
    return "microcodigo fuera del contenedor";
  }
  e.vertices = shader.vertices;
  e.microcodigo.resize(bytes / 4);
  for (size_t i = 0; i < e.microcodigo.size(); ++i) {
    e.microcodigo[i] = c.U32(size_t(virtuales) + desplazamiento + i * 4);
  }
  huella_codigo = Huella(e.vertices, e.microcodigo);

  if (e.vertices) {
    const uint32_t previos = c.U32(cabecera + 0x18);
    const uint32_t cantidad = c.U32(cabecera + 0x1C);
    const size_t comienzo = size_t(cabecera) + 0x24 + size_t(previos) * 4;
    if (cantidad > 64 || previos > 1024 || comienzo + size_t(cantidad) * 4 > virtuales) {
      return "elementos de vertices fuera de la parte virtual";
    }
    for (uint32_t i = 0; i < cantidad; ++i) {
      const uint32_t valor = c.U32(comienzo + size_t(i) * 4);
      ElementoVertice elemento;
      elemento.instruccion = uint16_t(valor & 0xFFF);
      elemento.uso = uint8_t((valor >> 12) & 0xF);
      elemento.indice_uso = uint8_t((valor >> 16) & 0xF);
      if ((size_t(elemento.instruccion) + 1) * 3 > e.microcodigo.size()) {
        return "elemento de vertices apunta fuera del microcodigo";
      }
      // A fetch whose index is not r0.x (the vertex's own index) is read by the shader itself (ElementoVertice::manual);
      // the translator (shaders/XenosRecomp) uses the same rule on the same word. The source register and its
      // component are not patched by D3D, but the mask below drops the component: read before it.
      const uint32_t w0 = e.microcodigo[size_t(elemento.instruccion) * 3];
      const uint32_t w1 = e.microcodigo[size_t(elemento.instruccion) * 3 + 1];
      elemento.manual = ((w0 >> 5) & 0x3F) != 0 || ((w0 >> 30) & 0x3) != 0;
      elemento.redondeado = (w1 >> 15) & 0x1;
      e.elementos.push_back(elemento);
      for (size_t j = 0; j < 3; ++j) e.microcodigo[size_t(elemento.instruccion) * 3 + j] &= kFetchConserva[j];
    }
  } else {
    e.salidas = c.U32(cabecera + 0x1C);
  }

  // No constant table (Gears of War 2: Unreal Engine 3 strips it from every shader and sets constants by register).
  // The translator then reads any float register from the uniform block, so the whole block is uploaded; the samplers
  // come from the SPIR-V's bindings (SamplersDesdeSpirv, after this).
  if (!tabla) {
    e.constantes_bytes = (e.vertices ? 256u : 224u) * 16;
    e.huella = XXH3_64bits(e.microcodigo.data(), e.microcodigo.size() * sizeof(uint32_t));
    return nullptr;
  }
  // Constant table: the float registers read and the samplers.
  if (!c.Hay(size_t(tabla) + 4, 28)) return "tabla de constantes fuera";
  const size_t base = size_t(tabla) + 4;
  const uint32_t constantes = c.U32(base + 12);
  const uint32_t info = c.U32(base + 16);
  if (constantes > 1024 || !c.Hay(base + info, size_t(constantes) * 20)) return "tabla de constantes fuera";
  uint32_t registros_float = 0;
  for (uint32_t i = 0; i < constantes; ++i) {
    const size_t p = base + info + size_t(i) * 20;
    if (c.U16(p + 4) == 2) {  // RegisterSet::Float4
      const uint32_t indice = c.U16(p + 6), cuantos = c.U16(p + 8);
      registros_float = std::max(registros_float, cuantos > 1 ? (e.vertices ? 256u : 224u) : indice + 1);
    }
  }
  e.constantes_bytes = std::min<uint32_t>(std::max<uint32_t>(registros_float, 1), 256) * 16;
  for (uint32_t i = 0; i < constantes; ++i) {
    const size_t p = base + info + size_t(i) * 20;
    if (c.U16(p + 4) != 3) continue;  // RegisterSet::Sampler
    SamplerShader sampler;
    sampler.registro = c.U16(p + 6);
    const uint32_t tipo = c.U32(p + 12);
    sampler.tipo = c.Hay(base + tipo, 4) ? c.U16(base + tipo + 2) : 0;
    e.samplers.push_back(sampler);
  }
  e.huella = XXH3_64bits(e.microcodigo.data(), e.microcodigo.size() * sizeof(uint32_t));
  return nullptr;
}

// The samplers of a shader without a constant table: every texture of descriptor set 0 at bindings 0-15 (the
// translator's sampler registers; 16-31 are the 2D pairs), typed by TiposDesdeSpirv afterwards.
// The default value of spec constant 1 (g_ManualesR0, shaders/XenosRecomp): the vertex elements, by declaration
// position, the shader fetches at an r0.x it rewrote itself (an index it computed); 0 when the shader has none.
uint32_t ManualesR0DesdeSpirv(std::span<const uint32_t> spirv) {
  if (spirv.size() < 5) return 0;
  uint32_t id = UINT32_MAX;
  for (size_t i = 5; i < spirv.size();) {
    const uint32_t palabras = spirv[i] >> 16, op = spirv[i] & 0xFFFF;
    if (!palabras || i + palabras > spirv.size()) break;
    if (op == 71 && palabras >= 4 && spirv[i + 2] == 1 && spirv[i + 3] == 1) id = spirv[i + 1];  // OpDecorate SpecId 1
    if (op == 50 && palabras >= 4 && spirv[i + 2] == id) return spirv[i + 3];                      // OpSpecConstant
    i += palabras;
  }
  return 0;
}

void SamplersDesdeSpirv(std::span<const uint32_t> spirv, std::vector<SamplerShader>& samplers) {
  if (spirv.size() < 5 || spirv[0] != 0x07230203u) return;
  std::unordered_map<uint32_t, uint32_t> binding, conjunto;
  for (size_t i = 5; i < spirv.size();) {
    const uint32_t palabras = spirv[i] >> 16, op = spirv[i] & 0xFFFF;
    if (!palabras || i + palabras > spirv.size()) return;
    const uint32_t* w = &spirv[i];
    if (op == 71 && palabras >= 4 && w[2] == 33) binding[w[1]] = w[3];   // OpDecorate Binding
    else if (op == 71 && palabras >= 4 && w[2] == 34) conjunto[w[1]] = w[3];  // OpDecorate DescriptorSet
    i += palabras;
  }
  uint32_t vistos = 0;
  for (const auto& [var, b] : binding) {
    const auto c = conjunto.find(var);
    if (c == conjunto.end() || c->second != 0 || b >= 16 || (vistos & (1u << b))) continue;
    vistos |= 1u << b;
    SamplerShader sampler;
    sampler.registro = uint16_t(b);
    sampler.tipo = 12;  // D3DXPT_SAMPLER2D until TiposDesdeSpirv says 3D or cube
    samplers.push_back(sampler);
  }
  std::sort(samplers.begin(), samplers.end(),
            [](const SamplerShader& a, const SamplerShader& b) { return a.registro < b.registro; });
}

// The dimension each texture binding really has in the SPIR-V: the translator makes a sampler a cube when every fetch
// of it is a cube, whatever the constant table says (Dead Space 2's g_envSampler is declared sampler2D), and the
// renderer checks the fetch constant against the sampler's type. deko3d bindings: set 0, binding = register.
void TiposDesdeSpirv(std::span<const uint32_t> spirv, std::vector<SamplerShader>& samplers) {
  if (spirv.size() < 5 || spirv[0] != 0x07230203u || samplers.empty()) return;
  std::unordered_map<uint32_t, uint32_t> dimension;  // OpTypeImage id -> Dim
  std::unordered_map<uint32_t, uint32_t> apunta;     // OpTypePointer id -> pointee
  std::unordered_map<uint32_t, uint32_t> tipo_var;   // OpVariable id -> its pointer type
  std::unordered_map<uint32_t, uint32_t> binding, conjunto;
  for (size_t i = 5; i < spirv.size();) {
    const uint32_t palabras = spirv[i] >> 16, op = spirv[i] & 0xFFFF;
    if (!palabras || i + palabras > spirv.size()) return;
    const uint32_t* w = &spirv[i];
    if (op == 25 && palabras >= 4) dimension[w[1]] = w[3];           // OpTypeImage
    else if (op == 32 && palabras >= 4) apunta[w[1]] = w[3];         // OpTypePointer
    else if (op == 59 && palabras >= 4) tipo_var[w[2]] = w[1];       // OpVariable
    else if (op == 71 && palabras >= 4 && w[2] == 33) binding[w[1]] = w[3];   // OpDecorate Binding
    else if (op == 71 && palabras >= 4 && w[2] == 34) conjunto[w[1]] = w[3];  // OpDecorate DescriptorSet
    i += palabras;
  }
  for (const auto& [var, b] : binding) {
    const auto c = conjunto.find(var);
    if (c == conjunto.end() || c->second != 0) continue;
    const auto t = tipo_var.find(var);
    if (t == tipo_var.end()) continue;
    const auto p = apunta.find(t->second);
    if (p == apunta.end()) continue;
    const auto d = dimension.find(p->second);
    if (d == dimension.end()) continue;
    for (SamplerShader& sampler : samplers) {
      if (sampler.registro != b) continue;
      if (d->second == 3) sampler.tipo = 14;       // Dim Cube: SamplerCube
      else if (d->second == 2) sampler.tipo = 13;  // Dim 3D: Sampler3D
    }
  }
}

// Each distinct microcode no step identifies, as the ring loaded it (big-endian words, D3D's patches included), to
// shaders_unknown/{vs,ps}_<fingerprint>.bin beside the NRO: compared offline with the game's containers, it tells why
// it was not found (not in the library, or patched in a way the steps do not expect). mp3_volcar_desconocidos.
// Taken by similarity (`parecido`, its library entry): written as {vs,ps}_<fingerprint>_de_<that entry's container
// fingerprint>.bin, so the PC can put the patched microcode into a copy of that container (tools/parecidos.py) and the
// library gets the shader as the game really loads it.
void VolcarDesconocido(bool vertices, uint64_t huella, std::span<const uint32_t> microcodigo,
                       const EntradaShader* parecido = nullptr) {
  static uint32_t escritos = 0;
  if (!REXCVAR_GET(mp3_volcar_desconocidos) || escritos >= 2000) return;
  static const std::filesystem::path carpeta = rex::filesystem::GetExecutableFolder() / "shaders_unknown";
  std::error_code ec;
  if (escritos == 0) std::filesystem::create_directories(carpeta, ec);
  char nombre[80];
  if (parecido) {
    std::snprintf(nombre, sizeof(nombre), "%s_%016llx_de_%016llx.bin", vertices ? "vs" : "ps",
                  static_cast<unsigned long long>(huella), static_cast<unsigned long long>(parecido->huella_contenedor));
  } else {
    std::snprintf(nombre, sizeof(nombre), "%s_%016llx.bin", vertices ? "vs" : "ps", static_cast<unsigned long long>(huella));
  }
  if (FILE* f = std::fopen((carpeta / nombre).string().c_str(), "wb")) {
    for (uint32_t w : microcodigo) {
      const uint32_t be = __builtin_bswap32(w);
      std::fwrite(&be, 4, 1, f);
    }
    std::fclose(f);
    ++escritos;
  }
}

}  // namespace

struct Biblioteca::Datos {
  mp3lib::BibliotecaShaders biblioteca;
  std::vector<EntradaShader> entradas;
  std::vector<std::pair<const EntradaShader*, VarianteInicial>> precarga;
  // CargarIndice: each entry's SPIR-V once read (Completar), and whether it was.
  std::vector<std::vector<uint32_t>> spirv_leido;
  std::vector<uint8_t> completa;
  bool por_demanda = false;
  uint64_t leidas = 0, leidas_ns = 0, fallidas = 0;
  std::unordered_map<const void*, uint32_t> por_shader;
  std::map<std::pair<bool, uint32_t>, std::vector<uint32_t>> candidatos;  // (vertices, words) -> entries
  bool cargada = false;

  std::mutex mutex;  // the maps below: the create hooks run on game threads, IM_LOAD on the ring thread
  std::unordered_map<uint32_t, const EntradaShader*> por_direccion;  // physical address of the microcode
  std::unordered_set<uint64_t> enmascaradas_;  // masked matches already logged
  std::unordered_set<uint64_t> direccionadas_;  // address-step matches already dumped (re-patches: see step 1)
  const EntradaShader* entrada_cd94_ = nullptr;  // mp3_tonemapas_cd94
  const EntradaShader* entrada_fxaa_ = nullptr;  // mp3_tonemapas_fxaa (la biseccion)
  const EntradaShader* sangre_sin_luces_interiores = nullptr;
  // Step 0's table: the fingerprint of the microcode as each container holds it (the fetch words included) -> the
  // entries with it. The containers folded from shaders_unknown (mp3_parecidos) are the loads themselves, but the
  // steps below never reach them: the address step and the masked step's address preference hand the same skeleton's
  // BASE container instead (its translated fetches are another declaration's), which is why the folded containers
  // sat unused in the library while the costume spikes and the tonemap quad's noise stayed. Usually one entry; the
  // same load can have been folded onto two base containers (the masked match chose another one in another session),
  // and the one registered at the load's address is its own.
  std::unordered_map<uint64_t, std::vector<const EntradaShader*>> por_codigo;
  std::unordered_set<uint64_t> exactitudes_;  // exact matches already logged
  // Step 1's answers already checked against the code at that address: the next load from it (about 50,000 a second,
  // most of them repeats) is recognised by comparing its words with the ones checked, without hashing the microcode.
  // All of them, not three: D3D patches the same shader at the same address again for another vertex declaration
  // (Max's jacket VS on the cloth) and only the fetch words change; recognised by three words it kept the other
  // layout: the black spikes on Max came back.
  struct Validada {
    const EntradaShader* entrada = nullptr;
    std::vector<uint32_t> codigo;

    bool Coincide(bool vertices, std::span<const uint32_t> carga) const {
      if (!entrada || entrada->vertices != vertices || codigo.size() != carga.size()) return false;
      if (carga.size() < 32) return std::memcmp(codigo.data(), carga.data(), carga.size_bytes()) == 0;
      if (codigo.front() != carga.front() || codigo.back() != carga.back()) return false;
      // Equality needs no byte ordering. Reduce every word in SIMD-sized
      // batches without locating the first differing byte of each cache line.
      uint32_t distintas = 0;
      for (size_t i = 0; i < carga.size(); ++i) distintas |= codigo[i] ^ carga[i];
      return distintas == 0;
    }
  };
  std::unordered_map<uint32_t, Validada> validadas;
  // Only the ring writes or reads a slot's snapshot. A create hook publishes
  // an invalidation under mutex before returning, without touching its bytes.
  struct Reciente {
    std::atomic<uint64_t> revision{0};
    uint64_t capturada = 0;
    uint32_t direccion = 0;
    unsigned fallos = 0;
    Validada copia;
  };
  static constexpr size_t kPalabrasRecientes = 2048;
  std::array<Reciente, 128> recientes;
  Reciente& RecienteDe(uint32_t direccion) {
    return recientes[((direccion >> 4) ^ (direccion >> 11) ^ (direccion >> 18)) & (recientes.size() - 1)];
  }
  std::atomic<uint64_t> aciertos_recientes{0};  // one writer (ring), sampled by estadisticas()
  std::unordered_map<uint64_t, const EntradaShader*> aprendidas;     // Huella(patched microcode)
  std::unordered_map<uint64_t, const EntradaShader*> por_microcodigo;  // step 3 results, nullptr included
  std::vector<uint32_t> temporal;
  Estadisticas estadisticas;
  uint32_t avisos_objetos = 0, avisos_cargas = 0, avisos_direccion = 0, avisos_parecido = 0;
};

Biblioteca::Biblioteca() : datos_(std::make_unique<Datos>()) {}
Biblioteca::~Biblioteca() = default;

bool Biblioteca::cargada() const { return datos_->cargada; }

namespace {
// What comes from the SPIR-V (the container has no constant table): the samplers and their types, the elements a
// vertex shader fetches itself, the pixel shader's kills.
void DatosDelSpirv(const mp3lib::Shader& shader, EntradaShader& e) {
  if (e.samplers.empty() && shader.original.size() >= 20 && Contenedor{shader.original}.U32(16) == 0) {
    SamplersDesdeSpirv(e.spirv, e.samplers);
  }
  // Elements fetched at an r0.x the shader rewrote (an index it computed, though the register is r0.x): read by the
  // shader itself like those at other registers (the translator says which, spec constant 1).
  if (e.vertices) {
    if (const uint32_t manuales = ManualesR0DesdeSpirv(e.spirv)) {
      for (size_t k = 0; k < e.elementos.size() && k < 32; ++k) {
        if (manuales & (1u << k)) e.elementos[k].manual = true;
      }
    }
  }
  TiposDesdeSpirv(e.spirv, e.samplers);
  if (!e.vertices) {
    e.kills = ContarKills(e.spirv);
    e.descarta = e.kills != 1;  // 1 = only the alpha test's
  }
}
}  // namespace

bool Biblioteca::Cargar(const std::filesystem::path& archivo) {
  Datos& d = *datos_;
  const uint64_t inicio = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::steady_clock::now().time_since_epoch()).count());
  d.por_demanda = REXCVAR_GET(mp3_shaders_por_demanda);
  try {
    if (d.por_demanda) {
      d.biblioteca.CargarIndice(archivo);
    } else {
      d.biblioteca.Cargar(archivo);
    }
  } catch (const std::exception& e) {
    REXLOG_WARN("[shaders] library not available ({}): {}", archivo.string(), e.what());
    return false;
  }
  const auto& shaders = d.biblioteca.shaders();
  d.entradas.clear();
  d.entradas.reserve(shaders.size());
  std::vector<uint64_t> huellas_codigo;
  uint32_t ignorados = 0;
  for (uint32_t i = 0; i < shaders.size(); ++i) {
    EntradaShader e;
    e.juego = &shaders[i];
    e.spirv = shaders[i].spirv;
    e.huella_contenedor = shaders[i].huella;
    // Four declarations of spotGenColor/VS_ShadowmapGen with identical position math.
    e.sombra_rigida = e.huella_contenedor == UINT64_C(0xde754638fc66a69b) ||
                      e.huella_contenedor == UINT64_C(0x184cb155f5516f6a) ||
                      e.huella_contenedor == UINT64_C(0x047db2ea91cf58e9) ||
                      e.huella_contenedor == UINT64_C(0xacf40b96c0170df8);
    e.numero = i;
    uint64_t huella_codigo = 0;
    if (const char* motivo = Leer(shaders[i], e, huella_codigo)) {
      if (++ignorados <= 8) REXLOG_WARN("[shaders] container {} skipped: {}", i, motivo);
      continue;
    }
    if (!d.por_demanda) DatosDelSpirv(shaders[i], e);
    huellas_codigo.push_back(huella_codigo);
    d.entradas.push_back(std::move(e));
  }
  d.spirv_leido.assign(d.entradas.size(), {});
  d.completa.assign(d.entradas.size(), d.por_demanda ? 0 : 1);
  d.sangre_sin_luces_interiores = nullptr;
  for (uint32_t i = 0; i < d.entradas.size(); ++i) {
    const EntradaShader& e = d.entradas[i];
    if (!e.vertices && e.huella_contenedor == UINT64_C(0x63887d7699cfdae5)) {
      Completar(&e);
      if (!e.spirv.empty()) d.sangre_sin_luces_interiores = &e;
    }
    // Short, built-in D3D programs are identified by their exact ring code.
    // They must not be chosen as approximate siblings for another program.
    if (e.huella_contenedor != kXdkRectVs && e.huella_contenedor != kXdkRectPs) {
      d.candidatos[{e.vertices, uint32_t(e.microcodigo.size())}].push_back(i);
    }
    d.por_shader[e.juego] = i;
    d.por_codigo[huellas_codigo[i]].push_back(&e);
  }
  d.precarga.clear();
  if (REXCVAR_GET(mp3_precarga_club)) {
    for (const auto& v : kClub) {
      const auto it = std::lower_bound(d.entradas.begin(), d.entradas.end(), v.contenedor,
          [](const EntradaShader& e, uint64_t h) { return e.huella_contenedor < h; });
      if (it == d.entradas.end() || it->huella_contenedor != v.contenedor) continue;
      Completar(&*it);
      if (!it->spirv.empty()) {
        d.precarga.emplace_back(&*it, v);
      } else {
        d.completa[size_t(it - d.entradas.begin())] = 0;  // retry a failed prefetch when the game requests it
      }
    }
  }
  d.cargada = !d.entradas.empty();
  const size_t vs = std::count_if(d.entradas.begin(), d.entradas.end(), [](const auto& e) { return e.vertices; });
  const uint64_t fin = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch()).count());
  REXLOG_INFO("[shaders] library {}: {} shaders ({} VS, {} PS), {} skipped, {} in {:.1f} s", archivo.string(),
              d.entradas.size(), vs, d.entradas.size() - vs, ignorados,
              d.por_demanda ? "index only (SPIR-V read from the card when first used)" : "all in memory",
              double(fin - inicio) / 1e9);
  return d.cargada;
}

void Biblioteca::PrecargarParaEscena(rex::x360::DestinosNativos& destinos) const {
  if (datos_->precarga.empty()) return;
  const auto inicio = std::chrono::steady_clock::now();
  size_t encontrados = 0, variantes = 0;
  for (const auto& [entrada, v] : datos_->precarga) {
    encontrados += destinos.PrecargarShader(*entrada, v.especializacion, v.variante);
    ++variantes;
    if (EsMaterialClub(v.contenedor)) {
      encontrados += destinos.PrecargarShader(*entrada, v.especializacion | (1u << 21), v.variante);
      ++variantes;
    }
  }
  const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - inicio).count();
  REXLOG_INFO("[shaders] club startup prewarm: {} modules, {}/{} DKSH variants ready in {:.1f} ms",
              datos_->precarga.size(), encontrados, variantes, ms);
}

void Biblioteca::Completar(const EntradaShader* entrada) const {
  Datos& d = *datos_;
  if (!entrada || !d.por_demanda) return;
  const size_t i = size_t(entrada - d.entradas.data());
  if (i >= d.entradas.size()) return;
  std::atomic_ref<uint8_t> completa(d.completa[i]);
  if (completa.load(std::memory_order_acquire)) return;
  static std::mutex mutex;  // the ring and create hooks can request the same entry
  std::lock_guard<std::mutex> lock(mutex);
  if (completa.load(std::memory_order_relaxed)) return;
  const auto inicio = std::chrono::steady_clock::now();
  EntradaShader& e = d.entradas[i];
  d.spirv_leido[i] = d.biblioteca.LeerSpirv(e.numero);
  if (d.spirv_leido[i].empty()) {
    if (d.fallidas++ < 8) REXLOG_WARN("[shaders] n{}: its SPIR-V could not be read from the library", e.numero);
  } else {
    e.spirv = d.spirv_leido[i];
    DatosDelSpirv(*static_cast<const mp3lib::Shader*>(e.juego), e);
  }
  d.leidas_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() -
                                                                                inicio).count());
  ++d.leidas;
  if ((d.leidas & (d.leidas - 1)) == 0 && d.leidas >= 64) {
    REXLOG_INFO("[shaders] {} shaders read from the card so far ({:.2f} ms each on average)", d.leidas,
                double(d.leidas_ns) / 1e6 / double(d.leidas));
  }
  completa.store(1, std::memory_order_release);
}

const EntradaShader* Biblioteca::PixelLigero(const EntradaShader* pixel) const {
  // rmptfx_litsprite_blood/PS_DrawSoft_with_NormalMaps_SkipInteriorLights keeps s0/s1/s12,
  // gSuperAlpha and the original soft depth fade. PS_DrawSoft_Simple changes the output alpha.
  if (pixel && pixel->huella_contenedor == UINT64_C(0xee8fc738acb3f57d) && datos_->sangre_sin_luces_interiores) {
    return datos_->sangre_sin_luces_interiores;
  }
  return pixel;
}

const EntradaShader* Biblioteca::PorContenedor(std::span<const uint8_t> contenedor) const {
  const Datos& d = *datos_;
  if (!d.cargada) return nullptr;
  const mp3lib::Shader* shader = d.biblioteca.Buscar(contenedor);
  if (!shader) return nullptr;
  const auto it = d.por_shader.find(shader);
  const EntradaShader* e = it != d.por_shader.end() ? &d.entradas[it->second] : nullptr;
  Completar(e);
  return e;
}

void Biblioteca::RegistrarObjeto(rex::memory::Memory* memoria, uint32_t objeto, const EntradaShader* entrada) {
  Datos& d = *datos_;
  std::lock_guard<std::mutex> lock(d.mutex);
  ++d.estadisticas.objetos;
  if (!entrada) {
    ++d.estadisticas.objetos_sin_entrada;
    return;
  }
  if (!memoria || !objeto) {
    ++d.estadisticas.objetos_sin_direccion;
    return;
  }
  // The microcode as it is in the container (big-endian, unpatched): D3D has just copied it, or points at it.
  const mp3lib::Shader& shader = *static_cast<const mp3lib::Shader*>(entrada->juego);
  const Contenedor c{shader.original};
  const uint32_t virtuales = c.U32(4), cabecera = c.U32(24);
  const uint32_t desplazamiento = c.U32(cabecera);  // of the microcode in the physical part
  const uint32_t bytes = uint32_t(entrada->microcodigo.size() * 4);
  const uint32_t comparar = std::min<uint32_t>(bytes, 64);
  auto legible = [&](uint32_t direccion) {
    rex::memory::BaseHeap* heap = memoria->LookupHeap(direccion);
    uint32_t proteccion = 0;
    return heap && heap->QueryProtect(direccion, &proteccion) && (proteccion & rex::memory::kMemoryProtectRead);
  };
  const uint8_t* palabras = memoria->TranslateVirtual<const uint8_t*>(objeto);
  // The object points either at the microcode or at the start of its copy of the physical part (Dead Space 2: word 6,
  // with the microcode `physicalOffset` bytes in).
  for (uint32_t k = 0; k < kPalabrasObjeto * 2; ++k) {
    const uint32_t i = k / 2;
    const uint32_t puntero = rex::memory::load_and_swap<uint32_t>(palabras + size_t(i) * 4);
    if (!puntero || (puntero & 0x3) || ((k & 1) && !desplazamiento)) continue;
    const uint32_t v = puntero + ((k & 1) ? desplazamiento : 0);
    if (!legible(v) || !legible(v + comparar - 1)) continue;
    // With a vertex shader, D3D may already have patched the fetches: compare only what it leaves alone.
    const uint8_t* copia = memoria->TranslateVirtual<const uint8_t*>(v);
    bool igual = true;
    for (uint32_t w = 0; w < comparar / 4 && igual; ++w) {
      uint32_t a = rex::memory::load_and_swap<uint32_t>(copia + w * 4);
      uint32_t b = c.U32(size_t(virtuales) + c.U32(cabecera) + w * 4);
      if (entrada->vertices) {
        for (const ElementoVertice& el : entrada->elementos) {
          if (w / 3 == el.instruccion) {
            a &= kFetchConserva[w % 3];
            b &= kFetchConserva[w % 3];
          }
        }
      }
      igual = a == b;
    }
    if (!igual) continue;
    const uint32_t direccion = memoria->GetPhysicalAddress(v) & 0x1FFFFFFF;
    d.por_direccion[direccion] = entrada;
    d.validadas.erase(direccion);
    d.RecienteDe(direccion).revision.fetch_add(1, std::memory_order_release);
    return;
  }
  ++d.estadisticas.objetos_sin_direccion;
  if (d.avisos_objetos++ < 4) {
    std::string dump;
    for (uint32_t i = 0; i < 16; ++i) {
      dump += fmt::format(" {:08X}", rex::memory::load_and_swap<uint32_t>(palabras + size_t(i) * 4));
    }
    REXLOG_WARN("[shaders] {} object {:08X} (n{}): no pointer to its microcode in the first {} words:{}",
                entrada->vertices ? "VS" : "PS", objeto, entrada->numero, kPalabrasObjeto, dump);
  }
}

const EntradaShader* Biblioteca::Identificar(bool vertices, uint32_t fisica,
                                             std::span<const uint32_t> microcodigo) {
  const EntradaShader* e = IdentificarEntrada(vertices, fisica, microcodigo);
  Completar(e);
  // mp3_tonemapas_cd94: applied here, at the single entry every load goes through - the validadas fast path returns
  // from IdentificarEntrada before its tail, which is where the first version of this sat and never fired.
  // 0344, mp3_tonemapas_fxaa: THE BISECTION - the four tonemaps run as the FXAA's pixel shader (proven, in the
  // same draw context). Any output at all = the context draws and the tonemaps' own translations are the zero-
  // producers; still empty = the draw itself (the target/the state).
  if (e && !vertices && REXCVAR_GET(mp3_tonemapas_fxaa) &&
      (e->huella_contenedor == UINT64_C(0x6671591252A5BCE2) ||
       e->huella_contenedor == UINT64_C(0xFE226603F40E2533) ||
       e->huella_contenedor == UINT64_C(0xCD9469857A0C532A) ||
       e->huella_contenedor == UINT64_C(0x009B4466C815681B))) {
    if (!datos_->entrada_fxaa_) {
      for (const EntradaShader& entrada : datos_->entradas) {
        if (entrada.huella_contenedor == UINT64_C(0x8D42760B0383C0D8)) {
          datos_->entrada_fxaa_ = &entrada;
          break;
        }
      }
    }
    if (datos_->entrada_fxaa_) {
      static uint32_t avisado_fxaa = 0;
      if (avisado_fxaa++ < 3) {
        REXLOG_WARN("[shaders] tonemap n{} drawn as the FXAA n{} (la biseccion)", e->numero,
                    datos_->entrada_fxaa_->numero);
      }
      return datos_->entrada_fxaa_;
    }
  }
  if (e && !vertices && REXCVAR_GET(mp3_tonemapas_cd94) &&
      (e->huella_contenedor == UINT64_C(0x6671591252A5BCE2) ||
       e->huella_contenedor == UINT64_C(0xFE226603F40E2533))) {
    if (!datos_->entrada_cd94_) {
      for (const EntradaShader& entrada : datos_->entradas) {
        if (entrada.huella_contenedor == UINT64_C(0xCD9469857A0C532A)) {
          datos_->entrada_cd94_ = &entrada;
          break;
        }
      }
    }
    if (datos_->entrada_cd94_) {
      static uint32_t avisado_cd94 = 0;
      if (avisado_cd94++ < 3) {
        REXLOG_WARN("[shaders] gameplay tonemap n{} drawn as the cutscenes' n{}", e->numero,
                    datos_->entrada_cd94_->numero);
      }
      return datos_->entrada_cd94_;
    }
  }
  return e;
}

const EntradaShader* Biblioteca::IdentificarEntrada(bool vertices, uint32_t fisica,
                                                    std::span<const uint32_t> microcodigo) {
  Datos& d = *datos_;
  if (!d.cargada) return nullptr;
  const uint32_t direccion = fisica & 0x1FFFFFFF;
  const bool con_direccion = fisica && !microcodigo.empty();
  Datos::Reciente& reciente = d.RecienteDe(direccion);
  if (con_direccion && reciente.direccion == direccion && reciente.copia.entrada &&
      reciente.capturada == reciente.revision.load(std::memory_order_acquire) &&
      reciente.copia.Coincide(vertices, microcodigo)) {
    reciente.fallos = 0;
    d.aciertos_recientes.store(d.aciertos_recientes.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    return reciente.copia.entrada;
  }
  std::lock_guard<std::mutex> lock(d.mutex);
  ++d.estadisticas.cargas;
  if (con_direccion) {
    if (auto it = d.validadas.find(direccion); it != d.validadas.end() && it->second.Coincide(vertices, microcodigo)) {
      // Promote only a recurrent validated address. The map retains its own
      // copy and can be erased or rehashed while the ring compares this one.
      // Two active addresses can land in one slot. Keep the resident while
      // it is still used, instead of copying both programs every other draw.
      if (microcodigo.size() <= Datos::kPalabrasRecientes &&
          (!reciente.copia.entrada || reciente.direccion == direccion || ++reciente.fallos >= 4)) {
        reciente.copia = it->second;
        reciente.direccion = direccion;
        reciente.fallos = 0;
        reciente.capturada = reciente.revision.load(std::memory_order_relaxed);
      }
      ++d.estadisticas.por_direccion;
      return it->second.entrada;
    }
    // A re-patch at this address may replace validadas below. If its old
    // words return later, follow the current address and learned mappings.
    if (reciente.direccion == direccion) reciente.copia.entrada = nullptr;
  }
  const uint64_t huella = Huella(vertices, microcodigo);
  // 0. The container that holds this very microcode, D3D's patches included: the ones folded from shaders_unknown
  // (mp3_parecidos). Before the address step on purpose: the address (and the masked step's own address preference)
  // hands the BASE container of the same skeleton, whose translated fetches belong to another vertex declaration -
  // with the folded containers already in the library, the last run still logged 64 masked matches and neither the
  // costume spikes nor the tonemap quad's noise changed, because none of them was ever taken.
  if (auto it = d.por_codigo.find(huella); it != d.por_codigo.end()) {
    const EntradaShader* elegido = it->second.front();
    if (it->second.size() > 1 && fisica) {
      if (auto a = d.por_direccion.find(fisica & 0x1FFFFFFF); a != d.por_direccion.end()) {
        for (const EntradaShader* candidato : it->second) {
          if (candidato == a->second) {
            elegido = candidato;  // the same load folded onto two containers: its own is the address's
            break;
          }
        }
      }
    }
    ++d.estadisticas.por_codigo;
    if (vertices && d.exactitudes_.insert(huella).second && d.exactitudes_.size() <= 64) {
      REXLOG_INFO("[shaders] VS {:016X} taken exact as n{} ({}/{})", huella, elegido->numero, d.exactitudes_.size(),
                  64);
    }
    d.aprendidas[huella] = elegido;
    if (fisica) {
      d.validadas[fisica & 0x1FFFFFFF] = {elegido, {microcodigo.begin(), microcodigo.end()}};
    }
    return elegido;
  }
  // 1. By address, if the code there is still that shader's: the memory of a destroyed shader can hold another one
  // of the same length, and a wrong match here is also learned (step 2) for the rest of the session. The words
  // outside its fetch instructions must almost all be the entry's (D3D only rewrites fetches and a few exports).
  if (fisica) {
    if (auto it = d.por_direccion.find(fisica & 0x1FFFFFFF); it != d.por_direccion.end() &&
        it->second->vertices == vertices && it->second->microcodigo.size() == microcodigo.size()) {
      const EntradaShader& e = *it->second;
      std::vector<bool> fetch(microcodigo.size(), false);
      for (const ElementoVertice& el : e.elementos) {
        for (size_t j = 0; j < 3; ++j) fetch[size_t(el.instruccion) * 3 + j] = true;
      }
      // And its fetch instructions must be the entry's in the bits D3D does not patch (the entry keeps only those):
      // Max Payne 3's jacket VS (container 33041FEED58EB114) is patched with other destination registers and
      // swizzles when bound to the cloth's vertex declaration. Taken by address as the container, the weights went
      // into the indices' register and the texture coordinates into the normal's: the black spikes on Max.
      size_t distintas = 0, fetch_distintas = 0;
      for (size_t w = 0; w < microcodigo.size(); ++w) {
        if (fetch[w]) {
          fetch_distintas += (microcodigo[w] & kFetchConserva[w % 3]) != e.microcodigo[w];
        } else {
          distintas += microcodigo[w] != e.microcodigo[w];
        }
      }
      if (fetch_distintas && d.avisos_direccion++ < kMaxAvisos) {
        REXLOG_WARN("[shaders] {} at {:08X}: n{}'s code with other fetch instructions ({} words): not taken by address",
                    vertices ? "VS" : "PS", fisica, e.numero, fetch_distintas);
      }
      if (!fetch_distintas && distintas <= std::max<size_t>(3, microcodigo.size() / 8)) {
        ++d.estadisticas.por_direccion;
        // Reaching here already means the load's code is no entry's own - step 0 returns any code the library holds
        // (and no two containers share a code with different declarations, checked offline) - so this is D3D's re-patch
        // of the shader at that address running on the container's own declaration: the jacket-VS mechanism (the weights
        // into the indices' register: the black spikes), silently, because nothing dumps what the address step takes.
        // The 2026-11-02 run (v7) proved it live: every masked variant's code was already in the library by another
        // path, the masked logger printed nothing, and the spikes were still on screen. Written as a _de_ variant of
        // the entry it runs on, as the masked step does: tools/shaders.sh folds it, and the next session runs it under
        // its own layout.
        if (vertices && d.direccionadas_.insert(huella).second) {
          if (d.direccionadas_.size() <= 64) {
            REXLOG_WARN("[shaders] VS {:016X} taken by address as n{} ({}/{}): patched, not its own code", huella,
                        it->second->numero, d.direccionadas_.size(), 64);
          }
          VolcarDesconocido(vertices, huella, microcodigo, it->second);
        }
        if (vertices) d.aprendidas[huella] = it->second;
        d.validadas[fisica & 0x1FFFFFFF] = {it->second, {microcodigo.begin(), microcodigo.end()}};
        return it->second;
      }
      ++d.estadisticas.direccion_rechazada;
      if (d.avisos_direccion++ < kMaxAvisos) {
        REXLOG_WARN("[shaders] {} at {:08X} is no longer n{}: {} of {} words differ", vertices ? "VS" : "PS",
                    fisica, e.numero, distintas, microcodigo.size());
      }
    }
  }
  // 2. Learned patched microcode.
  if (auto it = d.aprendidas.find(huella); it != d.aprendidas.end()) {
    ++d.estadisticas.por_aprendizaje;
    return it->second;
  }
  // 3. The microcode with each candidate's fetches masked (cached, misses too).
  const EntradaShader* elegido = nullptr;
  bool parecido = false;
  if (auto it = d.por_microcodigo.find(huella); it != d.por_microcodigo.end()) {
    elegido = it->second;
  } else {
    // mp3_vs_por_mascara: a vertex shader matched with its fetch words masked out runs on the entry's vertex layout,
    // and D3D's re-patch of the same VS for another declaration (Max's costume when wounded: the blood overlay's
    // streams) is exactly that - a layout change. Masked, it drew the black spikes; skipped, the draw is invisible
    // until its exact container is folded from shaders_unknown.
    const bool mascara_vale = !vertices || REXCVAR_GET(mp3_vs_por_mascara);
    // The loaded microcode against a candidate with its fetch words masked (the entry's are loaded masked already).
    auto enmascara = [&](const EntradaShader& e) {
      d.temporal.assign(microcodigo.begin(), microcodigo.end());
      for (const ElementoVertice& el : e.elementos) {
        for (size_t j = 0; j < 3; ++j) d.temporal[size_t(el.instruccion) * 3 + j] &= kFetchConserva[j];
      }
      return d.temporal == e.microcodigo;
    };
    if (mascara_vale) {
      // Among the entries whose skeleton fits, the library's (hash) order decided: the tonemap quad (its VS matches
      // no container exactly - with the masked match off its draw is skipped and the Swap presents the raw 8-bit copy
      // of the scene) drew speckles through the wrong one, its vertex elements labelling other streams. When the
      // load's address holds a registered container of the same skeleton, that one is the likeliest to be its own:
      // the address check above refused it for words D3D patches too (the exports), not for another layout.
      if (fisica) {
        if (auto it = d.por_direccion.find(fisica & 0x1FFFFFFF);
            it != d.por_direccion.end() && it->second->vertices == vertices &&
            it->second->microcodigo.size() == microcodigo.size() && enmascara(*it->second)) {
          elegido = it->second;
        }
      }
      if (!elegido) {
        if (auto c = d.candidatos.find({vertices, uint32_t(microcodigo.size())}); c != d.candidatos.end()) {
          for (uint32_t indice : c->second) {
            if (enmascara(d.entradas[indice])) {
              elegido = &d.entradas[indice];
              break;
            }
          }
        }
      }
      // One line per distinct masked match: which microcode (its hash) runs on which entry's vertex layout. The
      // costume spikes and the tonemap quad's noise both come through here; and the microcode is written as a _de_
      // variant of the entry it ran on (a masked match was never dumped, which is why no exact container for it is
      // in console_unknown): tools/shaders.sh folds it, and the next session runs it under its own layout.
      if (elegido && vertices && d.enmascaradas_.insert(huella).second) {
        if (d.enmascaradas_.size() <= 64) {
          REXLOG_WARN("[shaders] VS {:016X} taken masked as n{} ({}/{})", huella, elegido->numero,
                      d.enmascaradas_.size(), 64);
        }
        VolcarDesconocido(vertices, huella, microcodigo, elegido);
      }
    }  // mascara_vale (mp3_vs_por_mascara)
    // 4. A vertex shader D3D patched beyond its fetch bits: it may reorder the fetch instructions and rewrite the
    // exports the pixel shader does not read. Each candidate's fetch instructions are ignored whole and the rest
    // compared word by word; the closest one is taken if it is clearly the closest and differs in few words.
    if (!elegido && vertices && REXCVAR_GET(mp3_vs_por_parecido)) {
      if (auto c = d.candidatos.find({vertices, uint32_t(microcodigo.size())}); c != d.candidatos.end()) {
        // Score: words that differ outside the fetch instructions, then (Unreal Engine 3 has many vertex shaders
        // with the same code and other vertex layouts) the fetch words that differ in the bits D3D does not patch.
        // A tie on both with no other word different is the same code: the first one is taken.
        using Puntos = std::pair<size_t, size_t>;
        Puntos mejor{SIZE_MAX, SIZE_MAX}, segundo{SIZE_MAX, SIZE_MAX};
        const EntradaShader* candidato = nullptr;
        // Max Payne 3: the fetch words D3D does not patch differing means another vertex layout, as wrong as other
        // code: "3+5" was taken over "4+0" and skinned meshes came out as black spikes. Ranked by the total, then by
        // the code words.
        auto menor = [](const Puntos& x, const Puntos& y) {
          return x.first + x.second != y.first + y.second ? x.first + x.second < y.first + y.second : x < y;
        };
        for (uint32_t indice : c->second) {
          const EntradaShader& e = d.entradas[indice];
          std::vector<bool> fetch(microcodigo.size(), false);
          for (const ElementoVertice& el : e.elementos) {
            for (size_t j = 0; j < 3; ++j) fetch[size_t(el.instruccion) * 3 + j] = true;
          }
          Puntos p{0, 0};
          for (size_t w = 0; w < microcodigo.size() && p.first + p.second <= mejor.first + mejor.second; ++w) {
            if (fetch[w]) {
              p.second += (microcodigo[w] & kFetchConserva[w % 3]) != e.microcodigo[w];
              continue;
            }
            p.first += microcodigo[w] != e.microcodigo[w];
          }
          if (menor(p, mejor)) {
            segundo = mejor;
            mejor = p;
            candidato = &e;
          } else if (menor(p, segundo)) {
            segundo = p;
          }
        }
        // Gears of War 2's ground and floor vertex shaders came patched in 15 % of their words (D3D rewrote their
        // exports for the pixel shader too) and tied between three library entries with the same code: up to a
        // quarter of the words may differ, and a tie on both scores is the same code, so the first one is taken.
        if (candidato && mejor.first <= std::max<size_t>(3, microcodigo.size() / 4) &&
            (!menor(segundo, mejor) || (mejor.first == 0 && mejor.second == 0))) {
          elegido = candidato;
          parecido = true;
          if (d.avisos_parecido++ < kMaxAvisos) {
            REXLOG_WARN("[shaders] VS at {:08X} taken as n{} by similarity: {}+{} words differ (next best {}+{})",
                        fisica, candidato->numero, mejor.first, mejor.second, segundo.first, segundo.second);
          }
          d.aprendidas[huella] = elegido;  // later loads of it: step 2
          VolcarDesconocido(vertices, huella, microcodigo, elegido);
        }
      }
    }
    // 0347, mp3_vs_por_esqueleto: a VS load that matched nothing runs on a CLOSE SKELETON - the entry's fetch
    // instructions masked-equal at the same positions, the length within 3 instructions (the UI rect family and
    // the skinned-cloth family are uniform; mp3_089: the HUD's 30-word quad VS and the costume's 369-word one
    // skipped WHOLE - 407 and 508 draws - because no container matches their length, and the fold cannot host a
    // longer microcode). CalcularEntrada reads the layout from the ring's own fetch words: a family sibling's
    // pipeline draws them.
    // 0347b: SMALL loads only (the UI rect family - the HUD's 30 words). A big mesh on a wrong skeleton draws
    // garbage through the scene (0347's run: the costume's 369 words x 508 draws whited the frame); a small UI
    // quad's layout is uniform across its family and its draws hurt nothing when wrong.
    if (!elegido && vertices && microcodigo.size() <= 64 && REXCVAR_GET(mp3_vs_por_esqueleto)) {
      if (auto c = d.candidatos.find({vertices, uint32_t(microcodigo.size())}); c != d.candidatos.end()) {
        // wrong-length candidates are not in this map - scan a window of lengths around it
      }
      for (int32_t dl = -3; dl <= 3; ++dl) {
        if (dl == 0) continue;
        const size_t palabras = microcodigo.size() + size_t(dl) * 3;
        const auto c = d.candidatos.find({vertices, uint32_t(palabras)});
        if (c == d.candidatos.end()) continue;
        for (uint32_t indice : c->second) {
          const EntradaShader& e = d.entradas[indice];
          if (e.elementos.empty()) continue;
          bool sirve = true;
          for (const ElementoVertice& el : e.elementos) {
            const size_t base_w = size_t(el.instruccion) * 3;
            for (size_t j = 0; j < 3 && sirve; ++j) {
              if (base_w + j >= microcodigo.size() ||
                  (microcodigo[base_w + j] & kFetchConserva[j]) != e.microcodigo[base_w + j]) {
                sirve = false;
              }
            }
          }
          if (sirve) {
            elegido = &e;
            parecido = false;
            static uint32_t avisos_esqueleto = 0;
            if (avisos_esqueleto++ < kMaxAvisos) {
              REXLOG_WARN("[shaders] VS {:016X} ({} palabras) tomado por esqueleto como n{} ({} palabras)",
                          huella, microcodigo.size(), e.numero, e.microcodigo.size());
            }
            VolcarDesconocido(vertices, huella, microcodigo, &e);
            d.aprendidas[huella] = elegido;
            break;
          }
        }
        if (elegido) break;
      }
    }
    d.por_microcodigo.emplace(huella, elegido);
    if (!elegido && d.avisos_cargas++ < kMaxAvisos) {
      REXLOG_WARN("[shaders] unknown {} load: {} words at {:08X}", vertices ? "VS" : "PS", microcodigo.size(),
                  fisica);
    }
    if (!elegido) VolcarDesconocido(vertices, huella, microcodigo);
  }
  ++(parecido ? d.estadisticas.por_parecido
              : elegido ? d.estadisticas.por_microcodigo : d.estadisticas.desconocidas);
  return elegido;
}

Estadisticas Biblioteca::estadisticas() const {
  std::lock_guard<std::mutex> lock(datos_->mutex);
  Estadisticas s = datos_->estadisticas;
  const uint64_t recientes = datos_->aciertos_recientes.load(std::memory_order_relaxed);
  s.cargas += recientes;
  s.por_direccion += recientes;
  REXLOG_INFO("[shaders] validated address loads without map lock: {}", recientes);
  return s;
}

Biblioteca& Global() {
  static Biblioteca biblioteca;
  return biblioteca;
}

}  // namespace mp3::shaders
