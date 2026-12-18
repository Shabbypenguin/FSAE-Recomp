// Wording shared by more than one module: the UI-language row, the display-row format keys, the
// gamepad button labels (app_settings.cpp) and the screen-layout names.
//
// Keys are global once registered, so any module may tr() a key from this table. Do not repeat a key
// here that another i18n_*.hpp already registers - tests/test_i18n.cpp fails on duplicates.
#pragma once

#include "i18n.hpp"

namespace kq9e::i18n_common {

inline const Translation kTable[] = {
    // Preferences: the unified language row (game + interface). Native names are not translated.
    {"Language", "Langue", "Sprache", "Lingua", "Idioma"},
    {"Sets the game and interface language. Game text changes the next time the game starts.",
     "Définit la langue du jeu et de l'interface. Le texte du jeu change au prochain démarrage.",
     "Legt Spiel- und Oberflächensprache fest. Spielsprache ändert sich beim nächsten Start.",
     "Imposta la lingua del gioco e dell'interfaccia. Il testo del gioco cambia al prossimo avvio.",
     "Establece el idioma del juego y de la interfaz. El texto del juego cambia la próxima vez que se inicie."},

    // Controls rows. %s is the DS button name from button_info(), which stays English: it is also the
    // settings.ini key. Build rows with these instead of concatenating a translated suffix.
    {"%s key", "Touche %s", "Taste %s", "Tasto %s", "Tecla %s"},
    {"%s pad", "Manette %s", "Gamepad %s", "Pad %s", "Mando %s"},

    // PlayStation face buttons (console_ui.cpp hints and the Controls page).
    {"Cross", "Croix", "Kreuz", "Croce", "Cruz"},
    {"Circle", "Cercle", "Kreis", "Cerchio", "Círculo"},
    {"Square", "Carré", "Quadrat", "Quadrato", "Cuadrado"},
    {"Triangle", "Triangle", "Dreieck", "Triangolo", "Triángulo"},
    // Shared with the "Create room" button; the PS5 Create button carries the same word.
    {"Create", "Créer", "Erstellen", "Crea", "Crear"},

    // Gamepad inputs on the Controls page (pad_input_label). Names printed on the hardware
    // (Start, Options, View, Menu, Share, Capture, LB, L1, ZL, Home, PS button, ...) stay as they are.
    {"Left Shoulder", "Bouton d'épaule gauche", "Linke Schultertaste", "Dorsale sinistro",
     "Botón superior izquierdo"},
    {"Right Shoulder", "Bouton d'épaule droit", "Rechte Schultertaste", "Dorsale destro",
     "Botón superior derecho"},
    {"Left Trigger", "Gâchette gauche", "Linker Trigger", "Grilletto sinistro", "Gatillo izquierdo"},
    {"Right Trigger", "Gâchette droite", "Rechter Trigger", "Grilletto destro", "Gatillo derecho"},
    {"Misc button", "Bouton divers", "Sondertaste", "Pulsante extra", "Botón adicional"},
    {"Mute button", "Bouton muet", "Stummtaste", "Pulsante muto", "Botón de silencio"},
    {"Touchpad press", "Pression du pavé tactile", "Touchpad-Druck", "Pressione del touchpad",
     "Pulsación del panel táctil"},
    {"L3 (left stick press)", "L3 (clic stick gauche)", "L3 (linker Stick gedrückt)",
     "L3 (pressione stick sinistro)", "L3 (clic stick izquierdo)"},
    {"R3 (right stick press)", "R3 (clic stick droit)", "R3 (rechter Stick gedrückt)",
     "R3 (pressione stick destro)", "R3 (clic stick derecho)"},
    {"LS (left stick press)", "LS (clic stick gauche)", "LS (linker Stick gedrückt)",
     "LS (pressione stick sinistro)", "LS (clic stick izquierdo)"},
    {"RS (right stick press)", "RS (clic stick droit)", "RS (rechter Stick gedrückt)",
     "RS (pressione stick destro)", "RS (clic stick derecho)"},
    {"Left stick press", "Clic stick gauche", "Linker Stick gedrückt", "Pressione stick sinistro",
     "Clic stick izquierdo"},
    {"Right stick press", "Clic stick droit", "Rechter Stick gedrückt", "Pressione stick destro",
     "Clic stick derecho"},
    {"Bottom face button", "Bouton du bas", "Untere Aktionstaste", "Pulsante inferiore", "Botón inferior"},
    {"Right face button", "Bouton de droite", "Rechte Aktionstaste", "Pulsante destro", "Botón derecho"},
    {"Left face button", "Bouton de gauche", "Linke Aktionstaste", "Pulsante sinistro", "Botón izquierdo"},
    {"Top face button", "Bouton du haut", "Obere Aktionstaste", "Pulsante superiore", "Botón superior"},
    {"D-pad Up", "D-pad Haut", "Steuerkreuz Hoch", "D-pad Su", "Cruceta Arriba"},
    {"D-pad Down", "D-pad Bas", "Steuerkreuz Runter", "D-pad Giù", "Cruceta Abajo"},
    {"D-pad Left", "D-pad Gauche", "Steuerkreuz Links", "D-pad Sinistra", "Cruceta Izquierda"},
    {"D-pad Right", "D-pad Droite", "Steuerkreuz Rechts", "D-pad Destra", "Cruceta Derecha"},
    {"(none)", "(aucun)", "(keine)", "(nessuno)", "(ninguno)"},

    // Screen layouts (layout_name): the Video menus and the console Video page.
    {"Stacked", "Empilés", "Übereinander", "Impilati", "Apilados"},
    {"Side by side", "Côte à côte", "Nebeneinander", "Affiancati", "Lado a lado"},
    {"Single screen", "Un seul écran", "Ein Bildschirm", "Schermo singolo", "Una pantalla"},
    {"Large + small", "Grand + petit", "Groß + klein", "Grande + piccolo", "Grande + pequeña"},
};

inline const bool kRegistered = [] {
    register_translations(kTable, sizeof(kTable) / sizeof(kTable[0]));
    return true;
}();

}  // namespace kq9e::i18n_common
