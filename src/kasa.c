/*
 * kasa.c - osobny proces Kasy biletowej na stacji metra
 *
 * Zadania Kasy:
 *   1. Czeka w uspieniu na prosby o bilet z kolejki Kasy ('K') (msgrcv z typem -2 -> VIP ma priorytet!).
 *   2. Rejestruje wszystkie wchodzace osoby (PID pasazera) i wydaje kolejne numery biletow.
 *   3. Osoby VIP rejestruje bez kolejki i bez pobierania oplaty.
 *   4. Gdy stacja jest zamknieta (stacja_zamknieta / koniec_symulacji), odmawia wydania biletu.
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

    // Liczniki lokalne Kasy do podsumowania na koniec pracy
    int kolejny_nr_biletu = 0;
    int sprzedanych_zwyklych = 0;
    int zarejestrowanych_vip = 0;

    // 5. Glowna petla Kasy - usypia proces, dopoki z kolejki Kasy nie przyjdzie prosba (0% CPU)
    while (otrzymano_stop == 0) {
        KomunikatKasa prosba;
        memset(&prosba, 0, sizeof(prosba));

        // MSG_TYP_ODBIERZ_ZADANIE (-2) -> Linux ZAWSZE odda najpierw VIP (1), potem zwyklych (2)!
        int wynik = msg_odbierz(msgid_kasa, &prosba, sizeof(prosba), MSG_TYP_ODBIERZ_ZADANIE);
        if (wynik == 1) {
            // Przerwane sygnalem (np. Ctrl+C) -> sprawdzamy warunek petli i konczymy
            continue;
        }
        if (wynik < 0) {
            // Kolejka usunieta albo blad -> konczymy prace
            break;
        }

        // Prawdziwy pasazer wpisuje swoje getpid() (zawsze > 0).
        // Wartosc 0 wysyla tylko main przy sprzataniu, zeby obudzic i zamknac Kase.
        if (prosba.pid_pasazera == 0) {
            break;
        }

        // Sprawdzamy w pamieci dzielonej, czy stacja jest nadal otwarta
        bool zamkniete = false;
        sem_opusc(semid, SEM_SHM);
        if (stan->stacja_zamknieta || stan->koniec_symulacji) {
            zamkniete = true;
        }
        sem_podnies(semid, SEM_SHM);

        // Przygotowujemy odpowiedz zwrotna zaadresowana dokladnie do tego pasazera (mtype = jego PID)
        KomunikatKasa odpowiedz;
        memset(&odpowiedz, 0, sizeof(odpowiedz));
        odpowiedz.mtype = (long)prosba.pid_pasazera;
        odpowiedz.pid_pasazera = prosba.pid_pasazera;
        odpowiedz.kierunek = prosba.kierunek;
        odpowiedz.czy_vip = prosba.czy_vip;
        odpowiedz.ma_rower = prosba.ma_rower;
        odpowiedz.ma_dziecko = prosba.ma_dziecko;

        if (zamkniete) {
            odpowiedz.nr_biletu = 0;
            odpowiedz.bilet_wazny = false;
            logger_wyslij(ROLA_KASA, "Odmowa wejscia dla PID=%d (stacja zamknieta).",
                          (int)prosba.pid_pasazera);
        } else {
            kolejny_nr_biletu++;
            odpowiedz.nr_biletu = kolejny_nr_biletu;
            odpowiedz.bilet_wazny = true;

            const char *bagaz_tekst = "bagaz";
            if (prosba.ma_rower) {
                bagaz_tekst = "rower";
            }

            if (prosba.czy_vip) {
                zarejestrowanych_vip++;
                logger_wyslij(ROLA_KASA, "Rejestracja VIP (PID=%d, kier=%s, %s) -> bilet #%d (bez kolejki i oplaty).",
                              (int)prosba.pid_pasazera, kierunek_na_tekst(prosba.kierunek),
                              bagaz_tekst, odpowiedz.nr_biletu);
            } else {
                sprzedanych_zwyklych++;
                logger_wyslij(ROLA_KASA, "Sprzedano bilet #%d i zarejestrowano PID=%d (kier=%s, %s).",
                              odpowiedz.nr_biletu, (int)prosba.pid_pasazera,
                              kierunek_na_tekst(prosba.kierunek), bagaz_tekst);
            }

            // Aktualizujemy wspolna statystyke w pamieci dzielonej
            sem_opusc(semid, SEM_SHM);
            stan->sprzedanych_biletow++;
            sem_podnies(semid, SEM_SHM);
        }

        // Odsylamy bilet (lub odmowe) prosto do pasazera czekajacego na mtype = swoj PID
        msg_wyslij(msgid_kasa, &odpowiedz, sizeof(odpowiedz));
    }

    logger_wyslij(ROLA_KASA, "Kasa zamyka okienko (lacznie=%d: zwyklych=%d, VIP=%d) i odlacza zasoby.",
                  kolejny_nr_biletu, sprzedanych_zwyklych, zarejestrowanych_vip);

    // 6. Proces potomny TYLKO sie odlacza (kolejke, semafory i SHM usuwa wylacznie main!)
    logger_rozlacz();
    shm_odlacz(stan);
    return EXIT_SUCCESS;
}
