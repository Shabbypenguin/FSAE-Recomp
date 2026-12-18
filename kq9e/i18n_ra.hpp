// RetroAchievements UI strings (desktop prefs, achievements window, console prefs, notifications).
#pragma once

#include "i18n.hpp"

namespace kq9e::i18n_ra {

inline const Translation kTable[] = {
    {"RetroAchievements", "RetroAchievements", "RetroAchievements", "RetroAchievements", "RetroAchievements"},
    {"Enable RetroAchievements", "Activer RetroAchievements", "RetroAchievements aktivieren", "Attiva RetroAchievements", "Activar RetroAchievements"},
    {"Takes effect next time you start the game.", "Prend effet au prochain démarrage du jeu.", "Wirkt beim nächsten Start des Spiels.", "Ha effetto al prossimo avvio del gioco.", "Tiene efecto la próxima vez que inicies el juego."},
    {"RetroAchievements are turned off.", "RetroAchievements sont désactivés.", "RetroAchievements sind aus.", "RetroAchievements sono disattivati.", "RetroAchievements están desactivados."},
    {"Username", "Nom d'utilisateur", "Benutzername", "Nome utente", "Nombre de usuario"},
    {"Sign In", "Se connecter", "Anmelden", "Accedi", "Iniciar sesión"},
    {"Signed in as %s", "Connecté en tant que %s", "Angemeldet als %s", "Accesso effettuato come %s", "Sesión iniciada como %s"},
    {"Signed in as", "Connecté en tant que", "Angemeldet als", "Accesso effettuato come", "Sesión iniciada como"},
    {"Sign Out", "Se déconnecter", "Abmelden", "Esci", "Cerrar sesión"},
    {"Casual mode (softcore)", "Mode décontracté (softcore)", "Freizeitmodus (Softcore)", "Modalità casual (softcore)", "Modo casual (softcore)"},
    {"Achievements...", "Succès...", "Erfolge...", "Obiettivi...", "Logros..."},
    {"Achievements", "Succès", "Erfolge", "Obiettivi", "Logros"},
    {"Sign in to see achievements.", "Connectez-vous pour voir les succès.", "Melde dich an, um Erfolge zu sehen.", "Accedi per vedere gli obiettivi.", "Inicia sesión para ver los logros."},
    {"No achievements for this copy of the game.", "Aucun succès pour cette copie du jeu.", "Keine Erfolge für diese Kopie des Spiels.", "Nessun obiettivo per questa copia del gioco.", "No hay logros para esta copia del juego."},
    {"Group", "Groupe", "Gruppe", "Gruppo", "Grupo"},
    {"Title", "Titre", "Titel", "Titolo", "Título"},
    {"Points", "Points", "Punkte", "Punti", "Puntos"},
    {"Progress", "Progression", "Fortschritt", "Progresso", "Progreso"},
    {"No achievement set for this copy of the game.", "Aucun ensemble de succès pour cette copie du jeu.", "Kein Erfolgsset für diese Kopie des Spiels.", "Nessun set di obiettivi per questa copia del gioco.", "No hay conjunto de logros para esta copia del juego."},
    {"Please sign in to RetroAchievements again.", "Veuillez vous reconnecter à RetroAchievements.", "Bitte melde dich erneut bei RetroAchievements an.", "Accedi di nuovo a RetroAchievements.", "Vuelve a iniciar sesión en RetroAchievements."},
    {"RA user name", "Nom d'utilisateur RA", "RA-Benutzername", "Nome utente RA", "Nombre de usuario RA"},
    {"RA password", "Mot de passe RA", "RA-Passwort", "Password RA", "Contraseña RA"},
    {"RetroAchievements user name", "Nom d'utilisateur RetroAchievements", "RetroAchievements-Benutzername", "Nome utente RetroAchievements", "Nombre de usuario RetroAchievements"},
    {"RetroAchievements password", "Mot de passe RetroAchievements", "RetroAchievements-Passwort", "Password RetroAchievements", "Contraseña RetroAchievements"},
    {"Sign in to RetroAchievements", "Se connecter à RetroAchievements", "Bei RetroAchievements anmelden", "Accedi a RetroAchievements", "Iniciar sesión en RetroAchievements"},
    {"Sign out of RetroAchievements", "Se déconnecter de RetroAchievements", "Von RetroAchievements abmelden", "Esci da RetroAchievements", "Cerrar sesión en RetroAchievements"},
    {"View achievements", "Voir les succès", "Erfolge ansehen", "Vedi obiettivi", "Ver logros"},
    {"Sign-in error", "Erreur de connexion", "Anmeldefehler", "Errore di accesso", "Error de inicio de sesión"},
    {"RetroAchievements: %s", "RetroAchievements : %s", "RetroAchievements: %s", "RetroAchievements: %s", "RetroAchievements: %s"},
};

inline const bool kRegistered = [] {
    register_translations(kTable, sizeof(kTable) / sizeof(kTable[0]));
    return true;
}();

}  // namespace kq9e::i18n_ra