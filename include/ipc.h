/*
 * ipc.h - pamiec dzielona (SHM), semafory (SEM) i kolejki komunikatow (MSG)
 */

#ifndef METRO_IPC_H
#define METRO_IPC_H

#include "common.h"
#include "config.h"

#include <stdbool.h>
#include <sys/types.h>

// Liczba wejsc do pociagu:
// indeks 0 i 1 -> wejscia dla pasazerow z bagazem podrecznym
// indeks 2 -> tylne wejscie dla pasazerow z rowerami
#define LICZBA_WEJSC          3
#define WEJSCIE_BAGAZ_1       0
#define WEJSCIE_BAGAZ_2       1
#define WEJSCIE_ROWER         2

// Typy wiadomosci (pole mtype) dla kolejek komunikatow Kasy i Pociagu.
// W msgrcv() wartosc ujemna (-2) powoduje, ze Linux najpierw odda mtype=1 (VIP),
// a dopiero gdy nie ma juz zadnego VIP-a, odda mtype=2 (zwykly pasazer).
// Odpowiedzi wracaja z mtype = PID pasazera (PID procesu uzytkownika jest zawsze > 2).
#define MSG_TYP_VIP 1
#define MSG_TYP_ZWYKLY 2
#define MSG_TYP_ODBIERZ_ZADANIE -2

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
    bool stacja_zamknieta;    // ustawiane na true po sygnale SIGUSR2 od Zawiadowcy
    bool koniec_symulacji;    // ustawiane na true, gdy cala symulacja konczy prace

    // Stan aktualnego pociagu na stacji (na stacji stoi maksymalnie 1 pociag naraz)
    Kierunek ogloszony_kierunek; // kierunek A lub B ogloszony przez Zawiadowce
    int aktywny_pociag_id;  // numer pociagu na stacji (-1 oznacza brak pociagu)
    pid_t aktywny_pociag_pid; // PID maszynisty stojacego aktualnie na stacji
    bool drzwi_otwarte;      // czy pasazerowie moga obecnie wsiadac
    int pasazerow_w_pociagu;// ile osob juz wsiadlo do stojacego pociagu (<= P)
    int rowerow_w_pociagu;  // ile rowerow jest w stojacym pociagu (<= R)

    // Stan 3 wejsc do pociagu (w kazdym wejsciu moze byc max 1 osoba naraz)
    int w_wejsciu[LICZBA_WEJSC];       // 0 = wejscie puste, 1 = ktos wlasnie przechodzi
    int kolejka_wejscie[LICZBA_WEJSC]; // ile osob czeka w kolejce do danego wejscia

    // Statystyki symulacji (do podsumowania w logu)
    int wygenerowanych_pasazerow;
    int sprzedanych_biletow;
    int przewiezionych_pasazerow;
    int zrealizowanych_kursow;
} StanStacji;

// Paczka przesylana przez kolejke Kasy (kupno/rejestracja biletu oraz odpowiedz z biletem)
typedef struct {
    long mtype;          // pierwsze pole MUSI byc typu long (> 0): 1=VIP, 2=zwykly, lub PID (odpowiedz)
    pid_t pid_pasazera;  // PID pasazera (na ten numer Kasa wysle bilet zwrotny; 0 = znak zamkniecia Kasy)
    Kierunek kierunek;   // wybrany kierunek podrozy (A lub B)
    bool czy_vip;        // true = VIP (nie placi i ma priorytet)
    bool ma_rower;       // true = pasazer wchodzi z rowerem
    bool ma_dziecko;     // true = rodzic z dzieckiem < 8 lat (2 osoby)
    int nr_biletu;       // numer biletu nadany przez Kase (0 oznacza brak/odmowe)
    bool bilet_wazny;    // odpowiedz Kasy: true = bilet wydany i zarejestrowany
} KomunikatKasa;

