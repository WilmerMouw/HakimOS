/* Tablet texts are written in Dutch. When the profile says lang = "en", T() swaps the known ones for English.
   Included after extras.h: every lv_label_set_text() in the shell goes through T() without touching each call. */
#pragma once
#include <string.h>
extern int g_en;
static inline const char *T(const char *nl) {
    static const char *tbl[][2] = {
        {"Knopgeluid uit", "Button sound off"}, {"Annuleren", "Cancel"}, {"Tablet uitzetten?", "Turn the tablet off?"}, {"Uitzetten", "Turn off"},
        {"Wachten op de pc...", "Waiting for the PC..."}, {"Weet je het zeker?", "Are you sure?"}, {"geen verbinding", "no connection"},
        {"Apparaten laden...", "Loading devices..."}, {"Bezig...", "Working..."}, {"Bluetooth-apparaat", "Bluetooth device"}, {"Bluetooth-dienst draait niet", "Bluetooth service is not running"},
        {"Bluetooth-oortjes", "Bluetooth earbuds"}, {"Computer wint (tik voor nieuw spel)", "Computer wins (tap for a new game)"}, {"Gekopieerd naar het klembord van de pc", "Copied to the PC clipboard"},
        {"Gelijkspel (tik voor nieuw spel)", "Draw (tap for a new game)"}, {"Geluid van de pc komt uit", "PC sound comes out of"}, {"Jij wint! (tik voor nieuw spel)", "You win! (tap for a new game)"},
        {"Klembord", "Clipboard"}, {"Koppelen mislukt. Zet de oortjes in koppelmodus.", "Pairing failed. Put the earbuds in pairing mode."}, {"Koppelen...", "Pairing..."},
        {"Niets aan het spelen", "Nothing playing"}, {"Reactietest", "Reaction test"}, {"Te vroeg!", "Too early!"}, {"Verbinden...", "Connecting..."}, {"Wacht...", "Wait..."},
        {"Weer laden...", "Loading weather..."}, {"Zoeken", "Search"}, {"camera wordt gestart...", "starting camera..."}, {"kaart wordt geladen...", "loading map..."},
        {"stilstaand beeld", "still image"}, {"tik als het groen wordt", "tap when it turns green"}, {"tik om opnieuw te proberen", "tap to try again"}, {"tik om te starten", "tap to start"},
        {"tweede scherm wordt gestart...", "starting second screen..."}, {"1 vinger tekent - 2 vingers wissen - houd stil voor een nette vorm", "1 finger draws - 2 fingers erase - hold still for a neat shape"},
        {"Los van de pc", "Away from the PC"}, {"Sluit de tablet aan op je pc om weer als Stream Deck te werken.", "Connect the tablet to your PC to work as a Stream Deck again."},
        {"Sluit de tablet aan op je pc...", "Connect the tablet to your PC..."}, {"Stil", "Quiet"}, {"Geluid uit", "Sound off"}, {"Vorige", "Previous"}, {"Volgende", "Next"},
        {"Play / pauze", "Play / pause"}, {"Vergrendel", "Lock"}, {"Vernieuw", "Refresh"}, {"Opslaan", "Save"}, {"Ongedaan", "Undo"}, {"Kopieer", "Copy"}, {"Plak", "Paste"}, {"Knip", "Cut"},
        {"Bureaublad", "Desktop"}, {"Instellingen", "Settings"}, {"Rekenmachine", "Calculator"}, {"Kladblok", "Notepad"}, {"Taakbeheer", "Task manager"}, {"Verkenner", "Explorer"},
        {"Nieuw tabblad", "New tab"}, {"Sluit tabblad", "Close tab"}, {"Vensters", "Windows"}, {"Mic uit", "Mic off"}, {"Klaar", "Done"}, {"Fout", "Error"}, {"Ja", "Yes"}, {"Nee", "No"}, {"Hakim luistert...", "Hakim is listening..."},
    };
    if (!g_en || !nl) return nl;
    for (unsigned i = 0; i < sizeof tbl / sizeof tbl[0]; i++) if (!strcmp(nl, tbl[i][0])) return tbl[i][1];
    return nl;
}
#define lv_label_set_text(o, s) lv_label_set_text((o), T(s))
#define lv_label_set_text_static(o, s) lv_label_set_text_static((o), T(s))
