// mp3-nx - the port's options menu (ZL + ZR + Minus): see mp3_menu.cpp.

#pragma once

namespace rex {
class Runtime;
}

namespace mp3::menu {

// Loads the saved options, takes the controller filter and shows the menu when asked; call once the runtime exists.
void Instalar(rex::Runtime& runtime);

// The live selection shared by the input and render threads.
double Exposicion();
bool ShadersLigeros();
bool LodMultitud();
// -1 leaves the configured SDK shadow filter in control.
int FiltroSombrasElegido();

struct DetalleEscena {
  double distancia;
  bool particulas, tela, caras;
};
DetalleEscena DetalleActual();

}  // namespace mp3::menu
