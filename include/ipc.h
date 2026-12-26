/*
 * ipc.h - pamiec dzielona (SHM) i semafory (SEM) System V
 */

#ifndef METRO_IPC_H
#define METRO_IPC_H

#include "common.h"
#include "config.h"

#include <stdbool.h>
#include <sys/types.h>

// Liczba wejsc do pociagu:
//   indeks 0 i 1 -> wejscia dla pasazerow z bagazem podrecznym
//   indeks 2     -> tylne wejscie dla pasazerow z rowerami
#define LICZBA_WEJSC          3
#define WEJSCIE_BAGAZ_1       0
#define WEJSCIE_BAGAZ_2       1
#define WEJSCIE_ROWER         2

// Indeksy pojedynczych semaforow w naszym wspolnym zestawie (tablicy) semaforow.
// Ostatni element (LICZBA_SEMAFOROW) automatycznie podaje ich laczna liczbe (= 7).
typedef enum {
    SEM_SHM = 0,            // start 1: klodka (mutex) na pamiec dzielona StanStacji
    SEM_STACJA,             // start 1: na stacji stoi max 1 pociag naraz
    SEM_WEJSCIE_0,          // start 1: wejscie #1 (bagaz podreczny, max 1 osoba naraz)
    SEM_WEJSCIE_1,          // start 1: wejscie #2 (bagaz podreczny, max 1 osoba naraz)
    SEM_WEJSCIE_2,          // start 1: wejscie #3 (tylne dla rowerow, max 1 osoba naraz)
    SEM_ZAWIADOWCA_ZADANIE, // start 0: sygnal dla Zawiadowcy, zeby oglosil kierunek
    SEM_KIERUNEK_OGLOSZONY, // start 0: odpowiedz Zawiadowcy dla Maszynisty, ze kierunek gotowy
    LICZBA_SEMAFOROW        // laczna liczba semaforow w zestawie (7)
} IndeksSemafora;

// Glowna struktura trzymana w pamieci dzielonej (widoczna dla wszystkich procesow)
typedef struct {
    // Wspolna konfiguracja i sciezka do potoku FIFO loggera
    Konfiguracja cfg;
    char         sciezka_fifo[MAX_DLUGOSC_SCIEZKI];

    // Numery PID waznych procesow (przydatne m.in. do wysylania sygnalow)
    pid_t pid_main;
    pid_t pid_logger;
    pid_t pid_zawiadowca;
    pid_t pid_kasa;
    pid_t pid_generator;
    pid_t pid_maszynistow[MAX_POCIAGOW];

    // Flagi sterujace dzialaniem stacji
    bool stacja_zamknieta; // ustawiane na true po sygnale SIGUSR2 od Zawiadowcy
    bool koniec_symulacji; // ustawiane na true, gdy cala symulacja konczy prace

    // Stan aktualnego pociagu na stacji (na stacji stoi maksymalnie 1 pociag naraz)
    Kierunek ogloszony_kierunek; // kierunek A lub B ogloszony przez Zawiadowce
    int aktywny_pociag_id; // numer pociagu na stacji (-1 oznacza brak pociagu)
    pid_t aktywny_pociag_pid; // PID maszynisty stojacego aktualnie na stacji
    bool drzwi_otwarte; // czy pasazerowie moga obecnie wsiadac
    int pasazerow_w_pociagu;// ile osob juz wsiadlo do stojacego pociagu (<= P)
    int rowerow_w_pociagu; // ile rowerow jest w stojacym pociagu (<= R)

    // Stan 3 wejsc do pociagu (w kazdym wejsciu moze byc max 1 osoba naraz)
    int w_wejsciu[LICZBA_WEJSC]; // 0 = wejscie puste, 1 = ktos wlasnie przechodzi
    int kolejka_wejscie[LICZBA_WEJSC]; // ile osob czeka w kolejce do danego wejscia

    // Statystyki symulacji (do podsumowania w logu)
    int wygenerowanych_pasazerow;
    int sprzedanych_biletow;
    int przewiezionych_pasazerow;
    int zrealizowanych_kursow;
} StanStacji;

/* --- Funkcje klucza IPC i pamieci dzielonej (napisane w src/ipc.c) --- */

// Tworzy klucz IPC za pomoca ftok() na podstawie katalogu projektu i literki (np. 'M', 'S')
// Zwraca klucz lub -1 przy bledzie
key_t utworz_klucz_ipc(char id_projektu);

// Tworzy segment pamieci dzielonej (uprawnienia 0600), dolacza go i zeruje
// Wywoluje tylko proces main. Zwraca 0 = OK, -1 = blad
int shm_utworz(key_t klucz, int *out_shmid, StanStacji **out_stan);

// Dolacza sie do istniejacego segmentu pamieci dzielonej (dla procesow potomnych)
// Zwraca 0 = OK, -1 = blad
int shm_dolacz(key_t klucz, int *out_shmid, StanStacji **out_stan);

// Odlacza pamiec dzielona od biezacego procesu (shmdt)
// Zwraca 0 = OK, -1 = blad
int shm_odlacz(StanStacji *stan);

// Usuwa segment pamieci dzielonej z systemu Linux (shmctl + IPC_RMID)
// Wywoluje tylko proces main przy sprzataniu. Zwraca 0 = OK, -1 = blad
int shm_usun(int shmid);

/* --- Funkcje semaforow System V (napisane w src/ipc.c) --- */

// Tworzy zestaw semaforow (uprawnienia 0600) i ustawia ich wartosci poczatkowe
// Wywoluje tylko proces main. Zwraca semid (>= 0) lub -1 przy bledzie
int sem_utworz(key_t klucz);

// Pobiera ID istniejacego zestawu semaforow (dla procesow potomnych)
// Zwraca semid (>= 0) lub -1 przy bledzie
int sem_dolacz(key_t klucz);

// Opuszcza wybrany semafor o 1 (operacja P / lock / czekanie bez obciazania CPU)
// Zwraca 0 = OK, -1 = blad
int sem_opusc(int semid, int nr_semafora);

// Podnosi wybrany semafor o 1 (operacja V / unlock / obudzenie czekajacego procesu)
// Zwraca 0 = OK, -1 = blad
int sem_podnies(int semid, int nr_semafora);

// Usuwa caly zestaw semaforow z systemu Linux (semctl + IPC_RMID)
// Wywoluje tylko proces main przy sprzataniu. Zwraca 0 = OK, -1 = blad
int sem_usun(int semid);

#endif
