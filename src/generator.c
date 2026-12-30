/*
 * generator.c - dwuwatkowy proces tworzacy pasazerow i sprzatajacy ich bez zombie
 *
 * Architektura z 2 watkami (pthread_create / pthread_join / pthread_mutex):
 *   - Watek 1 (glowny): tworzy kolejne procesy ./bin/pasazer w losowych odstepach czasu.
 *   - Watek 2 (sprzatajacy): w tle odbiera zakonczone procesy pasazerow przez waitpid(-1),
 *     dzieki czemu nawet przy duzej liczbie pasazerow nigdy nie powstaja procesy zombie.
 */

#include "common.h"
#include "config.h"
#include "ipc.h"
#include "logger.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// Flaga ustawiana przy sygnale SIGINT (Ctrl+C) lub SIGTERM
static volatile sig_atomic_t otrzymano_stop = 0;

// Wspolne liczniki dla obu watkow generatora chronione przez mutex watkowy (pthread_mutex_t)
static pthread_mutex_t mutex_liczniki = PTHREAD_MUTEX_INITIALIZER;
static int utworzonych_pasazerow = 0; // ile procesow pasazerow juz stworzyl Watek 1
static int odebranych_pasazerow = 0;  // ile z nich juz odebral Watek 2 przez waitpid()
static bool koniec_tworzenia = false; // Watek 1 ustawia true, gdy przestaje tworzyc pasazerow

static void obsluga_stop(int numer_sygnalu) {
    otrzymano_stop = numer_sygnalu;
}

static void zainstaluj_sygnaly(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_stop;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("generator: sigaction(SIGINT)");
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("generator: sigaction(SIGTERM)");
    }
}

// Uruchamia jeden proces ./bin/pasazer z jego numerem porzadkowym w argv[1]
static pid_t uruchom_pasazera(int nr_pasazera) {
    pid_t pid = fork();
    if (pid == -1) {
        return -1;
    }

    if (pid == 0) {
        char program[] = "./bin/pasazer";
        char nr_tekst[16];
        snprintf(nr_tekst, sizeof(nr_tekst), "%d", nr_pasazera);

        char *argumenty[] = {
            program,  // argv[0]
            nr_tekst, // argv[1] = numer pasazera (#1, #2, ...)
            NULL
        };

        execv(program, argumenty);
        blad_krytyczny("generator: execv(./bin/pasazer)");
    }

    return pid;
}

// Watek 2 (sprzatajacy): odbiera zakonczonych pasazerow przez blokujace waitpid(-1)
static void *watek_odbierania_pasazerow(void *arg) {
    (void)arg; // parametr nieuzywany - unikamy ostrzezenia kompilatora

    while (1) {
        // Sprawdzamy pod mutexem, ile procesow pasazerow nadal dziala i czy Watek 1 juz skonczyl
        pthread_mutex_lock(&mutex_liczniki);
        int aktywnych = utworzonych_pasazerow - odebranych_pasazerow;
        bool czy_koniec = koniec_tworzenia;
        pthread_mutex_unlock(&mutex_liczniki);

        if (aktywnych > 0) {
            // Czekamy blokujaco (0% CPU) na zakonczenie DOWOLNEGO naszego pasazera (-1)
            int status = 0;
            pid_t zakonczony = waitpid(-1, &status, 0);
            if (zakonczony > 0) {
                pthread_mutex_lock(&mutex_liczniki);
                odebranych_pasazerow++;
                pthread_mutex_unlock(&mutex_liczniki);
            } else if (zakonczony == -1 && errno == EINTR) {
                continue; // przerwal sygnal - odbieramy dalej, zeby nie zostal zaden zombie
            } else if (zakonczony == -1 && errno != ECHILD) {
                ostrzezenie_systemowe("generator: waitpid(pasazer)");
                break;
            }
        } else if (czy_koniec) {
            // Watek 1 zakonczyl tworzenie i wszyscy pasazerowie zostali juz odebrani
            break;
        } else {
            // Chwilowo 0 aktywnych pasazerow, ale Watek 1 jeszcze tworzy kolejnych
            czekaj_ms(20);
        }
    }

    return NULL;
}

