/*
 * kasa.c - osobny proces Kasy biletowej na stacji metra
 *
 * Uruchamiany przez main za pomoca fork() + execv("./bin/kasa", ...).
 * Podpina sie do istniejacych zasobow IPC (SHM, SEM, MSG Kasy) oraz FIFO loggera.
 */

#include "common.h"
#include "config.h"
#include "ipc.h"
#include "logger.h"

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Flaga ustawiana przy sygnale SIGINT (Ctrl+C) lub SIGTERM
static volatile sig_atomic_t otrzymano_stop = 0;

static void obsluga_stop(int numer_sygnalu) {
    otrzymano_stop = numer_sygnalu;
}

// Rejestruje bezpieczna obsluge SIGINT i SIGTERM, zeby Kasa zdazyla sie odlaczyc
static void zainstaluj_sygnaly(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_stop;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("kasa: sigaction(SIGINT)");
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("kasa: sigaction(SIGTERM)");
    }
}

int main(void) {
    zainstaluj_sygnaly();

    // 1. Wyliczamy te same klucze IPC ('M', 'S', 'K') co proces main
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    key_t klucz_kasa = utworz_klucz_ipc(ID_KOLEJKA_KASA);
    if (klucz_shm == (key_t)-1 || klucz_sem == (key_t)-1 || klucz_kasa == (key_t)-1) {
        return EXIT_FAILURE;
    }

    // 2. Dolaczamy sie do istniejacej pamieci dzielonej, semaforow i kolejki Kasy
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

    int msgid_kasa = msg_dolacz(klucz_kasa);
    if (msgid_kasa == -1) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    // 3. Odczytujemy z pamieci dzielonej konfiguracje i sciezke do FIFO loggera (pod klodka SEM_SHM)
    Konfiguracja cfg;
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    sem_opusc(semid, SEM_SHM);
    cfg = stan->cfg;
    snprintf(sciezka_fifo, sizeof(sciezka_fifo), "%s", stan->sciezka_fifo);
    sem_podnies(semid, SEM_SHM);

    // 4. Laczymy sie do FIFO loggera, zeby wysylac komunikaty z kolorem ROLA_KASA
    if (logger_polacz(sciezka_fifo) != 0) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    logger_wyslij(ROLA_KASA, "Kasa otwarta (kolejka MSG=%d, limit pasazerow M=%d).",
                  msgid_kasa, cfg.liczba_pasazerow);

    // 5. Petla pracy (w Etapie 5 zamienimy na blokujacy odbior prosb o bilety z kolejki Kasy)
    while (otrzymano_stop == 0) {
        bool koniec = false;
        sem_opusc(semid, SEM_SHM);
        koniec = stan->koniec_symulacji;
        sem_podnies(semid, SEM_SHM);

        if (koniec) {
            break;
        }
        czekaj_ms(50); // spi 50 ms przez nanosleep (0% CPU)
    }

    logger_wyslij(ROLA_KASA, "Kasa zamyka okienko i odlacza zasoby.");

    // 6. Proces potomny TYLKO sie odlacza (kolejke, semafory i SHM usuwa wylacznie main!)
    logger_rozlacz();
    shm_odlacz(stan);
    return EXIT_SUCCESS;
}
