// The console UI (console_ui.cpp): home cards, the preferences screen frame, the online rooms page,
// the room view and its dialogs.
//
// Keys are global once registered, so any module may tr() a key from this table. Do not repeat a key
// here that another i18n_*.hpp already registers - tests/test_i18n.cpp fails on duplicates.
#pragma once

#include "i18n.hpp"

namespace kq9e::i18n_console {

inline const Translation kTable[] = {
    // Home cards: titles keep the all-caps style of the English key.
    {"PLAY", "JOUER", "SPIELEN", "GIOCA", "JUGAR"},
    {"ONLINE", "EN LIGNE", "ONLINE", "ONLINE", "EN LÍNEA"},
    {"PREFERENCES", "PRÉFÉRENCES", "EINSTELLUNGEN", "PREFERENZE", "PREFERENCIAS"},
    {"QUIT", "QUITTER", "BEENDEN", "ESCI", "SALIR"},
    {"Begin your quest", "Commencez votre quête", "Beginne dein Abenteuer", "Inizia la tua avventura",
     "Comienza tu aventura"},
    {"Rooms, relays and chat", "Salons, relais et chat", "Räume, Relays und Chat", "Stanze, relay e chat",
     "Salas, relés y chat"},
    {"Video, audio, controls", "Vidéo, audio, commandes", "Bild, Ton, Steuerung", "Video, audio, comandi",
     "Vídeo, audio, controles"},
    {"Leave the game", "Quitter le jeu", "Das Spiel verlassen", "Esci dal gioco", "Salir del juego"},

    // Footer hint captions and key pills.
    {"Navigate", "Naviguer", "Navigieren", "Naviga", "Navegar"},
    {"Select", "Sélectionner", "Auswählen", "Seleziona", "Seleccionar"},
    {"Confirm", "Confirmer", "Bestätigen", "Conferma", "Confirmar"},
    {"Cancel", "Annuler", "Abbrechen", "Annulla", "Cancelar"},
    {"Quit", "Quitter", "Beenden", "Esci", "Salir"},
    {"Back", "Retour", "Zurück", "Indietro", "Atrás"},
    {"Arrows", "Flèches", "Pfeiltasten", "Frecce", "Flechas"},
    // The PS5 Select button; the pad's own "Touchpad press" label lives in i18n_common.hpp.
    {"Touchpad", "Pavé tactile", "Touchpad", "Touchpad", "Panel táctil"},

    // Home screen: the update notice and the in-game chord line.
    {"Update: %s", "Mise à jour : %s", "Update: %s", "Aggiornamento: %s", "Actualización: %s"},
    {"In game: R3 Online · Press L2+R2 Switch screen · Hold Start+%s Back here",
     "En jeu : R3 En ligne · Appuyez sur L2+R2 Changer d'écran · Maintenez Start+%s Revenir ici",
     "Im Spiel: R3 Online · L2+R2 drücken Bildschirm wechseln · Start+%s halten Zurück hierher",
     "In gioco: R3 Online · Premi L2+R2 Cambia schermo · Tieni premuto Start+%s Torna qui",
     "En el juego: R3 En línea · Pulsa L2+R2 Cambiar pantalla · Mantén Start+%s Volver aquí"},

    // Preferences screen frame (the rows themselves come from the caller).
    {"VIDEO", "VIDÉO", "BILD", "VIDEO", "VÍDEO"},
    {"AUDIO", "AUDIO", "TON", "AUDIO", "AUDIO"},
    {"CONTROLS", "COMMANDES", "STEUERUNG", "COMANDI", "CONTROLES"},
    {"GENERAL", "GÉNÉRAL", "ALLGEMEIN", "GENERALE", "GENERAL"},
    {"No settings", "Aucun réglage", "Keine Einstellungen", "Nessuna impostazione", "Sin ajustes"},
    {"Tabs", "Onglets", "Reiter", "Schede", "Pestañas"},
    {"Change", "Changer", "Ändern", "Cambia", "Cambiar"},

    // Room view.
    {"Host", "Hôte", "Host", "Host", "Anfitrión"},
    {"In game", "En jeu", "Im Spiel", "In gioco", "En el juego"},
    {"Waiting for players", "En attente de joueurs", "Warte auf Spieler", "In attesa di giocatori",
     "Esperando jugadores"},
    {"SEATS", "PLACES", "SITZPLÄTZE", "POSTI", "ASIENTOS"},
    {"CHAT", "CHAT", "CHAT", "CHAT", "CHAT"},
    {"You", "Vous", "Du", "Tu", "Tú"},
    {"direct", "direct", "direkt", "diretto", "directo"},
    {"relay", "relais", "Relay", "relay", "relé"},
    {"Press %s to chat", "Appuyez sur %s pour discuter", "%s drücken zum Chatten", "Premi %s per chattare",
     "Pulsa %s para chatear"},
    {"In game: use the game's multiplayer menu to create or join a group.",
     "En jeu : utilisez le menu multijoueur du jeu pour créer ou rejoindre un groupe.",
     "Im Spiel: Verwende das Mehrspieler-Menü des Spiels, um eine Gruppe zu erstellen oder ihr beizutreten.",
     "In gioco: usa il menu multigiocatore del gioco per creare una squadra o unirti a una.",
     "En el juego: usa el menú multijugador del juego para crear un grupo o unirte a uno."},
    {"Launch game", "Lancer le jeu", "Spiel starten", "Avvia il gioco", "Iniciar juego"},
    {"Chat", "Chat", "Chat", "Chat", "Chat"},
    {"Leave room", "Quitter le salon", "Raum verlassen", "Lascia la stanza", "Salir de la sala"},
    {"Home", "Accueil", "Startseite", "Home", "Inicio"},
    {"Prefs", "Préf.", "Einst.", "Prefer.", "Prefer."},

    // Dialogs.
    {"LEAVE ROOM?", "QUITTER LE SALON ?", "RAUM VERLASSEN?", "LASCIARE LA STANZA?", "¿SALIR DE LA SALA?"},
    {"RELAYS", "RELAIS", "RELAYS", "RELAY", "RELÉS"},
    {"ADD RELAY", "AJOUTER UN RELAIS", "RELAY HINZUFÜGEN", "AGGIUNGI RELAY", "AÑADIR RELÉ"},
    {"EDIT RELAY", "MODIFIER LE RELAIS", "RELAY BEARBEITEN", "MODIFICA RELAY", "EDITAR RELÉ"},
    {"CREATE ROOM", "CRÉER UN SALON", "RAUM ERSTELLEN", "CREA STANZA", "CREAR SALA"},
    {"DELETE RELAY?", "SUPPRIMER LE RELAIS ?", "RELAY LÖSCHEN?", "ELIMINARE IL RELAY?", "¿ELIMINAR EL RELÉ?"},
    {"PASSWORD", "MOT DE PASSE", "PASSWORT", "PASSWORD", "CONTRASEÑA"},
    {"Default", "Par défaut", "Standard", "Predefinito", "Predeterminado"},
    {"Official", "Officiel", "Offiziell", "Ufficiale", "Oficial"},
    {"No saved relays.", "Aucun relais enregistré.", "Keine gespeicherten Relays.", "Nessun relay salvato.",
     "No hay relés guardados."},
    {"Use", "Utiliser", "Verwenden", "Usa", "Usar"},
    {"Add", "Ajouter", "Hinzufügen", "Aggiungi", "Añadir"},
    {"Edit", "Modifier", "Bearbeiten", "Modifica", "Editar"},
    {"Delete", "Supprimer", "Löschen", "Elimina", "Eliminar"},
    {"Save", "Enregistrer", "Speichern", "Salva", "Guardar"},
    {"Join", "Rejoindre", "Beitreten", "Unisciti", "Unirse"},
    {"Leave", "Quitter", "Verlassen", "Lascia", "Salir"},
    {"Name", "Nom", "Name", "Nome", "Nombre"},
    {"Address", "Adresse", "Adresse", "Indirizzo", "Dirección"},
    {"Port", "Port", "Port", "Porta", "Puerto"},
    {"Tab / Up-Down: field", "Tab / Haut-Bas : champ", "Tab / Hoch-Runter: Feld", "Tab / Su-Giù: campo",
     "Tab / Arriba-Abajo: campo"},
    {"Leave this room?", "Quitter ce salon ?", "Diesen Raum verlassen?", "Lasciare questa stanza?",
     "¿Salir de esta sala?"},
    {"this relay", "ce relais", "dieses Relay", "questo relay", "este relé"},
    {"Delete \"%s\"?", "Supprimer « %s » ?", "\"%s\" löschen?", "Eliminare \"%s\"?", "¿Eliminar \"%s\"?"},
    {"Room name", "Nom du salon", "Raumname", "Nome della stanza", "Nombre de la sala"},
    {"Password (blank = open)", "Mot de passe (vide = ouvert)", "Passwort (leer = offen)",
     "Password (vuoto = aperta)", "Contraseña (vacía = abierta)"},
    {"Password", "Mot de passe", "Passwort", "Password", "Contraseña"},

    // Rooms page.
    {"ONLINE PLAY", "JEU EN LIGNE", "ONLINE-SPIEL", "GIOCO ONLINE", "JUEGO EN LÍNEA"},
    {"Room", "Salon", "Raum", "Stanza", "Sala"},
    {"Players", "Joueurs", "Spieler", "Giocatori", "Jugadores"},
    {"Status", "État", "Status", "Stato", "Estado"},
    {"Connected", "Connecté", "Verbunden", "Connesso", "Conectado"},
    {"Connecting…", "Connexion…", "Verbinde…", "Connessione…", "Conectando…"},
    {"Unreachable", "Injoignable", "Nicht erreichbar", "Non raggiungibile", "Inaccesible"},
    {"Locked", "Verrouillé", "Gesperrt", "Bloccata", "Bloqueada"},
    {"Open", "Ouvert", "Offen", "Aperta", "Abierta"},
    {"No rooms yet: create one.", "Aucun salon : créez-en un.", "Noch keine Räume: erstelle einen.",
     "Nessuna stanza: creane una.", "No hay salas: crea una."},
    {"Refresh", "Actualiser", "Aktualisieren", "Aggiorna", "Actualizar"},
    {"Relays", "Relais", "Relays", "Relay", "Relés"},

    // console_ui_logic.hpp notices shown through OnlineDialogState::error.
    {"Official relays are updated automatically.", "Les relais officiels sont mis à jour automatiquement.",
     "Offizielle Relays werden automatisch aktualisiert.",
     "I relay ufficiali vengono aggiornati automaticamente.",
     "Los relés oficiales se actualizan automáticamente."},

    // Console preferences: Controls tab device selector.
    {"Bindings", "Raccourcis", "Belegung", "Comandi", "Controles"},
    {"Keyboard", "Clavier", "Tastatur", "Tastiera", "Teclado"},
    {"Gamepad", "Manette", "Gamepad", "Controller", "Mando"},
    {"Switch between keyboard and gamepad bindings.", "Basculer entre clavier et manette.",
     "Zwischen Tastatur und Gamepad wechseln.", "Passa tra tastiera e controller.",
     "Alternar entre teclado y mando."},
    {"Use the left stick for menu navigation.", "Utiliser le stick gauche pour naviguer.",
     "Linken Stick zur Menunavigation nutzen.", "Usa lo stick sinistro per navigare.",
     "Usar el stick izquierdo para navegar."},
    {"Restore default keyboard bindings.", "Restaurer les raccourcis clavier par defaut.",
     "Standard-Tastaturbelegung wiederherstellen.", "Ripristina i comandi tastiera predefiniti.",
     "Restaurar los controles de teclado predeterminados."},
    {"Restore default gamepad bindings.", "Restaurer les raccourcis manette par defaut.",
     "Standard-Gamepadbelegung wiederherstellen.", "Ripristina i comandi controller predefiniti.",
     "Restaurar los controles de mando predeterminados."},
    {"F11 fullscreen, F2 cycle layout, F3 swap screens",
     "F11 plein ecran, F2 changer la mise en page, F3 permuter les ecrans",
     "F11 Vollbild, F2 Layout wechseln, F3 Bildschirme tauschen",
     "F11 schermo intero, F2 cambia layout, F3 scambia schermi",
     "F11 pantalla completa, F2 cambiar layout, F3 intercambiar pantallas"},
    {"Press a button...", "Appuyez sur un bouton...", "Taste druecken...", "Premi un pulsante...",
     "Pulsa un boton..."},
    {"Press A, then press a gamepad button to bind.",
     "Appuyez sur A, puis sur un bouton de manette.",
     "A druecken, dann Gamepad-Taste belegen.",
     "Premi A, poi un pulsante del controller.",
     "Pulsa A y luego un boton del mando."},


    {"Fullscreen window (F11 or Alt+Enter).",
     "Fenetre plein ecran (F11 ou Alt+Entree).",
     "Vollbildfenster (F11 oder Alt+Enter).",
     "Finestra a schermo intero (F11 o Alt+Invio).",
     "Ventana a pantalla completa (F11 o Alt+Enter)."},
};
inline const bool kRegistered = [] {
    register_translations(kTable, sizeof(kTable) / sizeof(kTable[0]));
    return true;
}();

}  // namespace kq9e::i18n_console
