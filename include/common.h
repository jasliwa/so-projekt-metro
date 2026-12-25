/*
 * common.h - wspolne stale, kolory i podstawowe funkcje pomocnicze
 */

#ifndef METRO_COMMON_H
#define METRO_COMMON_H

#include <stdbool.h>
#include <stddef.h>

// Minimalne uprawnienia zasobow IPC i plikow (dostep tylko dla wlasciciela)
#define UPRAWNIENIA_IPC     0600
#define UPRAWNIENIA_PLIKU   0600

// Identyfikatory dla funkcji ftok()
#define SCIEZKA_KLUCZA_IPC  "."
#define ID_PAMIEC_DZIELONA  'M'
#define ID_SEMAFORY         'S'
#define ID_KOLEJKA_KASA     'K'
#define ID_KOLEJKA_POCIAG   'T'

// Prefiks nazwy potoku FIFO dla procesu loggera
#define PREFIKS_FIFO_LOG    "/tmp/metro_log_fifo"

// Kody kolorow w terminalu - zeby od razu bylo widac, ktory proces wypisuje tekst
#define KOLOR_RESET         "\033[0m"
#define KOLOR_MAIN          "\033[1;37m" // bialy pogrubiony
#define KOLOR_ZAWIADOWCA    "\033[1;35m" // fioletowy
#define KOLOR_KASA          "\033[1;36m" // niebieskozielony (cyjan)
#define KOLOR_MASZYNISTA    "\033[1;34m" // niebieski
#define KOLOR_PASAZER       "\033[0;32m" // zielony
#define KOLOR_VIP           "\033[1;33m" // zolty pogrubiony
#define KOLOR_OSTRZEZENIE   "\033[0;33m" // zolty
#define KOLOR_BLAD          "\033[1;31m" // czerwony

// Kierunek jazdy pociagu lub podrozy pasazera
typedef enum {
    KIERUNEK_BRAK = 0,
    KIERUNEK_A    = 1,
    KIERUNEK_B    = 2
} Kierunek;

/* --- Funkcje pomocnicze (napisane w pliku src/utils.c) --- */

// Wypisuje blad systemowy (z kodem errno) i natychmiast konczy program
void blad_krytyczny(const char *opis);

// Wypisuje ostrzezenie systemowe (z kodem errno), ale NIE konczy programu
void ostrzezenie_systemowe(const char *opis);

// Usypia proces na podana liczbe milisekund (uzywa nanosleep, bez petli busy-waiting)
int czekaj_ms(long ms);

// Usypia proces na czas symulacji (w ms) podzielony przez skale przyspieszenia (-s)
// Np. dla ms=5000 i skala_czasu=10 proces spi 500 ms (10x szybciej)
int czekaj_symulacji_ms(long ms, int skala_czasu);

// Zamienia Kierunek na zwykly napis ("A", "B" albo "BRAK")
const char *kierunek_na_tekst(Kierunek k);

#endif
