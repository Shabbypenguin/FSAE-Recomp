// The desktop "Online play" window (online_ui.cpp): the relay row, the room browser, the room view,
// the chat, the hold overlay and the dialogs.
//
// Keys are global once registered, so any module may tr() a key from this table. Do not repeat a key
// here that another i18n_*.hpp already registers - tests/test_i18n.cpp fails on duplicates. Words this
// window shares with the console UI (Join, Cancel, Save, Room, Host, Players, Status, Open, Locked,
// Leave room, Room name, Password, direct, relay, ...) come from i18n_console.hpp.
#pragma once

#include "i18n.hpp"

namespace kq9e::i18n_online {

inline const Translation kTable[] = {
    // Window frame, section headings and the identity row.
    {"Online play", "Jeu en ligne", "Online-Spiel", "Gioco online", "Juego en línea"},
    {"Online play...", "Jeu en ligne...", "Online-Spiel...", "Gioco online...", "Juego en línea..."},
    // The window's subtitle is "Protocol <n>": the number is appended, not part of the key.
    {"Protocol", "Protocole", "Protokoll", "Protocollo", "Protocolo"},
    // The three section headings go through heading_small_caps(), which draws one byte at a time: they
    // must stay ASCII, so these four read "Profil"/"Raumliste"/"relay" instead of accented wording.
    {"Identity & Relay Server", "Profil et serveur relais", "Profil & Relay-Server",
     "Profilo e server relay", "Perfil y servidor relay"},
    {"Your name", "Votre nom", "Dein Name", "Il tuo nome", "Tu nombre"},
    {"Rooms on This Relay", "Salons sur ce relais", "Raumliste auf diesem Relay",
     "Stanze su questo relay", "Salas en este relay"},
    {"Room Chat", "Chat du salon", "Raum-Chat", "Chat della stanza", "Chat de la sala"},
    {"In room \"%s\" (%d players)", "Dans le salon « %s » (%d joueurs)", "Im Raum \"%s\" (%d Spieler)",
     "Nella stanza \"%s\" (%d giocatori)", "En la sala \"%s\" (%d jugadores)"},

    // The relay row and its errors.
    {"Relay", "Relais", "Relay", "Relay", "Relé"},
    // The tooltip on the disabled Edit button; the console UI's notice of the same wording ends in a
    // full stop and lives in i18n_console.hpp.
    {"Official relays are updated automatically", "Les relais officiels sont mis à jour automatiquement",
     "Offizielle Relays werden automatisch aktualisiert",
     "I relay ufficiali vengono aggiornati automaticamente",
     "Los relés oficiales se actualizan automáticamente"},
    {" (official)", " (officiel)", " (offiziell)", " (ufficiale)", " (oficial)"},
    {"Relay resolution/connection failed.", "Échec de résolution/connexion du relais.",
     "Auflösung/Verbindung des Relays fehlgeschlagen.", "Risoluzione/connessione del relay non riuscita.",
     "Error de resolución/conexión del relé."},
    {"Retry relay", "Réessayer", "Erneut versuchen", "Riprova", "Reintentar"},
    {"Relay: %s", "Relais : %s", "Relay: %s", "Relay: %s", "Relé: %s"},
    {"Lost the relay: reconnecting...", "Relais perdu : reconnexion...", "Relay verloren: neu verbinden...",
     "Relay perso: riconnessione...", "Relé perdido: reconectando..."},

    // Room browser.
    {"Relay not set.", "Aucun relais défini.", "Kein Relay eingestellt.", "Nessun relay impostato.",
     "No hay relé configurado."},
    {"No answer from the relay.", "Aucune réponse du relais.", "Keine Antwort vom Relay.",
     "Nessuna risposta dal relay.", "El relé no responde."},
    {"Asking the relay...", "Interrogation du relais...", "Frage das Relay...",
     "Interrogazione del relay...", "Consultando al relé..."},
    {"Rooms on this relay:", "Salons sur ce relais :", "Räume auf diesem Relay:", "Stanze su questo relay:",
     "Salas en este relé:"},
    // Kept short: this one line is not wrapped and runs out of the window if it grows (the longer
    // English wording already fills it).
    {"Rooms on this relay (double-click a room or select and click Join):",
     "Salons sur ce relais (double-cliquez ou cliquez Rejoindre) :",
     "Räume auf diesem Relay (doppelklicken oder Beitreten klicken):",
     "Stanze su questo relay (doppio clic o premi Unisciti):",
     "Salas en este relé (doble clic o pulsa Unirse):"},
    {", playing", ", en jeu", ", im Spiel", ", in gioco", ", en juego"},
    {"Joining \"%s\"...", "Connexion à « %s »...", "Beitreten zu \"%s\"...", "Ingresso in \"%s\"...",
     "Uniéndose a \"%s\"..."},
    {"Create room...", "Créer un salon...", "Raum erstellen...", "Crea stanza...", "Crear sala..."},
    {"%s's room", "Salon de %s", "Raum von %s", "Stanza di %s", "Sala de %s"},
    {"Selected: %s (%s)", "Sélectionné : %s (%s)", "Ausgewählt: %s (%s)", "Selezionata: %s (%s)",
     "Seleccionada: %s (%s)"},
    {"The game's local wireless is on. Back out of the game's multiplayer menu to join a room.",
     "Le sans-fil local du jeu est actif. Quittez le menu multijoueur du jeu pour rejoindre un salon.",
     "Das lokale WLAN des Spiels ist an. Verlasse das Mehrspieler-Menü des Spiels, um einem Raum beizutreten.",
     "Il wireless locale del gioco è attivo. Esci dal menu multigiocatore del gioco per unirti a una stanza.",
     "La conexión inalámbrica local del juego está activa. Sal del menú multijugador del juego para unirte "
     "a una sala."},
    {"Everyone in a room plays together: join a room here first, then use the game's own multiplayer menu "
     "(Create a group / Join a group).",
     "Tout le monde dans un salon joue ensemble : rejoignez d'abord un salon ici, puis utilisez le menu "
     "multijoueur du jeu (Créer un groupe / Rejoindre un groupe).",
     "Alle in einem Raum spielen zusammen: Tritt hier zuerst einem Raum bei und verwende dann das "
     "Mehrspieler-Menü des Spiels (Gruppe erstellen / Gruppe beitreten).",
     "Tutti in una stanza giocano insieme: unisciti prima a una stanza qui, poi usa il menu multigiocatore "
     "del gioco (Crea una squadra / Unisciti a una squadra).",
     "Todos en una sala juegan juntos: únete primero a una sala aquí y luego usa el menú multijugador del "
     "juego (Crear un grupo / Unirse a un grupo)."},

    // Seat table. The "#", "%d ms" and "%d/4" cells are numbers and stay as they are; "Host", "direct"
    // and "relay" come from i18n_console.hpp.
    {"Player", "Joueur", "Spieler", "Giocatore", "Jugador"},
    {"Ping", "Ping", "Ping", "Ping", "Ping"},
    {"Link", "Lien", "Pfad", "Link", "Enlace"},
    {"(you)", "(vous)", "(du)", "(tu)", "(tú)"},
    {"away", "absent", "weg", "assente", "ausente"},
    {" [mod mismatch]", " [mods différents]", " [Mod-Konflikt]", " [mod diverse]", " [mods distintos]"},
    {"Round trip to the relay.", "Aller-retour jusqu'au relais.", "Umlaufzeit zum Relay.",
     "Tempo di andata e ritorno al relay.", "Ida y vuelta hasta el relé."},
    {"Direct path round trip: %d ms.", "Aller-retour direct : %d ms.", "Umlaufzeit direkt: %d ms.",
     "Andata e ritorno diretto: %d ms.", "Ida y vuelta directa: %d ms."},
    {"Packets to this player go through the relay.", "Les paquets vers ce joueur passent par le relais.",
     "Pakete an diesen Spieler laufen über das Relay.",
     "I pacchetti verso questo giocatore passano dal relay.",
     "Los paquetes hacia este jugador pasan por el relé."},
    {"Remove", "Supprimer", "Entfernen", "Rimuovi", "Eliminar"},

    // Room view.
    {"Room \"%s\"", "Salon « %s »", "Raum \"%s\"", "Stanza \"%s\"", "Sala \"%s\""},
    {"(%d/4 players)", "(%d/4 joueurs)", "(%d/4 Spieler)", "(%d/4 giocatori)", "(%d/4 jugadores)"},
    // The summary itself comes from the mod loader and stays as it is.
    {"Mods: %s", "Mods : %s", "Mods: %s", "Mod: %s", "Mods: %s"},
    {"Mod mismatch: players whose mods differ cannot join the same group.",
     "Mods différents : les joueurs dont les mods diffèrent ne peuvent pas rejoindre le même groupe.",
     "Mod-Konflikt: Spieler mit abweichenden Mods können nicht derselben Gruppe beitreten.",
     "Mod diverse: i giocatori con mod differenti non possono unirsi alla stessa squadra.",
     "Mods distintos: los jugadores con mods diferentes no pueden unirse al mismo grupo."},
    {"Group playing: %d players, input delay %d frames (%d ms)",
     "Groupe en jeu : %d joueurs, délai d'entrée %d images (%d ms)",
     "Gruppe spielt: %d Spieler, Eingabeverzögerung %d Bilder (%d ms)",
     "Squadra in gioco: %d giocatori, ritardo input %d fotogrammi (%d ms)",
     // Short on purpose: this line is drawn without wrapping and fills the window's width.
     "Grupo jugando: %d jugadores, retardo %d fotogramas (%d ms)"},
    {"Input delay for a new group: %d frames (%d ms)",
     "Délai d'entrée pour un nouveau groupe : %d images (%d ms)",
     "Eingabeverzögerung für eine neue Gruppe: %d Bilder (%d ms)",
     "Ritardo input per una nuova squadra: %d fotogrammi (%d ms)",
     "Retardo de entrada para un grupo nuevo: %d fotogramas (%d ms)"},
    {"Set automatically from everyone's ping when the group is made. Each button press takes\n"
     "this long to show up, for everyone alike; if the network gets slower than this, the game\n"
     "slows down rather than breaking.",
     "Réglé automatiquement d'après le ping de chacun à la création du groupe. Chaque appui met\n"
     "ce temps à apparaître, pour tout le monde pareil ; si le réseau ralentit davantage, le jeu\n"
     "ralentit au lieu de casser.",
     "Wird beim Erstellen der Gruppe automatisch aus allen Pings gesetzt. Jeder Tastendruck\n"
     "braucht so lange, bis er erscheint, für alle gleich; wird das Netz langsamer, läuft das\n"
     "Spiel langsamer, statt abzubrechen.",
     "Impostato automaticamente dal ping di tutti alla creazione della squadra. Ogni pressione\n"
     "impiega questo tempo a comparire, uguale per tutti; se la rete rallenta oltre, il gioco\n"
     "rallenta invece di interrompersi.",
     "Se ajusta solo según el ping de todos al crear el grupo. Cada pulsación tarda\n"
     "este tiempo en aparecer, igual para todos; si la red se vuelve más lenta, el juego\n"
     "se ralentiza en vez de romperse."},
    {"Rollback: your buttons respond at once, the others' are guessed until they arrive.",
     "Rollback : vos boutons répondent aussitôt, ceux des autres sont devinés jusqu'à leur arrivée.",
     "Rollback: Deine Tasten reagieren sofort, die der anderen werden geschätzt, bis sie ankommen.",
     "Rollback: i tuoi pulsanti rispondono subito, quelli degli altri sono previsti finché non arrivano.",
     "Rollback: tus botones responden al instante; los de los demás se predicen hasta que llegan."},
    {"Rollback for a new group: every player here has it.",
     "Rollback pour un nouveau groupe : tous les joueurs ici l'ont.",
     "Rollback für eine neue Gruppe: Alle Spieler hier haben es.",
     "Rollback per una nuova squadra: tutti i giocatori qui ce l'hanno.",
     "Rollback para un grupo nuevo: todos los jugadores aquí lo tienen."},
    {"Rollback is off: this PC could not keep up with it.", "Rollback désactivé : ce PC n'a pas pu suivre.",
     "Rollback ist aus: Dieser PC kam nicht mit.",
     "Rollback disattivato: questo PC non è riuscito a starci dietro.",
     "Rollback desactivado: este PC no pudo seguir el ritmo."},
    {"Start the game's multiplayer: one player chooses Create a group, the others Join a group.",
     "Lancez le multijoueur du jeu : un joueur choisit Créer un groupe, les autres Rejoindre un groupe.",
     "Starte den Mehrspieler des Spiels: Ein Spieler wählt Gruppe erstellen, die anderen Gruppe beitreten.",
     "Avvia il multigiocatore del gioco: un giocatore sceglie Crea una squadra, gli altri Unisciti a una "
     "squadra.",
     "Inicia el multijugador del juego: un jugador elige Crear un grupo y los demás Unirse a un grupo."},

    // Chat and the system lines the room writes into it (translated where they are produced, so the
    // console UI shows them translated too).
    {"Say something", "Dites quelque chose", "Sag etwas", "Scrivi qualcosa", "Di algo"},
    {"Send", "Envoyer", "Senden", "Invia", "Enviar"},
    {"A player", "Un joueur", "Ein Spieler", "Un giocatore", "Un jugador"},
    {"You joined \"%s\".", "Vous avez rejoint « %s ».", "Du bist \"%s\" beigetreten.",
     "Ti sei unito a \"%s\".", "Te has unido a \"%s\"."},
    {"%s joined the room.", "%s a rejoint le salon.", "%s ist dem Raum beigetreten.",
     "%s si è unito alla stanza.", "%s se ha unido a la sala."},
    {"%s left the room.", "%s a quitté le salon.", "%s hat den Raum verlassen.",
     "%s ha lasciato la stanza.", "%s ha salido de la sala."},
    {"%s's connection dropped. Waiting for them...", "La connexion de %s a été perdue. En attente...",
     "Die Verbindung von %s ist abgebrochen. Warte auf sie...",
     "La connessione di %s è caduta. In attesa...", "Se ha perdido la conexión de %s. Esperando..."},
    {"%s is back.", "%s est de retour.", "%s ist zurück.", "%s è tornato.", "%s ha vuelto."},

    // The hold overlay: a player dropped, or this console lost the relay.
    {"CONNECTION TO THE RELAY LOST.", "CONNEXION AU RELAIS PERDUE.", "VERBINDUNG ZUM RELAY VERLOREN.",
     "CONNESSIONE AL RELAY PERSA.", "CONEXIÓN CON EL RELÉ PERDIDA."},
    {"RECONNECTING...", "RECONNEXION...", "NEU VERBINDEN...", "RICONNESSIONE...", "RECONECTANDO..."},
    {"Connection to the relay lost. Reconnecting...", "Connexion au relais perdue. Reconnexion...",
     "Verbindung zum Relay verloren. Neu verbinden...", "Connessione al relay persa. Riconnessione...",
     "Conexión con el relé perdida. Reconectando..."},
    {"Waiting for %s...", "En attente de %s...", "Warte auf %s...", "In attesa di %s...",
     "Esperando a %s..."},
    {"Their connection dropped. The game is paused for everyone until they are back.",
     "Sa connexion a été perdue. Le jeu est en pause pour tout le monde jusqu'à son retour.",
     "Die Verbindung ist abgebrochen. Das Spiel pausiert für alle, bis sie zurück sind.",
     "La sua connessione è caduta. Il gioco è in pausa per tutti finché non torna.",
     "Se ha perdido su conexión. El juego está en pausa para todos hasta que vuelva."},
    {"The game is paused for everyone until this console is back.",
     "Le jeu est en pause pour tout le monde jusqu'au retour de cette console.",
     "Das Spiel pausiert für alle, bis diese Konsole zurück ist.",
     "Il gioco è in pausa per tutti finché questa console non torna.",
     "El juego está en pausa para todos hasta que vuelva esta consola."},
    {"then the group ends", "puis le groupe prend fin", "dann endet die Gruppe", "poi la squadra termina",
     "después el grupo termina"},
    {"Return to lobby", "Retour au lobby", "Zurück zur Lobby", "Torna alla lobby", "Volver al lobby"},
    {"or hold Start", "ou maintenez Start", "oder Start halten", "o tieni premuto Start",
     "o mantén Start"},
    {"or hold Start (1.5s)", "ou maintenez Start (1,5 s)", "oder Start halten (1,5 s)",
     "o tieni premuto Start (1,5 s)", "o mantén Start (1,5 s)"},
    {"Stop waiting: the game's session ends for everyone (you stay in the room).",
     "Arrêter d'attendre : la session du jeu prend fin pour tout le monde (vous restez dans le salon).",
     "Nicht mehr warten: Die Spielsitzung endet für alle (du bleibst im Raum).",
     "Smetti di aspettare: la sessione di gioco termina per tutti (resti nella stanza).",
     "Dejar de esperar: la sesión del juego termina para todos (tú sigues en la sala)."},
    {"Stop waiting: the game's session ends on this console.",
     "Arrêter d'attendre : la session du jeu prend fin sur cette console.",
     "Nicht mehr warten: Die Spielsitzung endet auf dieser Konsole.",
     "Smetti di aspettare: la sessione di gioco termina su questa console.",
     "Dejar de esperar: la sesión del juego termina en esta consola."},

    // Dialogs. Their ImGui popup ids stay English; only the titles below are translated.
    {"Create room", "Créer un salon", "Raum erstellen", "Crea stanza", "Crear sala"},
    {"none (open room)", "aucun (salon ouvert)", "keins (offener Raum)", "nessuna (stanza aperta)",
     "ninguna (sala abierta)"},
    {"Up to 4 players. Same build and matching mods required.",
     "Jusqu'à 4 joueurs. Même version et mods identiques requis.",
     "Bis zu 4 Spieler. Gleiche Version und passende Mods nötig.",
     "Fino a 4 giocatori. Stessa versione e mod corrispondenti.",
     "Hasta 4 jugadores. Se requiere la misma versión y los mismos mods."},
    {"Room password", "Mot de passe du salon", "Raum-Passwort", "Password della stanza",
     "Contraseña de la sala"},
    {"\"%s\" is locked.", "« %s » est verrouillé.", "\"%s\" ist gesperrt.", "\"%s\" è bloccata.",
     "\"%s\" está bloqueada."},
    {"e.g. My relay", "ex. Mon relais", "z. B. Mein Relay", "es. Il mio relay", "p. ej. Mi relé"},
    {"host name or IP", "nom d'hôte ou IP", "Hostname oder IP", "nome host o IP", "nombre de host o IP"},
    {"Remove player?", "Supprimer le joueur ?", "Spieler entfernen?", "Rimuovere il giocatore?",
     "¿Eliminar jugador?"},
    {"Remove %s from the room?", "Supprimer %s du salon ?", "%s aus dem Raum entfernen?",
     "Rimuovere %s dalla stanza?", "¿Eliminar a %s de la sala?"},
    {"They cannot come back to this room for 30 minutes.",
     "Cette personne ne pourra pas revenir dans ce salon pendant 30 minutes.",
     "Diese Person kann 30 Minuten lang nicht in diesen Raum zurückkehren.",
     "Non potrà tornare in questa stanza per 30 minuti.",
     "No podrá volver a esta sala durante 30 minutos."},
    {"The group playing now ends.", "Le groupe en cours prend fin.", "Die laufende Gruppe endet.",
     "La squadra in corso termina.", "El grupo en curso termina."},
    {"Leave room?", "Quitter le salon ?", "Raum verlassen?", "Lasciare la stanza?", "¿Salir de la sala?"},
    {"A group is playing. Leaving ends the game's multiplayer session for everyone in it.",
     "Un groupe est en jeu. Partir met fin à la session multijoueur du jeu pour tous ses membres.",
     "Eine Gruppe spielt gerade. Zu gehen beendet die Mehrspieler-Sitzung für alle darin.",
     "Una squadra sta giocando. Uscire termina la sessione multigiocatore per tutti i suoi membri.",
     "Un grupo está jugando. Salir termina la sesión multijugador del juego para todos sus miembros."},
    {"Stay", "Rester", "Bleiben", "Resta", "Quedarse"},
};

inline const bool kRegistered = [] {
    register_translations(kTable, sizeof(kTable) / sizeof(kTable[0]));
    return true;
}();

}  // namespace kq9e::i18n_online