// Paczka przesylana przez kolejke Pociagu (okazanie biletu Maszyniscie i decyzja o wejsciu)
typedef struct {
    long mtype;             // pierwsze pole MUSI byc typu long (> 0): 1=VIP, 2=zwykly, lub PID (odpowiedz)
    pid_t pid_pasazera;     // PID pasazera (na ten numer Maszynista odesle decyzje)
    int nr_biletu;          // numer biletu okazany Maszyniscie przy wejsciu
    bool bilet_wazny;       // czy bilet jest wazny
    Kierunek kierunek;      // kierunek podrozy pasazera
    bool czy_vip;           // czy pasazer jest VIP
    bool ma_rower;          // czy pasazer ma rower (sprawdzany limit R)
    int liczba_osob;        // 1 (sam pasazer) lub 2 (rodzic + dziecko < 8 lat, limit P)
    bool zgoda_na_wejscie;  // odpowiedz Maszynisty: true = mozna wsiasc, false = brak miejsca / odmowa
} KomunikatPociag;

/* --- Funkcje klucza IPC i pamieci dzielonej (napisane w src/ipc.c) --- */

// Tworzy klucz IPC za pomoca ftok() na podstawie katalogu projektu i literki (np. 'M', 'S', 'K', 'T')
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

/* --- Funkcje semaforow (napisane w src/ipc.c) --- */

// Tworzy zestaw semaforow (uprawnienia 0600) i ustawia ich wartosci poczatkowe
// Wywoluje tylko proces main. Zwraca semid (>= 0) lub -1 przy bledzie
int sem_utworz(key_t klucz);

// Pobiera ID istniejacego zestawu semaforow (dla procesow potomnych)
// Zwraca semid (>= 0) lub -1 przy bledzie
int sem_dolacz(key_t klucz);

// Opuszcza wybrany semafor o 1 (zajmuje dostep do pamieci dzielonej, np. SEM_SHM; ponawia po EINTR)
// Zwraca 0 = OK, -1 = blad
int sem_opusc(int semid, int nr_semafora);

// Czeka w uspieniu na semafor (np. Zawiadowca na pociag), ale przerywa czekanie po sygnale (Ctrl+C)
// Zwraca: 0 = semafor zajety, 1 = przerwano sygnalem (EINTR), -1 = blad lub semafor usuniety
int sem_czekaj(int semid, int nr_semafora);

// Podnosi wybrany semafor o 1 (zwalnia dostep i budzi czekajacy proces)
// Zwraca 0 = OK, -1 = blad
int sem_podnies(int semid, int nr_semafora);

// Usuwa caly zestaw semaforow z systemu Linux (semctl + IPC_RMID)
// Wywoluje tylko proces main przy sprzataniu. Zwraca 0 = OK, -1 = blad
int sem_usun(int semid);

/* --- Funkcje kolejek komunikatow (napisane w src/ipc.c) --- */

// Tworzy nowa kolejke komunikatow z uprawnieniami 0600 (wywoluje tylko main)
// Zwraca msgid (>= 0) lub -1 przy bledzie
int msg_utworz(key_t klucz);

// Pobiera ID istniejacej kolejki komunikatow (dla procesow potomnych)
// Zwraca msgid (>= 0) lub -1 przy bledzie
int msg_dolacz(key_t klucz);

// Wysyla strukture do kolejki komunikatow (rozmiar_caly = sizeof(struktura), w srodku odejmujemy mtype)
// Zwraca 0 = OK, -1 = blad
int msg_wyslij(int msgid, const void *komunikat, size_t rozmiar_caly);

// Odbiera z kolejki wiadomosc pasujaca do 'typ' (przerywa czekanie od razu po sygnale, np. Ctrl+C)
// Zwraca: 0 = odebrano, 1 = przerwano sygnalem (EINTR), -1 = blad lub kolejka usunieta
int msg_odbierz(int msgid, void *komunikat, size_t rozmiar_caly, long typ);

// Usuwa kolejke komunikatow z systemu Linux (msgctl + IPC_RMID)
// Wywoluje tylko proces main przy sprzataniu. Zwraca 0 = OK, -1 = blad
int msg_usun(int msgid);

#endif
