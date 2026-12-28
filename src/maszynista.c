/*
 * maszynista.c - osobny proces Maszynisty (jednego z N pociagow metra)
 *
 * Uruchamiany przez main za pomoca fork() + execv("./bin/maszynista", <nr_pociagu>).
 * Podpina sie do istniejacych zasobow IPC (SHM, SEM, MSG Pociagu) oraz FIFO loggera.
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

// Rejestruje bezpieczna obsluge SIGINT i SIGTERM, zeby Maszynista zdazyl sie odlaczyc
static void zainstaluj_sygnaly(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_stop;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("maszynista: sigaction(SIGINT)");
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("maszynista: sigaction(SIGTERM)");
    }
}

int main(int argc, char *argv[]) {
    // Odczytujemy numer pociagu (1..N) przekazany przez main.c w argv[1]
    int nr_pociagu = 1;
    if (argc >= 2) {
        nr_pociagu = (int)strtol(argv[1], NULL, 10);
    }

    zainstaluj_sygnaly();

    // 1. Wyliczamy te same klucze IPC ('M', 'S', 'T') co proces main
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    key_t klucz_pociag = utworz_klucz_ipc(ID_KOLEJKA_POCIAG);
    if (klucz_shm == (key_t)-1 || klucz_sem == (key_t)-1 || klucz_pociag == (key_t)-1) {
        return EXIT_FAILURE;
    }

    // 2. Dolaczamy sie do istniejacej pamieci dzielonej, semaforow i kolejki Pociagu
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

    int msgid_pociag = msg_dolacz(klucz_pociag);
    if (msgid_pociag == -1) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    // 3. Odczytujemy z pamieci dzielonej konfiguracje i sciezke do FIFO loggera
    Konfiguracja cfg;
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    sem_opusc(semid, SEM_SHM);
    cfg = stan->cfg;
    snprintf(sciezka_fifo, sizeof(sciezka_fifo), "%s", stan->sciezka_fifo);
    sem_podnies(semid, SEM_SHM);

    // 4. Laczymy sie do FIFO loggera (kolor niebieski - ROLA_MASZYNISTA)
    if (logger_polacz(sciezka_fifo) != 0) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    logger_wyslij(ROLA_MASZYNISTA, "Maszynista pociagu #%d gotowy (P=%d, R=%d, kolejka MSG=%d).",
                  nr_pociagu, cfg.pojemnosc_pociagu, cfg.max_rowerow, msgid_pociag);

    // 5. Petla pracy (w Etapie 6 zastapimy ja pelnym cyklem wjazdu, postoju T i kursu Ti)
    while (otrzymano_stop == 0) {
        bool koniec = false;
        sem_opusc(semid, SEM_SHM);
        koniec = stan->koniec_symulacji;
        sem_podnies(semid, SEM_SHM);

        if (koniec) {
            break;
        }
        czekaj_ms(50);
    }

    logger_wyslij(ROLA_MASZYNISTA, "Maszynista pociagu #%d konczy prace i odlacza zasoby.", nr_pociagu);

    // 6. Proces potomny TYLKO sie odlacza (zasoby usuwa wylacznie main!)
    logger_rozlacz();
    shm_odlacz(stan);
    return EXIT_SUCCESS;
}
