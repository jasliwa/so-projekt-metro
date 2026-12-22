/*
 * main.c - glowny program uruchamiajacy symulacje metra
 *
 * Etap 1:
 *   - ustawia domyslna konfiguracje,
 *   - wczytuje parametry z linii polecen,
 *   - sprawdza poprawnosc danych i limit procesow na torusie,
 *   - wypisuje podsumowanie.
 *
 * W kolejnych etapach ten plik bedzie uruchamial loggera, tworzyl zasoby IPC,
 * uruchamial pozostale procesy (fork + exec) i sprzatal po sobie na koniec.
 *
 */

#include "common.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char *argv[]) {
    Konfiguracja cfg;

    // 1. Wpisujemy bezpieczne wartosci domyslne
    ustaw_domyslna_konfiguracje(&cfg);

    // 2. Nadpisujemy je tym, co uzytkownik podal w terminalu (np. -n 4 -p 12)
    int wynik_argumentow = wczytaj_argumenty(argc, argv, &cfg);
    if (wynik_argumentow == 1) {
        // Uzytkownik wpisal -h (pomoc) - konczymy normalnie
        return EXIT_SUCCESS;
    }
    if (wynik_argumentow < 0) {
        return EXIT_FAILURE;
    }

    // 3. Sprawdzamy, czy podane liczby maja sens i czy miescimy sie w limicie procesow
    if (sprawdz_konfiguracje(&cfg) != 0) {
        return EXIT_FAILURE;
    }

    // 4. Wypisujemy aktywna konfiguracje
    wypisz_konfiguracje(&cfg);

    printf("\n[MAIN] Etap 1 zakonczony pomyslnie: parametry i limity systemowe poprawne.\n");
    return EXIT_SUCCESS;
}
