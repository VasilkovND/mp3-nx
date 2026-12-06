// mp3-nx - the shader library on the console: which translated shader each IM_LOAD is.
//
// The library (mp3_shaders.dslib next to the NRO) is the one shaders/ builds from shaders_dump/: each original
// container with its SPIR-V. Each entry becomes the rex::x360::EntradaShader the deko3d renderer draws with.
//
// Identification. A pixel shader arrives in the ring as it is in its container. A vertex shader does not: the
// XDK's Direct3D patches its vertex fetches for each vertex declaration, and sometimes copies it into the ring
// itself (IM_LOAD_IMMEDIATE). So each load is looked up, in order:
//   0. by the whole microcode, patches included: the containers folded from shaders_unknown (mp3_parecidos) ARE
//      loads like this one, and no other step reaches them (the address steps prefer the same skeleton's base
//      container, whose translated fetches are another declaration's);
//   1. by address: the hooks on D3DDevice_Create{Vertex,Pixel}Shader (mp3_shader_dump.cpp) know the container
//      and, scanning the new object for a pointer to a copy of its microcode, where D3D keeps it;
//   2. by the fingerprint of the patched microcode, learned from loads that step 1 identified (the patch is the
//      same each time for the same shader and declaration);
//   3. by the microcode with the fetch instructions masked (enough for pixel shaders);
//   4. (vertex shaders) by similarity: the fetch instructions ignored whole (D3D may reorder them) and few other
//      words different (the exports it disables), the closest candidate if it is clearly the closest.
// Every step is counted: the log says how many loads each one identified and how many were left unknown.

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

#include <rex/x360/shader_entry.h>

namespace rex::memory {
class Memory;
}
namespace rex::x360 {
class DestinosNativos;
}

namespace mp3::shaders {

inline constexpr bool EsMaterialClub(uint64_t contenedor) {
  // ped_skin[_blendshape] and ped[_blendshape], PS_DeferredPedTextured_NoDmg.
  return contenedor == UINT64_C(0x9c6ed64620074c86) || contenedor == UINT64_C(0xbc66d82ea39ae40a) ||
         contenedor == UINT64_C(0x8aaaf050049436d8) || contenedor == UINT64_C(0xa8e3fc00af043981);
}

// Container fingerprints for the verified inline XDK pair (tools/xdk_rect_shaders.py).
inline constexpr uint64_t kXdkRectVs = UINT64_C(0x26f8a9f792531f18);
inline constexpr uint64_t kXdkRectPs = UINT64_C(0x5a89d077acbd01f3);

struct Estadisticas {
  uint64_t cargas = 0;          // IM_LOAD / IM_LOAD_IMMEDIATE of a shader
  uint64_t por_codigo = 0;      // step 0: the container with this very microcode (the folded ones)
  uint64_t por_direccion = 0;   // step 1
  uint64_t direccion_rechazada = 0;  // step 1 address known, but other code there now
  uint64_t por_aprendizaje = 0; // step 2
  uint64_t por_microcodigo = 0; // step 3
  uint64_t por_parecido = 0;    // step 4: distinct patched VS matched by similarity
  uint64_t desconocidas = 0;
  uint64_t objetos = 0;            // shaders created by the game (create hooks)
  uint64_t objetos_sin_entrada = 0;  // their container is not in the library
  uint64_t objetos_sin_direccion = 0;  // no pointer to the microcode found in the object
};

class Biblioteca {
 public:
  Biblioteca();
  ~Biblioteca();

  bool Cargar(const std::filesystem::path& archivo);
  bool cargada() const;
  void PrecargarParaEscena(rex::x360::DestinosNativos& destinos) const;

  // The entry of an original container (the create hooks, before the call).
  const rex::x360::EntradaShader* PorContenedor(std::span<const uint8_t> contenedor) const;

  // After D3DDevice_Create*Shader returned `objeto` (guest address) for `entrada`: finds where the object keeps
  // its microcode and remembers that address. Any thread.
  void RegistrarObjeto(rex::memory::Memory* memoria, uint32_t objeto, const rex::x360::EntradaShader* entrada);

  // The ring's view of an IM_LOAD (fisica = its physical address) or an IM_LOAD_IMMEDIATE (fisica = 0), with the
  // microcode in host byte order. nullptr if no step identifies it. Ring thread.
  const rex::x360::EntradaShader* Identificar(bool vertices, uint32_t fisica, std::span<const uint32_t> microcodigo);

  // The blood sprite's cheaper game-authored PS, or the supplied PS when no replacement is available.
  const rex::x360::EntradaShader* PixelLigero(const rex::x360::EntradaShader* pixel) const;

  Estadisticas estadisticas() const;

 private:
  const rex::x360::EntradaShader* IdentificarEntrada(bool vertices, uint32_t fisica,
                                                     std::span<const uint32_t> microcodigo);
  // With the library loaded as an index (every shader): reads the entry's SPIR-V from the card the first time it is
  // handed out and fills what comes from it (samplers' types, kills, manual fetches).
  void Completar(const rex::x360::EntradaShader* entrada) const;

  struct Datos;
  std::unique_ptr<Datos> datos_;
};

// The one the game uses: loaded by the graphics system, fed by the create hooks.
Biblioteca& Global();

}  // namespace mp3::shaders
