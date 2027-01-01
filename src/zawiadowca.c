/*
 * zawiadowca.c - osobny proces Zawiadowcy stacji metra
 *
 * Zadania Zawiadowcy:
 *   1. Czeka w uspieniu (0% CPU) na semaforze SEM_ZAWIADOWCA_ZADANIE, az pociag bedzie gotowy do wjazdu.
 *   2. Tuz przed wjazdem pociagu przydziela/potwierdza kierunek (A lub B) i oglasza go pasazerom.
 *   3. Daje Maszyniscie znak przez SEM_KIERUNEK_OGLOSZONY, ze moze wjechac na stacje i otworzyc drzwi.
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

// Zmienna ustawiana po sygnale SIGINT (Ctrl+C) lub SIGTERM, zeby bezpiecznie przerwac petle
static volatile sig_atomic_t otrzymano_stop = 0;

static void obsluga_stop(int numer_sygnalu) {
    otrzymano_stop = numer_sygnalu;
}

// Rejestruje bezpieczna obsluge SIGINT i SIGTERM, zeby Zawiadowca zdazyl sie odlaczyc
static void zainstaluj_sygnaly(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_stop;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("zawiadowca: sigaction(SIGINT)");
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("zawiadowca: sigaction(SIGTERM)");
    }
}

int main(void) {
    zainstaluj_sygnaly();

    // 1. Wyliczamy te same klucze IPC ('M' i 'S') co proces main
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    if (klucz_shm == (key_t)-1 || klucz_sem == (key_t)-1) {
        return EXIT_FAILURE;
    }

    // 2. Dolaczamy sie do juz istniejacej pamieci dzielonej i semaforow (bez IPC_CREAT)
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

    // 3. Odczytujemy z pamieci dzielonej konfiguracje i sciezke do FIFO loggera (pod klodka SEM_SHM)
    Konfiguracja cfg;
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    sem_opusc(semid, SEM_SHM);
    cfg = stan->cfg;
    snprintf(sciezka_fifo, sizeof(sciezka_fifo), "%s", stan->sciezka_fifo);
    sem_podnies(semid, SEM_SHM);

    // 4. Laczymy sie do FIFO loggera, zeby wysylac komunikaty z kolorem ROLA_ZAWIADOWCA
    if (logger_polacz(sciezka_fifo) != 0) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    logger_wyslij(ROLA_ZAWIADOWCA, "Zawiadowca gotowy (N=%d pociagow, T=%d s, skala=%dx).",
                  cfg.liczba_pociagow, cfg.czas_postoju_s, cfg.skala_czasu);

    // Kierunek przydzielany naprzemiennie pociagom przy ich pierwszym wjezdzie (A, potem B, potem A...),
    // zeby pasazerowie czekajacy na oba kierunki mieli rowna szanse odjazdu
    Kierunek nastepny_startowy = KIERUNEK_A;
    int ogloszonych_wjazdow = 0;

    // 5. Glowna petla: Zawiadowca spi na semaforze SEM_ZAWIADOWCA_ZADANIE,
    // dopoki nadjezdzajacy pociag (albo main przy zamykaniu) go nie obudzi
    while (otrzymano_stop == 0) {
        int wynik = sem_czekaj(semid, SEM_ZAWIADOWCA_ZADANIE);
        if (wynik == 1) {
            // Przerwane sygnalem (np. Ctrl+C) -> wracamy do warunku petli i konczymy
            continue;
        }
        if (wynik < 0) {
            // Semafor usuniety albo blad -> konczymy prace
            break;
        }

        // Sprawdzamy w pamieci dzielonej, czy obudzil nas main przy sprzataniu, czy nadjezdzajacy pociag
        bool koniec = false;
        int pociag_id = -1;
        Kierunek kierunek = KIERUNEK_BRAK;

        sem_opusc(semid, SEM_SHM);
        if (stan->koniec_symulacji || stan->aktywny_pociag_id <= 0) {
            koniec = true;
        } else {
            pociag_id = stan->aktywny_pociag_id;
            kierunek = stan->ogloszony_kierunek;

            // Jesli pociag wjezdza pierwszy raz (KIERUNEK_BRAK), Zawiadowca wyznacza mu kierunek startowy.
            // Przy kolejnych kursach pociag sam wpisuje przeciwny kierunek (po A -> B, po B -> A).
            if (kierunek == KIERUNEK_BRAK) {
                kierunek = nastepny_startowy;
                stan->ogloszony_kierunek = kierunek;
                if (nastepny_startowy == KIERUNEK_A) {
                    nastepny_startowy = KIERUNEK_B;
                } else {
                    nastepny_startowy = KIERUNEK_A;
                }
            }
        }
        sem_podnies(semid, SEM_SHM);

        if (koniec) {
            break;
        }

        ogloszonych_wjazdow++;
        logger_wyslij(ROLA_ZAWIADOWCA, "Uwaga pasazerowie! Zaraz wjezdza pociag #%d - odjazd w kierunku %s.",
                      pociag_id, kierunek_na_tekst(kierunek));

        // Dajemy Maszyniscie znak, ze kierunek zostal ogloszony i moze wjechac na peron
        sem_podnies(semid, SEM_KIERUNEK_OGLOSZONY);
    }

    logger_wyslij(ROLA_ZAWIADOWCA, "Zawiadowca konczy prace (ogloszonych wjazdow=%d) i odlacza zasoby.",
                  ogloszonych_wjazdow);

    // 6. Proces potomny TYLKO sie odlacza (zasoby usuwa wylacznie main)
    logger_rozlacz();
    shm_odlacz(stan);
    return EXIT_SUCCESS;
}