int main(void) {
    zainstaluj_sygnaly();
    // Startujemy losowanie czasem + PID, zeby kazde uruchomienie mialo inne odstepy pasazerow
    srand((unsigned int)time(NULL) + (unsigned int)getpid());

    // 1. Wyliczamy klucze IPC ('M' i 'S') i dolaczamy sie do SHM oraz SEM
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    if (klucz_shm == (key_t)-1 || klucz_sem == (key_t)-1) {
        return EXIT_FAILURE;
    }

    int shmid = -1;
    StanStacji *stan = NULL;
    if (shm_dolacz(klucz_shm, &shmid, &stan) != 0) {
        return EXIT_FAILURE;
    }

    int semid = sem_dolacz(klucz_sem);
    if (semid == -1) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    // 2. Pobieramy konfiguracje i sciezke FIFO z pamieci dzielonej
    Konfiguracja cfg;
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    sem_opusc(semid, SEM_SHM);
    cfg = stan->cfg;
    snprintf(sciezka_fifo, sizeof(sciezka_fifo), "%s", stan->sciezka_fifo);
    sem_podnies(semid, SEM_SHM);

    // 3. Laczymy sie z loggerem
    if (logger_polacz(sciezka_fifo) != 0) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    // 4. Uruchamiamy Watek 2 (sprzatajacy pasazerow przez waitpid) za pomoca pthread_create()
    pthread_t watek_sprzatajacy;
    int blad_watku = pthread_create(&watek_sprzatajacy, NULL, watek_odbierania_pasazerow, NULL);
    if (blad_watku != 0) {
        errno = blad_watku;
        ostrzezenie_systemowe("generator: pthread_create");
        logger_rozlacz();
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    logger_wyslij(ROLA_MAIN, "Generator uruchomiony (2 watki pthread, limit M=%d pasazerow).",
                  cfg.liczba_pasazerow);

    // 5. Watek 1: tworzymy pasazerow w losowych odstepach czasu, az do limitu M lub konca
    int nr = 0;
    while (otrzymano_stop == 0) {
        // Sprawdzamy, czy main albo Zawiadowca nie oglosil konca/zamkniecia stacji
        bool zakoncz = false;
        sem_opusc(semid, SEM_SHM);
        if (stan->koniec_symulacji || stan->stacja_zamknieta) {
            zakoncz = true;
        }
        sem_podnies(semid, SEM_SHM);

        if (zakoncz) {
            break;
        }
        if (cfg.liczba_pasazerow > 0 && nr >= cfg.liczba_pasazerow) {
            break; // wygenerowano juz wszystkich M pasazerow
        }

        nr++;
        pid_t pid_p = uruchom_pasazera(nr);
        if (pid_p == -1) {
            ostrzezenie_systemowe("generator: fork(pasazer)");
            break;
        }

        // Zwiekszamy licznik dla Watku 2 (pod mutexem watkowym) oraz statystyke w SHM
        pthread_mutex_lock(&mutex_liczniki);
        utworzonych_pasazerow++;
        pthread_mutex_unlock(&mutex_liczniki);

        sem_opusc(semid, SEM_SHM);
        stan->wygenerowanych_pasazerow++;
        sem_podnies(semid, SEM_SHM);

        // Losowy odstep (50..200 ms) miedzy kolejnymi pasazerami skalowany flaga -s
        int losowy_odstep_ms = 50 + (rand() % 151);
        czekaj_symulacji_ms(losowy_odstep_ms, cfg.skala_czasu);
    }

    // 6. Informujemy Watek 2, ze nie bedzie juz nowych pasazerow i czekamy az odbierze wszystkich
    pthread_mutex_lock(&mutex_liczniki);
    koniec_tworzenia = true;
    pthread_mutex_unlock(&mutex_liczniki);

    int blad_join = pthread_join(watek_sprzatajacy, NULL);
    if (blad_join != 0) {
        errno = blad_join;
        ostrzezenie_systemowe("generator: pthread_join");
    }

    logger_wyslij(ROLA_MAIN, "Generator konczy prace (utworzono=%d, odebrano=%d pasazerow - brak zombie).",
                  utworzonych_pasazerow, odebranych_pasazerow);

    pthread_mutex_destroy(&mutex_liczniki);
    logger_rozlacz();
    shm_odlacz(stan);
    return EXIT_SUCCESS;
}
