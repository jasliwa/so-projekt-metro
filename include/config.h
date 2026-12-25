/*
 * config.h - struktura z ustawieniami symulacji i funkcje do ich sprawdzania
 */

#ifndef METRO_CONFIG_H
#define METRO_CONFIG_H

#include <stdbool.h>

// Domyslne wartosci parametrow (gdy uruchomimy ./bin/main bez zadnych flag)
#define DOMYSLNIE_POCIAGOW          3
#define DOMYSLNIE_POJEMNOSC         10
#define DOMYSLNIE_MAX_ROWEROW       3
#define DOMYSLNIE_CZAS_POSTOJU_S    5
#define DOMYSLNIE_KURS_A_MIN_S      4
#define DOMYSLNIE_KURS_A_MAX_S      8
#define DOMYSLNIE_KURS_B_MIN_S      5
#define DOMYSLNIE_KURS_B_MAX_S      10
#define DOMYSLNIE_PASAZEROW         40
#define DOMYSLNIE_CZAS_SYMULACJI_S  0   // 0 oznacza brak limitu czasu
#define DOMYSLNA_SKALA_CZASU        1   // 1 = czas rzeczywisty (10 = 10x szybciej)
#define DOMYSLNY_PLIK_LOGOW         "logs/metro.log"

// Bezpieczne granice parametrow, zeby nie przeciazyc serwera torus
#define MIN_POCIAGOW                1
#define MAX_POCIAGOW                50
#define MIN_POJEMNOSC               2   // min. 2, zeby rodzic z dzieckiem mogl wsiasc
#define MAX_POJEMNOSC               500
#define MIN_CZAS_POSTOJU_S          1
#define MAX_CZAS_POSTOJU_S          300
#define MIN_CZAS_KURSU_S            1
#define MAX_CZAS_KURSU_S            300
#define MAX_PASAZEROW               5000
#define MIN_SKALA_CZASU             1
#define MAX_SKALA_CZASU             1000

// Zapas wolnych procesow na torusie dla SSH i VS Code
#define ZAPAS_PROCESOW_TORUS        64
// Stale procesy programu: main, logger, zawiadowca, kasa, generator
#define STALE_PROCESY_SYSTEMU       5

#define MAX_DLUGOSC_SCIEZKI         256

// Jedna struktura trzymajaca wszystkie parametry uruchomienia symulacji
typedef struct {
    int  liczba_pociagow;           // N - ile pociagow jezdzi
    int  pojemnosc_pociagu;         // P - ile osob miesci sie w pociagu
    int  max_rowerow;               // R - ile max rowerow w pociagu (0 <= R <= P)
    int  czas_postoju_s;            // T - czas postoju pociagu na stacji [s]
    int  czas_kursu_a_min;          // minimalny czas jazdy w kierunku A [s]
    int  czas_kursu_a_max;          // maksymalny czas jazdy w kierunku A [s]
    int  czas_kursu_b_min;          // minimalny czas jazdy w kierunku B [s]
    int  czas_kursu_b_max;          // maksymalny czas jazdy w kierunku B [s]
    int  liczba_pasazerow;          // ile pasazerow wygenerowac (0 = bez limitu)
    int  czas_symulacji_s;          // po ilu sekundach zamknac stacje (0 = brak limitu)
    int  skala_czasu;               // przyspieszenie symulacji (-s: 1 = 1x, 10 = 10x szybciej)
    bool uzyj_kolorow;              // czy kolorowac komunikaty w terminalu
    char plik_logow[MAX_DLUGOSC_SCIEZKI]; // gdzie zapisywac logi symulacji
} Konfiguracja;

/* --- Funkcje do obslugi konfiguracji (napisane w src/utils.c) --- */

// Wpisuje do struktury wartosci domyslne
void ustaw_domyslna_konfiguracje(Konfiguracja *cfg);

// Wypisuje na ekran instrukcje uzycia programu (po wpisaniu ./bin/main -h)
void wypisz_pomoc(const char *nazwa_programu);

// Czyta flagi wpisane w terminalu (-n, -p, -r, -t, -m, -d, -l, -C, -h)
// Zwraca: 0 = OK, 1 = wyswietlono pomoc (-h), -1 = blad w argumentach
int wczytaj_argumenty(int argc, char *argv[], Konfiguracja *cfg);

// Sprawdza czy parametry maja sens (np. R <= P) oraz limit procesow w systemie
// Zwraca: 0 = wszystko OK, -1 = blad walidacji
int sprawdz_konfiguracje(const Konfiguracja *cfg);

// Wypisuje ladna tabelke z aktualnymi ustawieniami na ekran
void wypisz_konfiguracje(const Konfiguracja *cfg);

#endif
