/*
 * pasazer.c - osobny proces pojedynczego Pasazera na stacji metra
 *
 * Uruchamiany przez proces generatora za pomoca fork() + execv("./bin/pasazer", <nr_pasazera>).
 * Podpina sie do istniejacych zasobow IPC (SHM, SEM, MSG) oraz FIFO loggera.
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

static void zainstaluj_sygnaly(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_stop;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("pasazer: sigaction(SIGINT)");
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("pasazer: sigaction(SIGTERM)");
    }
}

int main(int argc, char *argv[]) {
    // Odczytujemy numer pasazera (#1, #2, ...) przekazany przez generator w argv[1]
    int nr_pasazera = 1;
    if (argc >= 2) {
        nr_pasazera = (int)strtol(argv[1], NULL, 10);
    }

    zainstaluj_sygnaly();

    // 1. Wyliczamy te same klucze IPC ('M', 'S', 'K', 'T') co proces main
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    key_t klucz_kasa = utworz_klucz_ipc(ID_KOLEJKA_KASA);
    key_t klucz_pociag = utworz_klucz_ipc(ID_KOLEJKA_POCIAG);
    if (klucz_shm == (key_t)-1 || klucz_sem == (key_t)-1 ||
        klucz_kasa == (key_t)-1 || klucz_pociag == (key_t)-1) {
        return EXIT_FAILURE;
    }

    // 2. Dolaczamy sie do istniejacej pamieci dzielonej, semaforow i obu kolejek MSG
    int shmid = -1;
    StanStacji *stan = NULL;
    if (shm_dolacz(klucz_shm, &shmid, &stan) != 0) {
        return EXIT_FAILURE;
    }

    int semid = sem_dolacz(klucz_sem);
    int msgid_kasa = msg_dolacz(klucz_kasa);
    int msgid_pociag = msg_dolacz(klucz_pociag);
    if (semid == -1 || msgid_kasa == -1 || msgid_pociag == -1) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    // 3. Odczytujemy sciezke do FIFO loggera z pamieci dzielonej
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    sem_opusc(semid, SEM_SHM);
    snprintf(sciezka_fifo, sizeof(sciezka_fifo), "%s", stan->sciezka_fifo);
    sem_podnies(semid, SEM_SHM);

    // 4. Laczymy sie do FIFO loggera (kolor zielony - ROLA_PASAZER)
    if (logger_polacz(sciezka_fifo) != 0) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    logger_wyslij(ROLA_PASAZER, "Pasazer #%d przyszedl na stacje (szkielet).", nr_pasazera);

    // Krotki postoj testowy
    if (otrzymano_stop == 0) {
        czekaj_ms(80);
    }

    logger_wyslij(ROLA_PASAZER, "Pasazer #%d opuszcza stacje i odlacza zasoby.", nr_pasazera);

    // 5. Pasazer TYLKO sie odlacza (zasoby usuwa wylacznie main!)
    logger_rozlacz();
    shm_odlacz(stan);
    return EXIT_SUCCESS;
}
